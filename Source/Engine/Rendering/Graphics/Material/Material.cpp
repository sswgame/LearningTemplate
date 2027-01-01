#include "pch.h"

#include "Engine/Rendering/Graphics/Material/Material.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/ScopedRollback.h"
#include "Core/Container/unordered_set.h"
#include "Core/Hash/Hash.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetHandle.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/ScopedAssetLoad.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Serialization/Compose/AssetComposer.h"
#include "Engine/Data/Serialization/Compose/AssetSaveUtil.h"
#include "Engine/Data/Serialization/Compose/DataDocumentUtil.h"
#include "Engine/Data/Serialization/Format/AssetXMLFormat.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/Serializer/ReloadResult.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Diagnostics/Observability/IStateChangeListener.h"
#include "Engine/Rendering/Graphics/Material/MaterialCache.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Graphics/Material/MaterialPacking.h"
#include "Engine/Rendering/Graphics/Material/MaterialParameterCollection.h"
#include "Engine/Rendering/Graphics/Material/MaterialPermutation.h"
#include "Engine/Rendering/Graphics/Material/MaterialRenderProxy.h"
#include "Engine/Rendering/Graphics/Material/MaterialStandardProperty.h"
#include "Engine/Rendering/Graphics/Material/MaterialXML.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/IShaderResourceSink.h"
#include "Engine/Rendering/Graphics/RHI/RHI.h"
#include "Engine/Rendering/Graphics/RHI/RHIConstants.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIRenderResource.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCacheSubsystem.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCompiler.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCooker.h"
#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionData.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"
#include "Engine/System/Config/EngineDefaultAssets.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct MaterialInternal
        {
            /** @brief 텍스처 프로퍼티 수입니다(칸 상한 검사 전의 수 — 읽는 중인 새 목록에도 쓴다). */
            static uint32 countTextureProperties( const vector<MaterialProperty>& listProperty )
            {
                uint32 count = 0;
                for ( const MaterialProperty& prop : listProperty )
                {
                    count += MaterialPacking::isTextureType( prop._type ) ? 1u : 0u;
                }
                return count;
            }

            /** @brief 텍스처 칸 수(텍스처 프로퍼티 수, 칸 상한까지)입니다(`Material::getTextureSlotCount` 의 본문). */
            static uint32 countTextureSlots( const vector<MaterialProperty>& listProperty )
            {
                return MathUtil::min( countTextureProperties( listProperty ), shaderslot::kMaterialTextureCount );
            }

            /** @brief 리플렉션에서 이름이 @p name 이고 칸이 있는 묶음을 찾습니다. 머티리얼 스키마는 GPUScene 원소(`g_SwMaterials`)가 먼저, 그다음 `MaterialCB` 다. */
            static const ShaderBufferInfo* findSchemaBuffer( const vector<ShaderBufferInfo>& listBuffer, string_view name )
            {
                return VectorUtil::findIf( listBuffer, [name]( const ShaderBufferInfo& buffer )
                { return buffer._name == name && buffer._listVariable.empty() == false; } );
            }

            /**
             * @brief 런타임 스위치 조합마다의 define 목록입니다(지금 상태가 0 번, 같은 목록은 한 번 — `Material::collectRuntimeSwitchVariants` 의 본문).
             * @details 정의 · 프로퍼티를 값으로 받는다. 읽기(`Material::readDefinition`)가 입히기 전의 새 정의로 기능 조합을 판정한다.
             */
            static void collectRuntimeSwitchDefines( const MaterialDef& desc, const vector<MaterialProperty>& listProperty, MaterialQualityLevel qualityLevel, uint32 maxShaderLOD,
                                                     vector<vector<string>>& outListDefine )
            {
                outListDefine.clear();
                vector<string> listBaseDefine;
                Material::computeShaderDefines( desc, listProperty, desc._permutations, qualityLevel, maxShaderLOD, listBaseDefine );
                outListDefine.push_back( std::move( listBaseDefine ) );
                vector<size_t> listRuntimeSwitch;
                if ( desc._permutations.collectCookedRuntimeSwitches( listRuntimeSwitch ) == false )
                {
                    SW_LOG_ERROR_ID( "Material.RuntimeStaticSwitchLimit",
                                     "Material '%#' has %# runtime static switches (bShaderFeature=\"0\") - only %# get every combination cooked and pre-built; the asset state alone is used",
                                     desc._name.c_str(), listRuntimeSwitch.size(), MaterialPermutationDef::kMaxRuntimeStaticSwitchCount );
                    return;
                }
                if ( listRuntimeSwitch.empty() )
                    return;
                MaterialPermutationDef variantDesc = desc._permutations;
                vector<string>         listDefine;
                const uint32           comboCount = 1u << static_cast<uint32>( listRuntimeSwitch.size() );
                for ( uint32 combo = 0; combo < comboCount; ++combo )
                {
                    for ( size_t bit = 0; bit < listRuntimeSwitch.size(); ++bit )
                    {
                        variantDesc._listStaticSwitch[listRuntimeSwitch[bit]]._bEnabled = ( combo & ( 1u << bit ) ) != 0;
                    }
                    Material::computeShaderDefines( desc, listProperty, variantDesc, qualityLevel, maxShaderLOD, listDefine );
                    VectorUtil::addUnique( outListDefine, listDefine );
                }
            }

            /** @brief 리플렉션에 머티리얼 스키마(`g_SwMaterials` 원소 또는 MaterialCB)가 있으면 true 입니다. */
            static bool hasMaterialSchema( const ShaderReflectionData& reflectionData )
            {
                return MaterialInternal::findSchemaBuffer( reflectionData._listStructuredElement, shaderslot::kArrEngineStructuredBufferName[EngineStructuredBuffer::Materials] ) != nullptr || MaterialInternal::findSchemaBuffer( reflectionData._listConstantBuffer, shaderslot::cbname::kMaterial ) != nullptr;
            }

            /** @brief 스키마 리플렉션을 컴파일하는 define 목록입니다(`Material::getShaderLayoutDefines` 의 본문). */
            static vector<string> makeLayoutDefines( const MaterialDef& materialDesc, const vector<MaterialProperty>& listProperty )
            {
                vector<string> listDefine{ MaterialPermutation::makeTextureCountDefine( countTextureSlots( listProperty ) ) };
                for ( const string& define : materialDesc._permutations._listAlwaysDefine )
                {
                    if ( MaterialPermutation::isMaterialTag( define ) == false ) // 표지는 셰이더가 읽지 않는다 — 표지만 다른 머티리얼이 같은 레이아웃 변형을 쓴다
                        MaterialPermutation::mergeDefine( listDefine, define );
                }
                return listDefine;
            }

            /** @brief 머티리얼 셰이더의 픽셀 스테이지 요청입니다. 정의만 읽어 입히기 전의 새 정의로 워커에서도 만든다. */
            static ShaderCompileDesc makeSchemaDesc( const MaterialDef& materialDesc, const vector<MaterialProperty>& listProperty, RHIBackend targetFormat )
            {
                ShaderCompileDesc desc{};
                desc._source       = ShaderSourceID{ materialDesc._shaderPath };
                desc._entryPoint   = ShaderStageInfo::find( ShaderStage::Pixel )._pEntryPoint;
                desc._stage        = ShaderStage::Pixel;
                desc._targetFormat = targetFormat;
                ShaderMacroDefine::appendParsed( makeLayoutDefines( materialDesc, listProperty ), desc._listDefine );
                return desc;
            }

            /** @brief 요청 @p desc 의 셰이더에서 머티리얼 스키마가 든 리플렉션을 구합니다(`Material::reflectMaterialSchema` 의 본문). 어느 스레드에서든 부릅니다. */
            static shared_ptr<const ShaderReflectionData> reflectSchema( const ShaderCompileDesc& desc )
            {
                ShaderCacheSubsystem&                  shaderCache = engine::EngineScopeUtil::getSubsystem<ShaderCacheSubsystem>();
                shared_ptr<const ShaderReflectionData> pReflection = shaderCache.loadReflection( desc );
                if ( pReflection == nullptr )
                    return nullptr;
                // 머티리얼을 정점 셰이더만 읽는 셰이더(바람에 흔드는 식생 · 파도를 옮기는 물)는 픽셀 스테이지에 스키마가 없다 — 정점 스테이지에서 찾는다.
                // 두 스테이지가 함께 읽는 셰이더는 GL(ARB_gl_spirv)이 링크를 거절하므로 스키마는 한 스테이지에만 있다.
                if ( MaterialInternal::hasMaterialSchema( *pReflection ) == false )
                {
                    ShaderCompileDesc vertexDesc                             = desc;
                    vertexDesc._entryPoint                                   = ShaderStageInfo::find( ShaderStage::Vertex )._pEntryPoint;
                    vertexDesc._stage                                        = ShaderStage::Vertex;
                    shared_ptr<const ShaderReflectionData> pVertexReflection = shaderCache.loadReflection( vertexDesc );
                    if ( pVertexReflection != nullptr && MaterialInternal::hasMaterialSchema( *pVertexReflection ) )
                        return pVertexReflection;
                }
                return pReflection;
            }
        };
    } // namespace

    class Material::DefinitionLoad final : public AssetLoadOperation
    {
    public:
        DefinitionLoad( const Material& material, const optional<RHIBackend>& backend, bool bEditedFile )
            : AssetLoadOperation{ Material::kAssetType.getNameText(), material._assetPath, MemoryTag::Material }
            , _definition{}
            , _backend{ backend }
            , _pReflection{}
            , _loadedBytes{ 0 }
            , _maxShaderLOD{ material._maxShaderLOD }
            , _reflectionGeneration{ MaterialRenderInputs::capture()._shaderReflectionGeneration }
            , _qualityLevel{ material._qualityLevel }
            , _bEditedFile{ bEditedFile ? SW_TRUE : SW_FALSE }
        {
        }

        /** @brief @p backend 의 지금 셰이더(@p inputs 의 리플렉션 세대)로 구한 레이아웃이면 true 입니다. 끝난 뒤에만 부릅니다. */
        [[nodiscard]] bool hasLayoutOf( RHIBackend backend, const MaterialRenderInputs& inputs ) const
        {
            return _backend.has_value() && *_backend == backend && _reflectionGeneration == inputs._shaderReflectionGeneration;
        }
        /** @brief 구한 리플렉션입니다. 못 구했으면 nullptr 입니다(`hasLayoutOf` 뒤에 읽는다). */
        [[nodiscard]] const ShaderReflectionData* findReflection() const { return _pReflection.get(); }
        /** @brief 읽은 정의를 꺼냅니다(`Ready` 뒤 한 번). */
        [[nodiscard]] Definition takeDefinition() { return std::move( *_definition ); }
        /** @brief 정의를 읽으며 남긴 바이트입니다(`ScopedAllocationMeter`). */
        [[nodiscard]] uint64 getLoadedBytes() const { return _loadedBytes; }

    protected:
        [[nodiscard]] expected<void> runLoad() override
        {
            if ( readFiles() == false )
                return unexpected( Error{ Error::Type::InvalidArgument, "the material file is missing or invalid", getPath() } );
            const string& shaderPath = _definition->_desc._shaderPath;
            if ( _backend.has_value() == false || shaderPath.empty() )
                return {};
            ShaderCacheSubsystem& shaderCache = engine::EngineScopeUtil::getSubsystem<ShaderCacheSubsystem>();
            // 고친 머티리얼은 셰이더 변형이 새것일 수 있다. 사용자가 고친 것이므로 그 셰이더는 굽지 않았어도 컴파일한다.
            const ShaderCompileKey* const pEditKey = _bEditedFile != SW_FALSE ? shaderCache.findEditCompileKey() : nullptr;
            if ( pEditKey != nullptr )
                shaderCache.allowCompile( *pEditKey, ShaderSourceID{ shaderPath } );
            _pReflection = MaterialInternal::reflectSchema( MaterialInternal::makeSchemaDesc( _definition->_desc, _definition->_listProperty, *_backend ) );
            return {}; // 리플렉션이 없는 셰이더는 읽기 실패가 아니다 — 입힐 때 오류를 남기고 바이트를 비운다(`applyShaderLayout`)
        }

    private:
        /** @brief 정의와 그것이 가리키는 파라미터 묶음을 읽습니다. */
        [[nodiscard]] bool readFiles()
        {
            const ScopedAllocationMeter meter;
            ScopedAssetLoad             loadScope( getTypeName(), getPath() );
            _definition = Material::readAssetDefinition( AssetID{ getPath() }, _qualityLevel, _maxShaderLOD );
            if ( _definition.has_value() == false )
                return false;
            for ( const MaterialProperty& prop : _definition->_listProperty )
            {
                if ( prop._collectionPath.empty() == false )
                    _definition->_listCollection.push_back( MaterialParameterCollection::load( AssetID{ prop._collectionPath } ) );
            }
            _loadedBytes = meter.getRetainedBytes();
            loadScope.setBytes( _loadedBytes );
            loadScope.setSucceeded();
            return true;
        }

    private:
        optional<Definition>                   _definition;
        optional<RHIBackend>                   _backend;
        shared_ptr<const ShaderReflectionData> _pReflection;
        uint64                                 _loadedBytes;
        uint32                                 _maxShaderLOD;
        uint32                                 _reflectionGeneration; ///< 요청할 때의 리플렉션 세대 — 그 뒤에 셰이더가 다시 쿠킹됐으면 쓰지 않는다
        MaterialQualityLevel                   _qualityLevel;
        uint8                                  _bEditedFile;
    };

    MaterialProperty::MaterialProperty() noexcept
        : _min{ 0.0f }
        , _max{ 1.0f }
        , _offset{ 0 }
        , _size{ 0 }
        , _textureIndex{ kInvalidDescriptorIndex }
        , _type{ MaterialPropertyType::Unknown }
        , _shaderType{ MaterialPropertyType::Unknown }
        , _bHDR{ SW_FALSE }
        , _bSRGB{ SW_TRUE }
        , _bHidden{ SW_FALSE }
        , _bAdvanced{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    bool MaterialPermutationDef::hasAlwaysDefine( string_view define ) const
    {
        return MaterialPermutation::hasDefineName( _listAlwaysDefine, define );
    }

    bool MaterialPermutationDef::collectCookedRuntimeSwitches( vector<size_t>& outListIndex ) const
    {
        outListIndex.clear();
        for ( size_t switchIndex = 0; switchIndex < _listStaticSwitch.size(); ++switchIndex )
        {
            if ( _listStaticSwitch[switchIndex]._bShaderFeature == SW_FALSE )
                outListIndex.push_back( switchIndex );
        }
        return outListIndex.size() <= kMaxRuntimeStaticSwitchCount;
    }

    bool MaterialPermutationDef::hasEnabledCookedRuntimeSwitch() const
    {
        vector<size_t> listRuntimeSwitch;
        if ( collectCookedRuntimeSwitches( listRuntimeSwitch ) == false )
            return false;
        return ContainerUtil::containsIf( listRuntimeSwitch, [this]( const size_t switchIndex )
        { return _listStaticSwitch[switchIndex]._bEnabled != SW_FALSE; } );
    }

    const MaterialStaticSwitch* MaterialPermutationDef::findSwitch( const hashed_string& name, bool bMatchKeyword ) const
    {
        return VectorUtil::findIf( _listStaticSwitch, [name, bMatchKeyword]( const MaterialStaticSwitch& entry )
        { return hashed_string( entry._name.c_str() ) == name || ( bMatchKeyword && hashed_string( entry._keyword.c_str() ) == name ); } );
    }

    Material* Material::resolveDrawMaterial( Material* pOwn, const MaterialInstance* pInstance, Material* pSceneDefault )
    {
        Material* pMaterial = pOwn;
        if ( pMaterial == nullptr && pInstance != nullptr )
            pMaterial = pInstance->getParent();
        if ( pMaterial == nullptr )
            pMaterial = pSceneDefault;
        return pMaterial;
    }

    shared_ptr<Material> Material::create()
    {
        return sw::make_shared<Material>( CreateKey{} );
    }

    Material::Material( const CreateKey& )
        : _assetPath{}
        , _assetIDHash{ 0 }
        , _desc{}
        , _data{}
        , _renderDataGeneration{ 0 }
        , _renderProxy{ MaterialRenderProxy::create() }
        , _renderData{}
        , _elementStride{ 0 }
        , _bufferGeneration{}
        , _loadGeneration{ 0 }
        , _layoutGeneration{ 1 }
        , _shaderLayoutCacheGeneration{ 0 }
        , _shaderLayoutBackend{}
        , _pRHIDevice{ nullptr }
        , _definitionLoad{}
        , _loadedBytes{ 0 }
        , _listTextureSlot{}
        , _listCollectionBinding{}
        , _listToggledSwitchName{}
        , _listPropertyName{}
        , _defineCache{}
        , _shaderPathHash{ Hash::compute( string_view{}, TextCase::Exact ) }
        , _maxShaderLOD{ MaterialPermutation::kNoShaderLODCap }
        , _qualityLevel{ MaterialQualityLevel::Epic }
        , _bShaderLayoutSynced{ SW_FALSE }
        , _bAwaitingColorSpace{ SW_FALSE }
        , _reservedMaterial{ 0 }
        , _renderResourceListener{ make_unique<RHIRenderResourceListener<Material>>( *this ) }
    {
    }

    Material::~Material()
    {
        // 색 공간 알림을 기다리던 중이면 지켜보기에서 먼저 뺀다. 다른 스레드의 묻기가 아래에서 놓는 텍스처를 읽지 않는다(`MaterialInstance` 소멸자와 같다).
        MaterialCache* const pCache = AssetManager::findAssetCache<MaterialCache>( engine::EngineScopeUtil::findSubsystem<AssetManager>() );
        if ( pCache != nullptr )
            pCache->getCompletionWatch().untrack( this );
        if ( _pRHIDevice != nullptr )
            releaseRHI( _pRHIDevice );
    }

    void Material::requestLoad( const AssetID& assetID, const optional<RHIBackend>& backend, TaskExecutionThread placement, bool bEditedFile )
    {
        const string_view assetRelativePath = assetID.view();
        _assetPath                          = assetRelativePath;
        _assetIDHash                        = assetRelativePath.empty() ? 0u : Hash::compute( assetRelativePath, TextCase::IgnoreCase );
        _definitionLoad                     = sw::make_shared<DefinitionLoad>( *this, backend, bEditedFile );
        AssetLoadOperation::startLoad( _definitionLoad, placement );
    }

    shared_ptr<AssetLoadOperation> Material::findLoad() const
    {
        return _definitionLoad;
    }

    ReloadResult Material::finishLoad( IRHIDevice* pDevice )
    {
        const shared_ptr<DefinitionLoad> load = std::move( _definitionLoad );
        if ( load == nullptr )
            return ReloadResult::NotTracked;
        SW_ASSERT( load->getState() != AsyncLoadState::Pending );
        if ( load->getState() == AsyncLoadState::Failed )
        {
            // 못 읽은 머티리얼은 빈 값으로 올리지 않고 실패한다. 대신 그릴 것(마젠타 `missingmaterial`)은 부르는 쪽 한 곳이 정한다(`MeshComponent::resolveMaterialAsset`).
            const bool bFirstLoad = _loadGeneration == 0;
            if ( bFirstLoad )
                SW_LOG_ERROR_ID( "Material.MaterialFileCouldNot", "Material file '%#' could not be loaded", _assetPath );
            if ( bFirstLoad || getInitState() == AsyncLoadState::Pending )
                setInitState( AsyncLoadState::Failed );
            return ReloadResult::Failed;
        }
        if ( pDevice == nullptr )
            return ReloadResult::NotTracked;
        if ( getInitState() == AsyncLoadState::Ready )
        {
            // 다시 로드는 텍스처를 놓고 새로 빌린다. 참조가 0 이 된 텍스처의 핸들과 bindless 인덱스는 `releaseHandle` 이 이미 만든 패킷과 GPU 뒤로 미루므로 GPU 를 기다리지 않고
            // 렌더 스레드만 비운다(새 텍스처 등록은 병렬 기록 중에 할 수 없다). 상수 버퍼는 프록시의 것이라 다시 로드와 무관하다.
            pDevice->flushRenderThread();
            releaseRHI( pDevice );
        }
        const ScopedAllocationMeter meter;
        applyDefinition( load->takeDefinition() );
        const bool bBound = bindToDevice( *pDevice, load.get() );
        _loadedBytes.store( load->getLoadedBytes() + meter.getRetainedBytes(), std::memory_order_relaxed );
        return bBound ? ReloadResult::Reloaded : ReloadResult::Failed;
    }

    bool Material::bindToDevice( IRHIDevice& device, const DefinitionLoad* pLoad )
    {
        // 결과가 정해지기 전에는 그릴 수 없다. 어느 실패 경로로 나가든 마지막 값은 아래 `finishInitState` 가 정한다.
        setInitState( AsyncLoadState::Pending );
        bool            bSucceeded = false;
        const ScopeExit finishInitState{ [this, &bSucceeded]
        { setInitState( bSucceeded ? AsyncLoadState::Ready : AsyncLoadState::Failed ); } };
        _pRHIDevice = &device;
        // 읽기(`DefinitionLoad`)와 따로 적는다 — 워커가 파일과 셰이더를 읽은 시간은 이 스레드의 것이 아니다(텍스처의 `TextureUpload` 와 같다).
        ScopedAssetLoad uploadScope( "MaterialUpload", _assetPath );
        uploadScope.beginPhase( AssetLoadPhase::Upload );

        // 상수 버퍼는 RHI 정렬 단위다(D3D12 CBV 256). 파라미터가 없는 머티리얼도 한 단위를 잡는다. 셰이더가 원소 하나를 읽는다.
        const uint32 bufferSize = MathUtil::align( MathUtil::max( static_cast<uint32>( _data._bytes.size() ), 1u ), constant::render::kConstantBufferAlignment );
        _data._bytes.resize( bufferSize, 0 );
        _bufferGeneration.bump( this ); // 크기를 256 정렬로 맞췄다

        if ( resolveTextureAssets( &device ) == false )
        {
            releaseRHI( &device ); // 반쯤 빌린 텍스처를 남기지 않는다
            return false;
        }

        // 셰이더 레이아웃도 여기(게임 스레드)서 맞춘다. 결과(레거시 MaterialCB 는 stride 0)는 사본(`updateRenderBinding`)이 실어 간다.
        // 워커가 구해 둔 것이 지금 셰이더의 것이면 그 결과를 쓴다.
        const RHIBackend           backend    = device.getBackendType();
        const MaterialRenderInputs inputs     = MaterialRenderInputs::capture();
        const bool                 bHasLayout = pLoad != nullptr && pLoad->hasLayoutOf( backend, inputs );
        if ( bHasLayout && _desc._shaderPath.empty() == false )
            (void)applyShaderLayout( backend, inputs, pLoad->findReflection() );
        else
            (void)ensureShaderLayout( backend, inputs );

        SW_LOG_INFO_ID( "Material.InitializedBytes", "Initialized '%#' (%# bytes, element stride %#)", _desc._name.c_str(), _data._bytes.size(), _elementStride );
        uploadScope.setBytes( _data._bytes.size() );
        uploadScope.setSucceeded();
        bSucceeded = true;
        return true;
    }

    bool Material::resolveTextureAssets( IRHIDevice* pRHI )
    {
        if ( pRHI == nullptr || engine::EngineScopeUtil::isEveryEngineSubsystemBound() == false )
            return true; // 엔진 서비스 없이 도는 도구 · 테스트는 텍스처를 풀지 않는다(텍스처 캐시가 없다)
        // 빌린 장치는 빌리는 이 자리에서 적는다. 늦은 색 공간 알림의 표지 다시 담기(`syncTextureDisplaySignals`)와 인스턴스 덮어쓰기(`findRHIDevice`)가 이 값을 본다.
        _pRHIDevice = pRHI;

        // DX12 · Vulkan 은 셰이더가 전역 bindless 인덱스로 힙 · 배열을 직접 읽는다. DX11 · GL 은 그게 안 되므로
        // (SM5.0 은 리소스 배열 동적 인덱싱이 없고, GL 은 SPIR-V 라 ARB_bindless_texture 를 못 쓴다) 엔진이
        // 머티리얼 텍스처를 t16..t31 고정 슬롯에 바인딩하고 CB 에는 서수를 넣는다.
        // 서수는 텍스처 프로퍼티의 차례(빈 칸 포함)로 고정한다 — 에뮬 셰이더 변형이 그 수만큼만 칸을 읽고(MATERIAL_TEXTURE_COUNT),
        // 인스턴스가 빈 칸을 덮어써도 같은 서수다(언리얼 머티리얼의 텍스처 매개변수가 컴파일 때 칸을 받는 것과 같다).
        const bool    bNativeBindless = pRHI->supportsNativeBindlessSampling();
        TextureCache& textures        = engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<TextureCache>();
        uint32        nextOrdinal     = 0;
        auto          slotAt          = [this]( uint32 ordinal ) -> TextureSlot&
        {
            if ( _listTextureSlot.size() <= ordinal )
                _listTextureSlot.resize( ordinal + 1u );
            return _listTextureSlot[ordinal];
        };
        for ( const MaterialProperty& prop : _data._listProperty )
        {
            if ( MaterialPacking::isTextureType( prop._type ) == false )
                continue;
            const uint32        ordinal  = nextOrdinal++;
            const hashed_string propName = hashed_string( prop._name.c_str() ); // 칸 · 검사 · 덮어쓰기가 같은 이름을 쓴다 — 한 번만 intern 한다
            if ( prop._assetPath.empty() )
            {
                slotAt( ordinal ) = TextureSlot{ propName }; // 빈 칸도 자리를 가진다 — 인스턴스가 이 서수로 덮어쓴다
                // 텍스처가 붙지 않은 필드는 머티리얼 데이터에 kInvalidDescriptorIndex 로 실려 셰이더로 간다.
                if ( IShaderResourceSink* const pSink = IShaderResourceSink::getTarget().get() )
                    pSink->onShaderTextureIndex( *pRHI, RHITextureSRVIndex{}, hashed_string( _desc._name.c_str() ), propName, 0 );
                continue;
            }
            // 읽기가 칸 수를 넘는 머티리얼을 거절했다(`Material.TooManyTextures`). 읽은 뒤 프로퍼티를 더한 길(에디터)도 흰색으로 그리지 않고 초기화가 진다.
            if ( bNativeBindless == false && ordinal >= shaderslot::kMaterialTextureCount )
            {
                SW_LOG_ERROR_ID( "Material.MaterialBackendBindsMost", "Material '%#': this backend binds at most %# material textures - '%#' has no slot and the material is not initialized",
                                 _desc._name.c_str(), shaderslot::kMaterialTextureCount, prop._name.c_str() );
                return false;
            }

            // 진짜 텍스처는 늘 워커가 읽는다. 캐시가 로드를 시작할 때 번호를 예약해 로드 중 텍스처(회색)를 가리키게 하고, 업로드가 끝나면 같은 번호를 진짜 텍스처로,
            // 실패하면 마젠타 체커로 다시 묶는다 — 그 번호를 한 번 받아 쥐면 된다(밉 올리기 · 핫 리로드도 같은 번호). 언리얼 · 유니티도 스트리밍이 끝날 때까지
            // 기본 텍스처를 그린다(초기화하는 스레드가 디스크를 기다리지 않는다).
            TextureSlot slot{ propName };
            (void)slot._load.request( textures, prop._assetPath );
            slot._cacheKey = AssetIndex::toCacheKey( prop._assetPath );
            slot._srv      = slot._load.getStableSRV();
            if ( slot._srv == kInvalidDescriptorIndex )
            {
                // 시작 전에 실패했거나(경로 · 디바이스 없음) 번호를 예약하지 못했다 — 마젠타 체커를 빌린다. 흰색이면 화면에서 빠진 것을 알 수 없다(Shipping 도 같다).
                const optional<string> failure = slot._load.takeFailure();
                SW_LOG_ERROR_ID( "Material.MaterialTextureCouldNot", "Material '%#': texture '%#' for '%#' has no bindless index (%#) — sampling the missing-texture checker.", _desc._name.c_str(),
                                 prop._assetPath.c_str(), prop._name.c_str(), failure.has_value() ? failure->c_str() : "no index was reserved" );
                slot._load.reset(); // 번호 없는 로드는 끝나도 그릴 길이 없다
                const string& standInPath            = engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>()._missingTexture.get();
                slot._standIn                        = textures.request( standInPath, TaskExecutionThread::CallingThread, TextureStreamingGroup::NeverStream );
                const shared_ptr<Texture2D> pStandIn = slot._standIn.wait();
                if ( pStandIn == nullptr )
                {
                    // 체커는 엔진 필수 데이터다. 그것마저 없으면 흰색으로 그리지 않고 머티리얼 초기화가 실패한다.
                    SW_LOG_ERROR_ID( "Material.MaterialTextureNotReady", "Material '%#': texture '%#' for '%#' has no bindless index and the stand-in texture '%#' could not be loaded either",
                                     _desc._name.c_str(), prop._assetPath.c_str(), prop._name.c_str(), standInPath.c_str() );
                    return false;
                }
                slot._srv = pStandIn->getSRV();
            }

            // 표시 신호 렌더 타깃(월드 UI)이면 셰이더가 sRGB 를 풀도록 번호에 표지가 붙는다. 색 공간 알림이 아직이면 알림이 온 뒤 다시 담는다(`syncTextureDisplaySignals`).
            if ( slot._load.isAwaitingColorSpace() )
                _bAwaitingColorSpace = SW_TRUE;
            const uint32 shaderIndex = Texture2D::getMaterialTextureIndex( *pRHI, slot._srv, ordinal, slot._load.findTexture() );
            slotAt( ordinal )        = std::move( slot );
            setTextureParameter( propName, shaderIndex );
        }
        MaterialCache* const pCache = AssetManager::findAssetCache<MaterialCache>( engine::EngineScopeUtil::findSubsystem<AssetManager>() );
        if ( _bAwaitingColorSpace != SW_FALSE && pCache != nullptr )
        {
            pCache->getCompletionWatch().track( this, []( void* pOwner )
            { return static_cast<const Material*>( pOwner )->hasTextureAwaitingColorSpace() ? MaterialPendingLoadTracker::PollResult::Pending : MaterialPendingLoadTracker::PollResult::Complete; } );
        }
        return true;
    }

    bool Material::hasTextureAwaitingColorSpace() const
    {
        return ContainerUtil::containsIf( _listTextureSlot, []( const TextureSlot& slot )
        { return slot._load.isAwaitingColorSpace(); } );
    }

    void Material::syncTextureDisplaySignals()
    {
        if ( _bAwaitingColorSpace == SW_FALSE || _pRHIDevice == nullptr )
            return;
        _bAwaitingColorSpace = hasTextureAwaitingColorSpace() ? SW_TRUE : SW_FALSE;
        for ( uint32 ordinal = 0; ordinal < static_cast<uint32>( _listTextureSlot.size() ); ++ordinal )
        {
            const TextureSlot& slot = _listTextureSlot[ordinal];
            if ( slot._load.isRequested() == false )
                continue;
            const uint32            shaderIndex = Texture2D::getMaterialTextureIndex( *_pRHIDevice, slot._srv, ordinal, slot._load.findTexture() );
            const MaterialProperty* pProp       = findProperty( slot._name );
            if ( pProp != nullptr && pProp->_textureIndex != shaderIndex )
                (void)setTextureParameter( slot._name, shaderIndex ); // 세대가 올라 인스턴스 사본도 다시 짓는다
        }
    }

    uint32 Material::getTextureSlotCount() const
    {
        return MaterialInternal::countTextureSlots( _data._listProperty );
    }

    optional<uint32> Material::findTextureSlot( const hashed_string& name ) const
    {
        return VectorUtil::findIndexBy<&TextureSlot::_name, uint32>( _listTextureSlot, name );
    }

    void Material::copyTextureSRVs( RHITextureSRVIndex* pOutSRV, uint32 slotCount ) const
    {
        for ( uint32 ordinal = 0; ordinal < slotCount; ++ordinal )
        {
            pOutSRV[ordinal] = ordinal < _listTextureSlot.size() ? _listTextureSlot[ordinal]._srv : kInvalidDescriptorIndex;
        }
    }

    void Material::collectTextureCacheKeys( vector<string_view>& outListKey ) const
    {
        for ( const TextureSlot& slot : _listTextureSlot )
        {
            if ( slot._cacheKey.empty() == false )
                outListKey.push_back( slot._cacheKey );
        }
    }

    void Material::releaseTextureAssets()
    {
        if ( ContainerUtil::containsIf( _listTextureSlot, []( const TextureSlot& slot )
        { return slot._cacheKey.empty() == false; } ) == false )
            return;
        _listTextureSlot.clear();        // 텍스처의 참조는 칸의 핸들이 쥐었다 — 놓으면 캐시에 돌려준다
        _bAwaitingColorSpace = SW_FALSE; // 지켜보기는 남아도 기다릴 텍스처가 없어 다음 물음에서 끝난다
        _bufferGeneration.bump( this );  // 슬롯 목록이 비었다 — 놓은 텍스처의 SRV 를 렌더 사본에 남기지 않는다
        for ( MaterialProperty& prop : _data._listProperty )
        {
            if ( MaterialPacking::isTextureType( prop._type ) == false || prop._assetPath.empty() )
                continue;
            prop._textureIndex = kInvalidDescriptorIndex; // 놓은 텍스처의 번호를 다음 패킹이 쓰지 않게 한다. 저작 값(`_value`)은 그대로다
        }
    }

    bool Material::initRHI( IRHIDevice* pDevice )
    {
        // 통보 순서는 정해져 있지 않다. 이미 초기화되어 있으면 그대로 둔다.
        const AsyncLoadState state = getInitState();
        if ( state == AsyncLoadState::Ready )
            return true;
        // 요청되지 않았거나 읽은 정의를 아직 입히지 않은 머티리얼이다. 복원할 내용 자체가 없다.
        const bool bNothingToRestore = _assetPath.empty() || _loadGeneration == 0;
        if ( pDevice == nullptr || bNothingToRestore )
            return true;
        // 파일을 다시 읽지 않고 메모리의 정의로 되살린다(언리얼 `FRenderResource::InitRHI` 도 같다). 다시 읽으면 그 사이 지워진 파일 하나가 백엔드 교체 전체를 실패로 만들어
        // 앱이 끝나고(캐시에서 빠졌어도 장면 빌더가 쥔 머티리얼까지), 실행 중에 바꾼 값도 사라진다. 바이트는 로드 직후처럼 프로퍼티 값에서 다시 쌓는다.
        _bShaderLayoutSynced = SW_FALSE;
        rebuildPackedBuffer();
        // 앞 장치에서도 못 올린 머티리얼은 새 장치의 실패로 세지 않는다. 까닭은 올리는 쪽이 남겼다.
        return bindToDevice( *pDevice, nullptr ) || state == AsyncLoadState::Failed;
    }

    void Material::clearRHI( IRHIDevice* pDevice )
    {
        if ( _pRHIDevice != pDevice )
            return;

        // 디바이스가 이미 없다. 같은 상태를 남겨야 하므로(목록이 남은 채 `initRHI` 가 오면 `resolveTextureAssets` 가 목록에 덧붙여
        // 서수가 0 이 아닌 값에서 시작하고, DX11 · GL 은 그 서수를 t16..t31 고정 슬롯 번호로 쓴다) `releaseRHI` 한 길로 놓는다.
        releaseRHI( pDevice );
    }

    void Material::releaseRHI( IRHIDevice* pRHI )
    {
        // 남의 디바이스가 죽는 통보라면 내 것이 아니다.
        const bool bDeviceNotMine = pRHI != nullptr && _pRHIDevice != nullptr && _pRHIDevice != pRHI;
        if ( bDeviceNotMine )
            return;

        releaseTextureAssets();
        // 상수 버퍼는 프록시의 것이다 — 프록시가 같은 통보를 받는다.
        _pRHIDevice = nullptr;
        if ( getInitState() != AsyncLoadState::Failed ) // 실패는 장치와 무관하게 남는다(핫 리로드만 다시 시도한다)
            setInitState( AsyncLoadState::Idle );
    }

    void Material::syncRenderState( const MaterialRenderInputs& inputs )
    {
        // 레이아웃을 셰이더에 맞춘다 — 다시 로드(`loadFromDetachedText`, 에디터 미리보기)는 XML 순서로 다시 쌓고, 셰이더 리플렉션 캐시가 비면(핫 리로드)
        // 맞춘 값이 낡는다. 맞춰져 있으면 비교만 한다. 디바이스가 없는(초기화 전) 머티리얼은 그리지 않으므로(`AsyncLoadState`) 맞출 백엔드가 없다.
        if ( _pRHIDevice != nullptr )
            (void)ensureShaderLayout( _pRHIDevice->getBackendType(), inputs ); // 실패 오류는 맞추는 쪽이 남겼고, 바이트가 비어 렌더 스레드가 건너뛴다
        syncParameterCollections();                                            // 묶음의 값이 바뀌었으면 프로퍼티를 다시 패킹한다(묶은 칸이 없으면 빈 순회)
        syncTextureDisplaySignals();                                           // 늦게 온 렌더 타깃 색 공간 알림을 표지에 담는다(기다리는 것이 없으면 깃발 하나만 본다)
    }

    void Material::rebuildCollectionBindings( const vector<shared_ptr<MaterialParameterCollection>>& listCollection )
    {
        // 글로 다시 읽으면(에디터 편집) @p listCollection 이 비어 온다. 쥐고 있던 묶음을 물려받아 고칠 때마다 게임 스레드가 파일을 다시 읽지 않는다(캐시는 약한 참조다).
        const vector<CollectionBinding> listPrevious = std::move( _listCollectionBinding );
        _listCollectionBinding.clear();
        for ( const MaterialProperty& prop : _data._listProperty )
        {
            if ( prop._collectionPath.empty() )
                continue;
            const size_t       bindingIndex = _listCollectionBinding.size();
            CollectionBinding& binding      = _listCollectionBinding.emplace_back();
            if ( bindingIndex < listCollection.size() )
            {
                binding._collection = listCollection[bindingIndex];
                binding._bFailed    = binding._collection == nullptr ? SW_TRUE : SW_FALSE; // 이유는 읽기가 남겼다
            }
            else
            {
                for ( const CollectionBinding& previous : listPrevious )
                {
                    if ( previous._path == prop._collectionPath && previous._collection != nullptr )
                        binding._collection = previous._collection;
                }
            }
            binding._property  = hashed_string( string_view( prop._name ) );
            binding._parameter = hashed_string( string_view( prop._collectionParameter ) );
            binding._path      = prop._collectionPath;
        }
    }

    void Material::syncParameterCollections()
    {
        for ( CollectionBinding& binding : _listCollectionBinding )
        {
            if ( binding._bFailed )
                continue;
            if ( binding._collection == nullptr )
                binding._collection = MaterialParameterCollection::load( AssetID{ binding._path } );
            binding._bFailed = binding._collection == nullptr ? SW_TRUE : SW_FALSE; // 이유는 읽기가 남겼다 — 프로퍼티는 파일의 값으로 그린다
            // 레이아웃 오류로 바이트를 비웠으면 쓰지 않는다 — 틀린 바이트가 GPU 에 올라가지 않게 한 상태를 되살리지 않는다.
            if ( binding._bFailed || _data._bytes.empty() )
                continue;
            const uint32 collectionGeneration = binding._collection->getGeneration();
            if ( binding._appliedGeneration == collectionGeneration && binding._handle._layoutGeneration == _layoutGeneration )
                continue; // 값도 배치도 그대로다
            const float4*           pValue        = binding._collection->findValue( binding._parameter );
            const MaterialProperty* pProp         = resolveProperty( binding._property, binding._handle );
            const uint32            count         = pProp != nullptr ? MaterialPacking::getFloatComponentCount( pProp->_type ) : 0u;
            const bool              bNoFloatValue = pValue == nullptr || count == 0;
            if ( bNoFloatValue || binding._collection->isGlobal( binding._parameter ) )
            {
                SW_LOG_ERROR_ID( "Material.CollectionBindingInvalid", "Material '%#': property '%#' binds '%#' of '%#' - no such parameter, a shader global (the shader reads it from PassCB), or the property is not a float, vector or colour", _desc._name, binding._property.c_str(), binding._parameter.c_str(), binding._path );
                binding._bFailed = SW_TRUE;
                continue;
            }
            const float32 arrValue[4] = { pValue->_x, pValue->_y, pValue->_z, pValue->_w };
            if ( MaterialPacking::packFloatsIntoBuffer( *pProp, arrValue, count, _data._bytes ) )
            {
                binding._appliedGeneration = collectionGeneration;
                _bufferGeneration.bump( this );
            }
            else
            {
                binding._bFailed = SW_TRUE; // 패커가 이유를 남겼다
            }
        }
    }

    MaterialRenderBinding Material::updateRenderBinding( const MaterialRenderInputs& inputs )
    {
        syncRenderState( inputs );
        if ( _renderData == nullptr || _renderDataGeneration != _bufferGeneration.get() )
        {
            shared_ptr<MaterialRenderSnapshot> data = sw::make_shared<MaterialRenderSnapshot>();
            data->_bytes                            = _data._bytes;
            data->_elementStride                    = _elementStride;
#if defined( SW_DO_CHECKS )
            data->_debugName = hashed_string( getName() );
#endif
            copyTextureSRVs( data->_arrTextureSRV, shaderslot::kMaterialTextureCount );
            _renderData           = std::move( data );
            _renderDataGeneration = _bufferGeneration.get();
        }
        return MaterialRenderBinding{ _renderProxy, _renderData };
    }

    bool Material::ensureShaderLayout( RHIBackend backend, const MaterialRenderInputs& inputs )
    {
        // 머티리얼 바이트의 기준은 .material 의 프로퍼티 순서가 아니라 셰이더의 Material::Data 원소 레이아웃이다(언리얼도
        // 머티리얼 파라미터 레이아웃을 셰이더에서 가져온다). 로드 경로에서도 맞춰야 한다 — XML 순서로 패킹하면 stride 가 0 이고,
        // 그러면 GPUScene 이 CB 크기(256)를 stride 로 써서 원소 1 부터 어긋난다.
        //
        // "맞췄다" 표시는 다시 로드(XML 순서로 다시 쌓는다)가 풀고(applyProperties), 리플렉션 캐시를 비우면 낡는다.
        // 표시가 남으면 XML 순서 바이트와 옛 stride 가 함께 올라간다.
        if ( _desc._shaderPath.empty() )
            return false;
        if ( isShaderLayoutSynced( backend, inputs ) )
            return _elementStride != 0;
        const shared_ptr<const ShaderReflectionData> pReflection = reflectMaterialSchema( backend );
        return applyShaderLayout( backend, inputs, pReflection.get() );
    }

    bool Material::applyShaderLayout( RHIBackend backend, const MaterialRenderInputs& inputs, const ShaderReflectionData* pReflection )
    {
        _bShaderLayoutSynced         = SW_TRUE;
        _shaderLayoutBackend         = backend;
        _shaderLayoutCacheGeneration = inputs._shaderReflectionGeneration;
        if ( pReflection == nullptr )
        {
            SW_LOG_ERROR_ID( "Material.ShaderReflectionMaterialNot", "Shader reflection for material '%#' not found ('%#') - clearing the bytes and not uploading.", _desc._name.c_str(), _desc._shaderPath.c_str() );
            discardBytesAfterLayoutError();
            return false;
        }
        const bool bAllPacked = syncPropertiesFromReflection( *pReflection );
        return bAllPacked && _elementStride != 0;
    }

    void Material::ensureShaderLayouts( const vector<Material*>& listMaterial, const MaterialRenderInputs& inputs )
    {
        struct PendingLayout
        {
            Material*                              _pMaterial{ nullptr };
            RHIBackend                             _backend{};
            shared_ptr<const ShaderReflectionData> _pReflection{};
        };
        vector<PendingLayout>    listPending;
        unordered_set<Material*> uniqueSeen;
        for ( Material* const pMaterial : listMaterial )
        {
            const bool bNoDevice = pMaterial == nullptr || pMaterial->_pRHIDevice == nullptr;
            if ( bNoDevice || pMaterial->_desc._shaderPath.empty() )
                continue;
            const RHIBackend backend = pMaterial->_pRHIDevice->getBackendType();
            if ( pMaterial->isShaderLayoutSynced( backend, inputs ) || uniqueSeen.insert( pMaterial ).second == false )
                continue;
            PendingLayout pending{};
            pending._pMaterial = pMaterial;
            pending._backend   = backend;
            listPending.push_back( std::move( pending ) );
        }
        // 본문은 머티리얼을 읽기만 하고(경로 · define · 셰이더 캐시) 제 칸(`_pReflection`)에만 쓴다. 공유 쓰기(맞추기)는 끝난 뒤 목록 차례로 한다.
        EngineThreadAccess::parallelFor( span<PendingLayout>( listPending ), ParallelSchedule::byCost(), []( uint32, PendingLayout& pending )
        { pending._pReflection = pending._pMaterial->reflectMaterialSchema( pending._backend ); } );
        for ( PendingLayout& pending : listPending )
        {
            (void)pending._pMaterial->applyShaderLayout( pending._backend, inputs, pending._pReflection.get() ); // 실패 오류는 맞추는 쪽이 남겼다
        }
    }

    vector<string> Material::getShaderLayoutDefines() const
    {
        return MaterialInternal::makeLayoutDefines( _desc, _data._listProperty );
    }

    shared_ptr<const ShaderReflectionData> Material::reflectMaterialSchema( RHIBackend targetFormat ) const
    {
        return MaterialInternal::reflectSchema( MaterialInternal::makeSchemaDesc( _desc, _data._listProperty, targetFormat ) );
    }

    bool Material::isShaderLayoutSynced( RHIBackend backend, const MaterialRenderInputs& inputs ) const
    {
        return _bShaderLayoutSynced != SW_FALSE && _shaderLayoutBackend == backend && _shaderLayoutCacheGeneration == inputs._shaderReflectionGeneration;
    }

    bool Material::syncPropertiesFromReflection( const ShaderReflectionData& reflectionData )
    {
        if ( reflectionData._listConstantBuffer.empty() && reflectionData._listStructuredElement.empty() )
            return true;

        // 스키마 우선순위: GPUScene 머티리얼 데이터(g_SwMaterials 구조버퍼 원소) → MaterialCB. 둘 다 없으면 아래에서 경고하고 끝낸다.
        const ShaderBufferInfo* pSchemaCb = MaterialInternal::findSchemaBuffer( reflectionData._listStructuredElement, shaderslot::kArrEngineStructuredBufferName[EngineStructuredBuffer::Materials] );
        _elementStride                    = pSchemaCb != nullptr ? pSchemaCb->_totalSize : 0;
        if ( pSchemaCb == nullptr )
            pSchemaCb = MaterialInternal::findSchemaBuffer( reflectionData._listConstantBuffer, shaderslot::cbname::kMaterial );
        // 주의: "멤버가 있는 첫 상수버퍼" 로 폴백하지 않는다 — PassCB 를 머티리얼 레이아웃으로 착각해 조용히 엉뚱한
        // 오프셋에 값을 써 넣는다. 모든 셰이더가 SW_MATERIAL_BEGIN/END(g_SwMaterials) 아니면 MaterialCB 를 선언하므로,
        // 못 찾으면 조용히 틀리지 않고 알린다.
        if ( pSchemaCb == nullptr )
        {
            SW_LOG_ERROR_ID( "Material.NoSchema", "The shader of material '%#' has no material schema ('%#') - declare SW_MATERIAL_BEGIN/END or MaterialCB.",
                             _desc._name.c_str(), _desc._shaderPath.c_str() );
            discardBytesAfterLayoutError();
            return false;
        }

        // 프로퍼티를 적지 않은 머티리얼도 같은 길이다. 셰이더 칸마다 "적지 않았다" 오류가 난다. 리플렉션으로 채우지 않는 것은 리플렉션이 어느 uint 가 텍스처 번호인지 모르기 때문이다.
        // 그 뜻은 `.material` 의 type 선언에만 있다(유니티 ShaderLab Properties 의 2D · 언리얼 텍스처 파라미터도 선언이 정한다).
        const bool bAllPacked = matchPropertiesToSchema( *pSchemaCb );
        packPropertiesIntoBytes( pSchemaCb->_totalSize );
        // 불일치는 오류다 — 일부만 맞춘 바이트(적지 않은 칸의 0 = Vulkan 의 첫 실제 텍스처)를 올리지 않는다. 바이트가 비면 렌더 사본도 비어
        // 렌더 스레드가 그 원소와 상수 버퍼를 건너뛴다(인스턴스 사본도 부모 바이트에서 만든다).
        if ( bAllPacked == false )
            discardBytesAfterLayoutError();
        return bAllPacked;
    }

    void Material::discardBytesAfterLayoutError()
    {
        _data._bytes.clear();
        _elementStride = 0;
        _bufferGeneration.bump( this );
    }

    bool Material::matchPropertiesToSchema( const ShaderBufferInfo& schema )
    {
        bool bAllPacked{ true };
        for ( MaterialProperty& prop : _data._listProperty )
        {
            // 키워드 · UI 전용 필드는 머티리얼 원소의 멤버가 아니다.
            // 텍스처는 멤버다(`uint ...Map`: 인덱스 · 서수). 다른 프로퍼티처럼 리플렉션 오프셋을 받는다. 건너뛰면 XML 순서로 쌓은 자리에
            // 남아, XML 순서가 셰이더 구조체와 다른 머티리얼(toon)에서 인덱스가 남의 칸에 들어가고 제 칸은 0(첫 실제 텍스처)이 된다.
            if ( MaterialPacking::isNonBufferType( prop._type ) )
                continue;

            const ShaderVariableInfo* pVar = VectorUtil::findIf( schema._listVariable, [&prop]( const ShaderVariableInfo& candidate )
            { return candidate._name == prop._name; } );
            if ( pVar == nullptr )
            {
                SW_LOG_ERROR_ID( "Material.PropertyNotInShader", "Material '%#' lists property '%#' that the shader struct does not have - remove it from the .material file (%#)",
                                 _desc._name.c_str(), prop._name.c_str(), _desc._shaderPath.c_str() );
                bAllPacked = false;
                continue;
            }
            const ShaderVariableInfo& var = *pVar;
            // 텍스처 칸은 셰이더에서 번호 하나(스칼라 uint)다. 선언과 셰이더 칸이 어긋나면 번호가 다른 뜻의 칸에 들어간다.
            const bool bScalarUint = var._scalar == ShaderScalarType::Uint && var._rows == 1 && var._columns == 1;
            if ( MaterialPacking::isTextureType( prop._type ) && bScalarUint == false )
            {
                SW_LOG_ERROR_ID( "Material.TextureFieldNotUint", "머티리얼 '%#' 의 텍스처 프로퍼티 '%#' 에 맞는 셰이더 칸이 스칼라 uint 가 아니다 - 셰이더 구조체의 칸을 uint 로 선언한다(%#)", _desc._name.c_str(),
                                 prop._name.c_str(), _desc._shaderPath.c_str() );
                bAllPacked = false;
                continue;
            }
            // 칸 형식은 셰이더가 정한다 — `.material` 에는 적지 않는다(언리얼 머티리얼 파라미터 · 유니티 ShaderLab Properties 도 칸 형식을 셰이더에서 얻는다). 리플렉션 전의 기본 형식(`getDefaultShaderTypeFor`)은 여기서 바뀐다.
            const MaterialPropertyType reflected = MaterialPacking::shaderTypeFromReflection( var );
            if ( reflected != MaterialPropertyType::Unknown )
            {
                prop._shaderType = reflected;
            }
            else if ( MaterialPacking::computePackedSizeOf( prop._shaderType ) != 0 && MaterialPacking::computePackedSizeOf( prop._shaderType ) != var._size )
            {
                SW_LOG_ERROR_ID( "Material.MaterialPropertySizeMismatch", "Material '%#' property '%#' size mismatch (shaderType %# bytes vs shader %#, %#)",
                                 _desc._name.c_str(), prop._name.c_str(), MaterialPacking::computePackedSizeOf( prop._shaderType ), var._size, _desc._shaderPath.c_str() );
                bAllPacked = false;
            }
            prop._offset = var._offset;
            prop._size   = var._size;
        }
        // 셰이더 구조체엔 있는데 머티리얼에 없는 필드는 값을 적은 사람이 없다 — 0 으로 채우지 않고 알린다(텍스처 인덱스의 0 은 Vulkan 의 첫 실제 텍스처다).
        for ( const ShaderVariableInfo& var : schema._listVariable )
        {
            const bool bListed = shaderslot::ShaderFieldNameUtil::isMaterialPaddingField( var._name ) || // 채움 칸(SW_MATERIAL_PADDING)은 적지 않는다
                                 ContainerUtil::containsIf( _data._listProperty, [&var]( const MaterialProperty& prop )
            { return prop._name == var._name; } );
            if ( bListed == false )
            {
                SW_LOG_ERROR_ID( "Material.ShaderFieldNotListed", "Material '%#' does not list shader field '%#' - add it to the .material file (%#)", _desc._name.c_str(), var._name.c_str(), _desc._shaderPath.c_str() );
                bAllPacked = false;
            }
        }
        return bAllPacked;
    }

    void Material::packPropertiesIntoBytes( uint32 minimumByteSize )
    {
        uint32 maxEnd = minimumByteSize;
        for ( const MaterialProperty& prop : _data._listProperty )
        {
            if ( MaterialPacking::isNonBufferType( prop._type ) == false )
                maxEnd = MathUtil::max( maxEnd, prop._offset + prop._size );
        }
        _data._bytes.assign( maxEnd, 0 );
        for ( MaterialProperty& prop : _data._listProperty )
        {
            MaterialPacking::packPropertyIntoBuffer( prop, _data._bytes );
        }

        _data._bytes.resize( MathUtil::align( static_cast<uint32>( _data._bytes.size() ), constant::render::kConstantBufferAlignment ), 0 );
        ++_layoutGeneration;
        _bufferGeneration.bump( this );
    }

    void Material::rebuildPackedBuffer()
    {
        // 리플렉션이 오프셋을 준 재질은 그 값을 그대로 쓰고, 하나도 없을 때만 HLSL 규칙으로 차례대로 쌓는다.
        bool bSequential{ true };
        for ( const MaterialProperty& prop : _data._listProperty )
        {
            if ( MaterialPacking::isNonBufferType( prop._type ) == false && prop._offset != 0 )
                bSequential = false;
        }

        uint32 currentOffset{ 0 };
        for ( MaterialProperty& prop : _data._listProperty )
        {
            if ( MaterialPacking::isNonBufferType( prop._type ) )
            {
                prop._offset = 0;
                prop._size   = 0;
                continue;
            }
            MaterialPacking::resolvePackedLayout( prop );
            if ( bSequential )
            {
                currentOffset = MaterialPacking::alignOffset( currentOffset, prop._size );
                prop._offset  = currentOffset;
                currentOffset += prop._size;
            }
        }
        packPropertiesIntoBytes( 0 );
    }

    bool Material::setParameter( const hashed_string& name, string_view value )
    {
        MaterialProperty* pProp = findProperty( name );
        if ( pProp == nullptr )
            return false;
        const bool              bKeyword = pProp->usesShaderKeyword();
        const StateChangeType   type     = bKeyword ? StateChangeType::Permutation : StateChangeType::Parameter;
        const ScopedStateChange change( type, this, getName(), name, [pProp]
        { return pProp->getValueText(); } );
        // 쓰지 못한 글(모르는 enum 이름 등)은 프로퍼티 값으로도 남기지 않는다 — 버퍼와 저장되는 값이 어긋나지 않게.
        string previousValue = std::move( pProp->_value );
        pProp->_value        = value;
        if ( MaterialPacking::packPropertyIntoBuffer( *pProp, _data._bytes ) == false )
        {
            pProp->_value = std::move( previousValue );
            return false;
        }
        _bufferGeneration.bump( this );

        if ( bKeyword )
            _defineCache.markChanged( this ); // 키워드 · 불 프로퍼티는 define 이다 — 이 머티리얼을 쓰는 칸이 해시를 다시 구한다

        return true;
    }

    bool Material::setTextureParameter( const hashed_string& name, uint32 shaderTextureIndex )
    {
        MaterialProperty* pProp = findProperty( name );
        if ( pProp == nullptr )
            return false;
        if ( MaterialPacking::isTextureType( pProp->_type ) == false )
            return false;
        // 실행 중의 번호는 `_textureIndex` 에만 둔다(패킹이 먼저 읽는다). `_value` 는 저작 값이라 저장(`saveToString`)이 그대로 쓴다 — 번호를 섞지 않는다.
        pProp->_textureIndex = shaderTextureIndex;
        if ( MaterialPacking::packPropertyIntoBuffer( *pProp, _data._bytes ) == false )
            return false;
        _bufferGeneration.bump( this );
        return true;
    }

    bool Material::setStaticSwitch( const hashed_string& name, bool bEnabled )
    {
        MaterialStaticSwitch* pSwitch = _desc._permutations.findSwitch( name, true );
        if ( pSwitch == nullptr )
        {
            SW_LOG_ERROR_ID( "Material.StaticSwitchUnknown", "Material '%#' has no static switch '%#' - only declared runtime switches (bShaderFeature=\"0\") can change", _desc._name.c_str(),
                             name.c_str() );
            return false;
        }
        if ( pSwitch->_bShaderFeature != SW_FALSE )
        {
            SW_LOG_ERROR_ID( "Material.StaticSwitchNotRuntime", "Material '%#': static switch '%#' is a shader feature (bShaderFeature=\"1\") - only its asset state is cooked, so it cannot change at runtime (declare it bShaderFeature=\"0\")",
                             _desc._name.c_str(), name.c_str() );
            return false;
        }
        if ( pSwitch->_bEnabled != bEnabled )
        {
            const ScopedStateChange change( StateChangeType::Permutation, this, getName(), name, [pSwitch]
            { return string( pSwitch->_bEnabled ? "on" : "off" ); } );
            pSwitch->_bEnabled = bEnabled;
            _defineCache.markChanged( this );
            const hashed_string switchName{ string_view( pSwitch->_name ) };                   // @p name 은 키워드일 수 있다
            if ( VectorUtil::removeSingleSwap( _listToggledSwitchName, switchName ) == false ) // 들어 있었으면 파일 상태로 돌아온 것이다
                _listToggledSwitchName.push_back( switchName );
        }
        return true;
    }

    uint32 Material::restoreFileValues()
    {
        const vector<hashed_string> listToggledName = _listToggledSwitchName; // `setStaticSwitch` 가 되돌리며 목록에서 뺀다
        uint32                      restoredCount{ 0 };
        for ( const hashed_string& name : listToggledName )
        {
            const MaterialStaticSwitch* const pSwitch = _desc._permutations.findSwitch( name, false );
            if ( pSwitch != nullptr && setStaticSwitch( name, pSwitch->_bEnabled == false ) )
                ++restoredCount;
        }
        return restoredCount;
    }

    MaterialParameterHandle Material::findParameter( const hashed_string& name ) const
    {
        MaterialParameterHandle handle;
        handle._index            = VectorUtil::findIndex<uint32>( _listPropertyName, name ).value_or( constant::InvalidIndex::kUint32 );
        handle._layoutGeneration = _layoutGeneration;
        return handle;
    }

    const MaterialProperty* Material::resolveProperty( const hashed_string& name, MaterialParameterHandle& inoutHandle ) const
    {
        if ( inoutHandle._layoutGeneration != _layoutGeneration )
            inoutHandle = findParameter( name );
        return findPropertyByHandle( inoutHandle );
    }

    const MaterialProperty* Material::findPropertyByHandle( const MaterialParameterHandle& handle ) const
    {
        const bool bCurrent = handle._layoutGeneration == _layoutGeneration && handle._index < _data._listProperty.size();
        return bCurrent ? &_data._listProperty[handle._index] : nullptr;
    }

    const MaterialProperty* Material::findProperty( const hashed_string& name ) const
    {
        return findPropertyByHandle( findParameter( name ) );
    }

    MaterialProperty* Material::findProperty( const hashed_string& name )
    {
        return const_cast<MaterialProperty*>( static_cast<const Material*>( this )->findProperty( name ) );
    }

    const void* Material::getParameterData( const hashed_string& name, uint32 sizeBytes ) const
    {
        const MaterialProperty* pProp = findProperty( name );
        if ( pProp == nullptr || MaterialPacking::isNonBufferType( pProp->_type ) )
            return nullptr;
        return static_cast<size_t>( pProp->_offset ) + sizeBytes <= _data._bytes.size() ? _data._bytes.data() + pProp->_offset : nullptr;
    }

    bool Material::isKeywordEnabled( string_view keyword ) const
    {
        return MaterialPermutation::hasDefineName( getCachedShaderDefines(), keyword );
    }

    const vector<string>& Material::getCachedShaderDefines() const
    {
        _defineCache.refresh( [this]( vector<string>& outListDefine ) -> uint64
        {
            computeShaderDefines( _desc, _data._listProperty, _desc._permutations, _qualityLevel, _maxShaderLOD, outListDefine );
            return computePermutationHash( outListDefine );
        } );
        return _defineCache._listDefine;
    }

    uint64 Material::computePermutationHash( const vector<string>& listDefine ) const
    {
        // define 목록의 해시는 쿠커 · 바이너리 이름과 같은 함수 하나로 낸다(`FOO` → `FOO=1` 정규화, 정렬). 머티리얼 define 에는 텍스처 칸 수가 늘 있어 0 이 나오지 않는다.
        const uint64 defineHash           = ShaderCooker::computePermutationHash( listDefine );
        const uint64 renderPropertiesHash = getRenderPropertiesHash();
        return renderPropertiesHash != 0 ? Hash::compute<HashAlgorithm::Local>( defineHash, renderPropertiesHash ) : defineHash;
    }

    void Material::computeShaderDefines( const MaterialDef& desc, const vector<MaterialProperty>& listProperty, const MaterialPermutationDef& permutationDesc, MaterialQualityLevel qualityLevel,
                                         uint32 maxShaderLOD, vector<string>& outListDefine )
    {
        outListDefine.clear();
        for ( const string& defineString : permutationDesc._listAlwaysDefine )
        {
            MaterialPermutation::appendUniqueDefine( outListDefine, defineString );
        }

        MaterialPermutation::appendSurfaceModelDefines( desc._surfaceModel, outListDefine );
        if ( permutationDesc.hasAlwaysDefine( kMaterialQualitySwitchDefine ) ) // 품질을 읽지 않는 셰이더의 머티리얼은 단계마다 변형을 가르지 않는다
            MaterialPermutation::appendQualityDefines( permutationDesc._quality, qualityLevel, outListDefine );
        MaterialPermutation::appendShaderLODDefine( permutationDesc._shaderLOD, maxShaderLOD, outListDefine );
        MaterialPermutation::appendUsageDefines( permutationDesc._usage, outListDefine );

        // 칸이 내는 define — 쿠커도 이 목록을 읽는다.
        // 텍스처 칸 수 — 에뮬 백엔드의 고정 서수 0..N-1 이고, 웹은 셰이더가 이 칸만 선언한다(binding_texture.hlsli SW_MATERIAL_TEXTURE_SLOT_LIMIT).
        MaterialPermutation::appendUniqueDefine( outListDefine, MaterialPermutation::makeTextureCountDefine( MaterialInternal::countTextureSlots( listProperty ) ) );
        if ( desc._alphaMode == MaterialAlphaMode::Mask )
            MaterialPermutation::appendUniqueDefine( outListDefine, kMaterialAlphaCutoffDefine );
        if ( desc._bTwoSidedLighting != SW_FALSE )
            MaterialPermutation::appendUniqueDefine( outListDefine, kMaterialTwoSidedDefine );
        const BlendTargetState& blend = desc._renderStateOverride._arrBlendTarget[0];
        if ( desc._renderStateOverride._blendTargetCount > 0 && blend._bEnableBlend != SW_FALSE )
        {
            if ( blend._destinationColor == BlendFactor::One )
                MaterialPermutation::appendUniqueDefine( outListDefine, kMaterialBlendAdditiveDefine );
            else if ( blend._sourceColor == BlendFactor::DstColor && blend._destinationColor == BlendFactor::Zero )
                MaterialPermutation::appendUniqueDefine( outListDefine, kMaterialBlendMultiplyDefine );
            else if ( blend._sourceColor == BlendFactor::One && blend._destinationColor == BlendFactor::InvSourceAlpha )
                MaterialPermutation::appendUniqueDefine( outListDefine, kMaterialBlendPremultipliedDefine );
        }

        for ( const MaterialStaticSwitch& entry : permutationDesc._listStaticSwitch )
        {
            MaterialPermutation::appendUniqueDefine( outListDefine, entry._bEnabled != 0 ? entry._keyword : entry._keywordOff );
        }

        for ( const MaterialMultiCompile& mc : permutationDesc._listMultiCompile )
        {
            MaterialPermutation::appendUniqueDefine( outListDefine, mc._selected );
        }

        for ( const MaterialProperty& prop : listProperty )
        {
            if ( prop.usesShaderKeyword() == false )
                continue;
            // 정적 종류다 — 인스턴스는 덮지 못한다(`MaterialInstance::rejectStaticValue`). 값을 읽지 못하면 parseBoolToken 이 오류로 남긴다(로드가 이미 거부한다).
            bool bKeywordOn{ false };
            if ( MaterialPacking::parseBoolToken( prop._value, prop._name, "Material.BooleanKeywordUnreadable", bKeywordOn ) && bKeywordOn )
                MaterialPermutation::appendUniqueDefine( outListDefine, prop._shaderKeyword );
        }

        VectorUtil::sort( outListDefine );
    }

    void Material::collectRuntimeSwitchVariants( vector<vector<string>>& outListDefine, vector<uint64>& outListPermutationHash ) const
    {
        MaterialInternal::collectRuntimeSwitchDefines( _desc, _data._listProperty, _qualityLevel, _maxShaderLOD, outListDefine );
        outListPermutationHash.clear();
        for ( const vector<string>& listDefine : outListDefine )
        {
            outListPermutationHash.push_back( computePermutationHash( listDefine ) );
        }
    }

    void Material::setQualityCap( MaterialQualityLevel level, uint32 maxShaderLOD )
    {
        if ( _qualityLevel == level && _maxShaderLOD == maxShaderLOD )
            return;
        _qualityLevel = level;
        _maxShaderLOD = maxShaderLOD;
        _defineCache.markChanged( this );
    }

    void Material::computeBaseShaderDefines( vector<string>& outListDefine ) const
    {
        MaterialPermutationDef baseDesc = _desc._permutations;
        vector<size_t>         listRuntimeSwitch;
        // 상한을 넘은 머티리얼은 끈 조합이 쿠킹되지 않는다(`collectRuntimeSwitchVariants`) — 에셋 상태를 기본으로 둔다.
        if ( baseDesc.collectCookedRuntimeSwitches( listRuntimeSwitch ) )
        {
            for ( const size_t switchIndex : listRuntimeSwitch )
            {
                baseDesc._listStaticSwitch[switchIndex]._bEnabled = false;
            }
        }
        computeShaderDefines( _desc, _data._listProperty, baseDesc, _qualityLevel, _maxShaderLOD, outListDefine );
    }

    uint64 Material::getRenderPropertiesHash() const
    {
        const bool bNoProperties = _desc._renderQueue == 0 && _desc._renderStateOverride.hasAny() == false;
        return bNoProperties ? 0u : Hash::compute<HashAlgorithm::Local>( _desc._renderStateOverride.computeHash(), static_cast<uint64>( static_cast<uint32>( _desc._renderQueue ) ) + 1u );
    }

    void Material::setShaderPath( string_view shaderPath )
    {
        if ( _desc._shaderPath == shaderPath )
            return;
        _desc._shaderPath = shaderPath;
        _shaderPathHash   = Hash::compute( _desc._shaderPath, TextCase::Exact );
    }

    uint64 Material::getPreviousPermutationHash() const
    {
        getCachedShaderDefines();
        return _defineCache._previousHash;
    }

    uint64 Material::getPermutationHash() const
    {
        getCachedShaderDefines();
        return _defineCache._hash;
    }

    bool Material::tryGetScalarParameter( const hashed_string& name, float32& outValue ) const
    {
        const void* const pData = getParameterData( name, sizeof( float32 ) );
        if ( pData == nullptr )
            return false;
        Memory::copy( &outValue, pData, sizeof( float32 ) );
        return true;
    }

    optional<Material::Definition> Material::readAssetDefinition( const AssetID& assetID, MaterialQualityLevel qualityLevel, uint32 maxShaderLOD )
    {
        string text;
        if ( AssetIO::readTextAsset( assetID, text ) == false )
            return nullopt;
        return readDefinition( text, assetID.view(), AssetComposer::forSchema( &MaterialXML::makeInheritanceSchema ).withAsset( assetID ), qualityLevel, maxShaderLOD );
    }

    bool Material::loadFromAsset( const AssetID& assetID )
    {
        optional<Definition> definition = readAssetDefinition( assetID, _qualityLevel, _maxShaderLOD );
        if ( definition.has_value() == false )
            return false;
        applyDefinition( std::move( *definition ) );
        return true;
    }

    bool Material::loadFromFile( const AbsolutePath& diskPath )
    {
        XMLDocument doc;
        if ( doc.loadFromFile( diskPath ) == false )
            return false;
        return loadFromDetachedText( doc.saveToString() );
    }

    bool Material::saveToFile( const AbsolutePath& absPath ) const
    {
        // 부모를 가리키면 부모와 다른 칸만 쓴다 — 펼친 글을 빼지 않은 짝으로 함께 넘긴다(조건이 정한 칸을 부모 값으로 되돌린 편집도 조건에 든다).
        XMLDocument doc;
        XMLDocument fullDoc;
        if ( doc.parse( saveToString() ) == false || fullDoc.parse( saveFullToString() ) == false )
            return false;
        return AssetSaveUtil::saveText( absPath, AssetSaveUtil::SaveText::makeWithComplete( doc.saveToString(), fullDoc.saveToString() ) );
    }

    string Material::saveToString() const
    {
        string fullText = saveFullToString(); // const 면 아래 반환이 복사가 된다
        if ( _desc._parentPath.empty() )
            return fullText;
        // 부모를 가리키는 머티리얼은 부모와 다른 칸만 적는다 — 에디터 저장이 부모 구조를 펼쳐 견본 칸을 다시 베끼지 않게.
        // 부모도 같은 직렬화로 펼친 글과 맞댄다 — 손으로 쓴 원문(`0.0` · 빠진 기본 속성)과 비교하면 같은 값도 다르게 보인다.
        const shared_ptr<Material> parent = Material::create();
        string                     deltaText;
        if ( parent->loadFromAsset( AssetID{ _desc._parentPath } ) &&
             DataInheritance::tryMakeDelta( fullText, parent->saveFullToString(), MaterialXML::makeInheritanceSchema(), _desc._parentPath, deltaText ) )
            return deltaText;
        // 모든 칸을 적어 부모를 끊지 않는다 — 빈 글을 돌려 저장이 실패로 드러나게 한다.
        SW_LOG_ERROR_ID( "Material.SaveParentDeltaFailed", "Material '%#' could not be written as a delta of parent '%#' - it is not saved", _desc._name, _desc._parentPath );
        return string{};
    }

    string Material::saveFullToString() const
    {
        XMLDocument doc;
        XMLNode     root = doc.appendRoot( "MaterialDef" );

        AssetXMLFormat::writeXMLVersion( root, Material::kAssetType._formatVersion );
        // 루트의 속성 칸은 기본값도 모두 쓴다 — 부모와 다른 칸만 남기는 차이(`DataInheritance::tryMakeDelta`)가 적지 않은 칸을 부모 값으로 읽는다. 자식 원소는 아래 `append…` 가 쓴다.
        MaterialRootParams rootParams;
        rootParams._name              = _desc._name;
        rootParams._shaderPath        = _desc._shaderPath;
        rootParams._alphaMode         = _desc._alphaMode;
        rootParams._surfaceModel      = _desc._surfaceModel;
        rootParams._renderQueue       = _desc._renderQueue;
        rootParams._bTwoSidedLighting = _desc._bTwoSidedLighting != SW_FALSE;
        rootParams._blendPreset       = _desc._blendPreset;
        // 문턱값의 정본은 프로퍼티다(에디터가 고친다). Mask 가 아니면 칸은 쓰지 않는 값이라 기본값으로 둔다(읽을 때 다른 값은 오류다).
        if ( _desc._alphaMode == MaterialAlphaMode::Mask )
        {
            float32 cutoff = _desc._alphaCutoff;
            if ( tryGetScalarParameter( kMaterialStandardProperties._alphaCutoff.makeName(), cutoff ) == false )
                cutoff = _desc._alphaCutoff;
            rootParams._alphaCutoff = cutoff;
        }
        XMLFields::writeEveryAttribute( root, rootParams );
        MaterialXML::appendRenderProperties( root, _desc );

        MaterialXML::appendPropertyNodes( root, _data._listProperty );
        MaterialXML::appendPermutationNode( root, _desc._permutations );
        return doc.saveToString();
    }

    bool Material::loadFromDetachedText( string_view xmlText )
    {
        optional<Definition> definition = readDefinition( xmlText, "<material>", AssetComposer::forSchema( &MaterialXML::makeInheritanceSchema ), _qualityLevel, _maxShaderLOD );
        if ( definition.has_value() == false )
            return false;
        applyDefinition( std::move( *definition ) );
        return true;
    }

    optional<Material::Definition> Material::readDefinition( string_view xmlText, string_view sourceLabel, const AssetComposer& context, MaterialQualityLevel qualityLevel, uint32 maxShaderLOD )
    {
        // 부모를 가리키면(`_base="..."`) 부모 칸 위에 자식이 적은 칸만 덮은 한 벌로 펼친 뒤 읽는다 — 손 머티리얼이 견본 칸을 베끼지 않게.
        const string parentPath = DataInheritance::findBasePath( xmlText ); // 저장이 부모와의 차이로 쓴다
        XMLDocument  doc;
        if ( DataDocumentUtil::parseComposed( doc, xmlText, sourceLabel, context ) == false )
            return nullopt;

        XMLNode root = doc.getRoot( "MaterialDef" );
        if ( root.isValid() == false )
            return nullopt;

        if ( AssetXMLFormat::upgradeToCurrentXMLVersion( Material::kAssetType, root ) == false )
            return nullopt;

        // 루트 칸(이름 · 셰이더 · 알파 모드)과 자식 원소(프로퍼티 · 순열 · 블렌드 타깃)는 스키마 하나로 읽는다 — 적지 않은 알파 모드는 불투명이고, 모르는 이름 · 원소는 로드 오류다(불투명으로 조용히 가지 않는다).
        // 렌더 상태 칸은 뒤의 `parseRenderProperties` 가 읽는다.
        const PropertyReadResult<MaterialRootParams> rootRead = XMLFields::readPropertiesAndReport<MaterialRootParams>( root, sourceLabel, &MaterialXML::isRenderStateAttribute );
        if ( rootRead._bValid == false )
            return nullopt;
        const MaterialRootParams& rootParams = rootRead._value;
        const string_view         sourceName = rootParams._name;
        optional<Definition>      definition{ Definition{} };
        MaterialDef&              desc         = definition->_desc;
        vector<MaterialProperty>& listProperty = definition->_listProperty;
        desc._name                             = rootParams._name;
        desc._parentPath                       = parentPath;
        desc._shaderPath                       = rootParams._shaderPath.path();

        for ( const MaterialPropertyParams& params : rootParams._listProperty )
        {
            optional<MaterialProperty> prop = MaterialXML::makeProperty( params );
            if ( prop.has_value() == false )
                return nullopt;
            listProperty.push_back( std::move( *prop ) );
        }

        desc._permutations = MaterialXML::makePermutation( rootParams._permutations );
        if ( MaterialXML::parseRenderProperties( root, rootParams, sourceName, desc ) == false )
            return nullopt;
        if ( MaterialPermutation::validateTagNames( desc, listProperty, sourceLabel ) == false )
            return nullopt;
        // 그리기 목록과 셰이더가 어긋난 머티리얼은 읽지 않는다 — 블렌드 define 과 알파 모드가 다르면 알파가 새거나 불투명 목록에서 섞인다. 나머지 기능 조합은 아래 `validateFeatures` 가 본다.
        const bool bBlend       = desc._alphaMode == MaterialAlphaMode::Blend;
        const bool bTranslucent = desc._permutations.hasAlwaysDefine( kMaterialTranslucentDefine );
        if ( bTranslucent != bBlend )
        {
            SW_LOG_ERROR_ID( "Material.DrawListMismatch", "Material '%#' (%#): alphaMode Blend %#, %# %# - the define goes with Blend and only with Blend", desc._name, sourceLabel,
                             bBlend ? "yes" : "no", kMaterialTranslucentDefine, bTranslucent ? "yes" : "no" );
            return nullopt;
        }

        // 적은 문턱값은 셰이더가 읽는 프로퍼티로 간다. 프로퍼티가 없는 셰이더(문턱이 코드에 있다)에는 기본값 밖의 값을 받아 줄 곳이 없다.
        if ( rootParams._alphaCutoff.has_value() )
        {
            const string_view cutoffName = kMaterialStandardProperties._alphaCutoff._name; // 셰이더의 `MaterialSurface._alphaCutoff` 를 채운다
            bool              bApplied   = false;
            for ( MaterialProperty& prop : listProperty )
            {
                if ( string_view( prop._name ) != cutoffName )
                    continue;
                prop._value = to_string( desc._alphaCutoff );
                bApplied    = true;
            }
            if ( bApplied == false && desc._alphaCutoff != MaterialDef{}._alphaCutoff )
            {
                SW_LOG_ERROR_ID( "Material.AlphaCutoffNoProperty", "%#: alphaCutoff has nowhere to go - the material has no %# property", sourceName, cutoffName );
                return nullopt;
            }
        }
        // 낼 수 있는 조합(에셋 상태 + 런타임 스위치)마다 입히기 전에 본다. 켤 수 있는 스위치가 그려지지 않는 조합을 만들면 여기서 멈춘다(배포에서 켠 뒤 사라지지 않게).
        // 에뮬 백엔드(DX11 · GL · WebGPU)는 머티리얼 텍스처를 고정 칸 `shaderslot::kMaterialTextureCount` 개에만 건다. 같은 플랫폼의 대체 백엔드라 넘으면 백엔드와 무관하게 로드 오류다
        // (언리얼도 SM5 샘플러 16 개를 넘으면 머티리얼 컴파일 오류다). shortcut: Vulkan 하나인 Android 전용 머티리얼도 막는다 — 그 요구가 생기면 대상 플랫폼의 백엔드 목록으로 가른다.
        const uint32 textureCount = MaterialInternal::countTextureProperties( listProperty );
        if ( textureCount > shaderslot::kMaterialTextureCount )
        {
            SW_LOG_ERROR_ID( "Material.TooManyTextures", "Material '%#' (%#): %# texture properties - DX11, OpenGL and WebGPU bind at most %#", desc._name, sourceLabel, textureCount,
                             shaderslot::kMaterialTextureCount );
            return nullopt;
        }
        vector<vector<string>> listVariantDefine;
        MaterialInternal::collectRuntimeSwitchDefines( desc, listProperty, qualityLevel, maxShaderLOD, listVariantDefine );
        bool bSupported = true;
        for ( const vector<string>& listDefine : listVariantDefine )
        {
            bSupported = MaterialPermutation::validateFeatures( desc, listProperty, listDefine, sourceLabel ) && bSupported;
        }
        if ( bSupported == false )
            return nullopt;
        return definition;
    }

    void Material::applyDefinition( Definition&& definition )
    {
        _desc           = std::move( definition._desc );
        _shaderPathHash = Hash::compute( _desc._shaderPath, TextCase::Exact );

        _listToggledSwitchName.clear();
        ++_loadGeneration; // 인스턴스의 정의 캐시가 다시 만든다 — 부모 해시가 같아도 덮은 칸의 뜻이 바뀌었을 수 있다
        // 다시 읽기(에디터 미리보기 · 머티리얼 패널)는 같은 객체를 제자리에서 바꾼다 — 셰이더 · define 이 달라졌을 수 있다. 주인을 적어 장면 빌더가 이 머티리얼을 쓰는 칸만 다시 모은다.
        _defineCache.markChanged( this );
        applyProperties( std::move( definition._listProperty ) );
        rebuildCollectionBindings( definition._listCollection );
    }

    void Material::applyProperties( vector<MaterialProperty>&& listProperty )
    {
        _data._listProperty = std::move( listProperty );
        rebuildPropertyNames();
        // 다시 로드하면 프로퍼티가 XML 순서로 다시 쌓인다 — 셰이더 레이아웃에 맞춘 상태도 함께 풀어야 다음 ensureShaderLayout 이 다시 맞춘다.
        // 표시가 남으면 XML 순서 바이트와 옛 stride 가 함께 GPUScene 에 올라간다(셰이더가 읽는 자리에 다른 프로퍼티 값).
        _bShaderLayoutSynced = SW_FALSE;
        _elementStride       = 0;
        rebuildPackedBuffer();
        // 바이트를 새로 쌓았다 — 렌더 값 변경 기록에 이 머티리얼을 적어 다음 맞추기가 이것과 그 인스턴스의 원소를 다시 맞춘다(레이아웃 맞추기는 그때 `syncRenderState` 가 한다).
        _bufferGeneration.bump( this );
    }

    void Material::rebuildPropertyNames()
    {
        _listPropertyName.clear();
        _listPropertyName.reserve( _data._listProperty.size() );
        for ( const MaterialProperty& prop : _data._listProperty )
        {
            _listPropertyName.push_back( hashed_string( prop._name.c_str() ) );
        }
        ++_layoutGeneration;
    }
} // namespace sw
