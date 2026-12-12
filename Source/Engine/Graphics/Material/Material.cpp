#include "pch.h"

#include "Engine/Graphics/Material/Material.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/Hash.h"

#include "Engine/Asset/AssetLoadProfilerSubsystem.h"
#include "Engine/Asset/AssetManager.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Config/EngineDefaultAssets.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Graphics/Material/MaterialCache.h"
#include "Engine/Graphics/Material/MaterialInstance.h"
#include "Engine/Graphics/Material/MaterialPacking.h"
#include "Engine/Graphics/Material/MaterialParameterCollection.h"
#include "Engine/Graphics/Material/MaterialPermutation.h"
#include "Engine/Graphics/Material/MaterialRenderProxy.h"
#include "Engine/Graphics/Material/MaterialXML.h"
#include "Engine/Graphics/RHI/Diagnostics/IBindlessIndexValidator.h"
#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/RHI/RHI.h"
#include "Engine/Graphics/RHI/RHIConstants.h"
#include "Engine/Graphics/RHI/RHIRenderResource.h"
#include "Engine/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Graphics/Shader/Compile/ShaderCacheSubsystem.h"
#include "Engine/Graphics/Shader/Compile/ShaderCompiler.h"
#include "Engine/Graphics/Shader/Compile/ShaderCooker.h"
#include "Engine/Graphics/Shader/Reflection/ShaderReflectionData.h"
#include "Engine/Graphics/Texture/Texture2D.h"
#include "Engine/Graphics/Texture/TextureCache.h"
#include "Engine/Serialization/Compose/AssetComposer.h"
#include "Engine/Serialization/Format/AssetXMLFormat.h"
#include "Engine/Serialization/Inherit/DataInheritance.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct MaterialInternal
        {
            /** @brief 텍스처 칸 수(텍스처 프로퍼티 수, 칸 상한까지)입니다(`Material::getTextureSlotCount` 의 본문 — 읽는 중인 새 목록에도 쓴다). */
            static uint32 countTextureSlots( const vector<MaterialProperty>& listProperty )
            {
                uint32 count = 0;
                for ( const MaterialProperty& prop : listProperty )
                {
                    count += MaterialPacking::isTextureType( prop._type ) ? 1u : 0u;
                }
                return MathUtil::min( count, shaderslot::kMaterialTextureCount );
            }

            /**
             * @brief 런타임 스위치 조합마다의 define 목록입니다(지금 상태가 0 번, 같은 목록은 한 번 — `Material::collectRuntimeSwitchVariants` 의 본문).
             * @details 정의 · 프로퍼티를 값으로 받는다. 읽기(`Material::loadComposed`)가 옮기기 전의 새 정의로 기능 조합을 판정한다.
             */
            static void collectRuntimeSwitchDefines( const MaterialDef& desc, const vector<MaterialProperty>& listProperty, MaterialQualityLevel qualityLevel, uint32 maxShaderLOD,
                                                     vector<vector<string>>& outListDefine )
            {
                outListDefine.clear();
                vector<string> listBaseDefine;
                Material::computeShaderDefines( desc, listProperty, desc._permutations, qualityLevel, maxShaderLOD, listBaseDefine );
                outListDefine.push_back( std::move( listBaseDefine ) );
                vector<size_t>                      listRuntimeSwitch;
                const vector<MaterialStaticSwitch>& listSwitch = desc._permutations._listStaticSwitch;
                for ( size_t switchIndex = 0; switchIndex < listSwitch.size(); ++switchIndex )
                {
                    if ( listSwitch[switchIndex]._bShaderFeature == SW_FALSE )
                        listRuntimeSwitch.push_back( switchIndex );
                }
                if ( listRuntimeSwitch.empty() )
                    return;
                if ( listRuntimeSwitch.size() > Material::kMaxRuntimeStaticSwitchCount )
                {
                    SW_LOG_ERROR_ID( "Material.RuntimeStaticSwitchLimit",
                                     "Material '%#' has %# runtime static switches (bShaderFeature=\"0\") - only %# get every combination cooked and pre-built; the asset state alone is used",
                                     desc._name.c_str(), listRuntimeSwitch.size(), Material::kMaxRuntimeStaticSwitchCount );
                    return;
                }
                MaterialPermutationDef variantDesc = desc._permutations;
                vector<string>         listDefine;
                const uint32           comboCount = 1u << static_cast<uint32>( listRuntimeSwitch.size() );
                for ( uint32 combo = 0; combo < comboCount; ++combo )
                {
                    for ( size_t bit = 0; bit < listRuntimeSwitch.size(); ++bit )
                    {
                        variantDesc._listStaticSwitch[listRuntimeSwitch[bit]]._bEnabled = ( combo & ( 1u << bit ) ) != 0 ? 1 : 0;
                    }
                    Material::computeShaderDefines( desc, listProperty, variantDesc, qualityLevel, maxShaderLOD, listDefine );
                    if ( VectorUtil::contains( outListDefine, listDefine ) == false )
                        outListDefine.push_back( listDefine );
                }
            }
        };
    } // namespace

    MaterialProperty::MaterialProperty() noexcept
        : _type{ MaterialPropertyKind::Unknown }
        , _shaderType{ MaterialPropertyKind::Unknown }
        , _min{ 0.0f }
        , _max{ 1.0f }
        , _offset{ 0 }
        , _size{ 0 }
        , _textureIndex{ kInvalidDescriptorIndex }
        , _bHDR{ SW_FALSE }
        , _bSRGB{ SW_TRUE }
        , _bHidden{ SW_FALSE }
        , _bAdvanced{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    MaterialStaticSwitch::MaterialStaticSwitch() noexcept
        : _bEnabled{ SW_FALSE }
        , _bShaderFeature{ SW_TRUE }
        , _reserved{ 0 }
    {
    }

    bool MaterialPermutationDef::hasAlwaysDefine( string_view define ) const
    {
        return VectorUtil::containsIf( _listAlwaysDefine, [define]( const string& item )
        { return string_view( item ) == define; } );
    }

    bool MaterialPassFilter::shouldDraw( const vector<string>* pListMaterialDefine ) const
    {
        const auto hasDefine = [pListMaterialDefine]( const string& define )
        { return pListMaterialDefine != nullptr && VectorUtil::contains( *pListMaterialDefine, define ); };
        if ( _excludedDefine.empty() == false && hasDefine( _excludedDefine ) )
            return false;
        return _requiredDefine.empty() || hasDefine( _requiredDefine );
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
        , _renderProxy{ MaterialRenderProxy::create() }
        , _renderData{}
        , _renderDataGeneration{ 0 }
        , _elementStride{ 0 }
        , _bufferGeneration{}
        , _loadGeneration{ 0 }
        , _layoutGeneration{ 1 }
        , _shaderLayoutCacheGeneration{ 0 }
        , _shaderLayoutBackend{}
        , _pRHIDevice{ nullptr }
        , _listAcquiredTexturePath{}
        , _listTextureLoad{}
        , _listBorrowedTexturePath{}
        , _listTextureLoadOrdinal{}
        , _listMaterialTextureSRV{}
        , _listMaterialTextureName{}
        , _listCollectionBinding{}
        , _listPropertyName{}
        , _listCachedDefine{}
        , _cachedPermutationHash{ 0 }
        , _previousPermutationHash{ 0 }
        , _cachedShaderPathHash{ 0 }
        , _qualityLevel{ MaterialQualityLevel::Epic }
        , _maxShaderLOD{ MaterialPermutation::kNoShaderLODCap }
        , _bDefinesDirty{ SW_TRUE }
        , _bShaderPathHashDirty{ SW_TRUE }
        , _bShaderLayoutSynced{ SW_FALSE }
        , _bAwaitingColorSpace{ SW_FALSE }
        , _reservedMaterial{ 0 }
        , _renderResourceHook{ make_unique<RHIRenderResourceHook<Material>>( *this ) }
    {
    }

    Material::~Material()
    {
        // 색 공간 알림을 기다리던 중이면 지켜보기에서 먼저 뺀다. 다른 스레드의 묻기가 아래에서 놓는 텍스처를 읽지 않는다(`MaterialInstance` 소멸자와 같다).
        MaterialCache* const pCache = MaterialCache::findBound();
        if ( pCache != nullptr )
            pCache->getCompletionWatch().unwatch( this );
        if ( _pRHIDevice != nullptr )
            releaseRHI( _pRHIDevice );
    }

    bool Material::initialize( IRHIDevice* pRHI, const AssetID& assetID )
    {
        const string_view assetRelativePath = assetID.view();
        if ( pRHI == nullptr )
            return false;

        // 결과가 정해지기 전에는 그릴 수 없다. 어느 실패 경로로 나가든 마지막 값은 아래 `finishInitState` 가 정한다.
        setInitState( AsyncLoadState::Pending );
        struct InitStateFinish
        {
            Material& _material;
            bool      _bSucceeded{ false };
            ~InitStateFinish() { _material.setInitState( _bSucceeded ? AsyncLoadState::Ready : AsyncLoadState::Failed ); }
        } finishInitState{ *this };

        _pRHIDevice  = pRHI;
        _assetPath   = assetRelativePath;
        _assetIDHash = assetRelativePath.empty() ? 0u : Hash::compute( assetRelativePath, TextCase::IgnoreCase );

        // 못 읽은 머티리얼은 빈 값으로 올리지 않고 실패한다. 대신 그릴 것(마젠타 `missingmaterial`)은 부르는 쪽 한 곳이 정한다(`MeshComponent::resolveMaterialAsset`).
        AssetLoadScope loadScope( "Material", assetRelativePath );
        if ( loadFromAsset( assetID ) == false )
        {
            SW_LOG_ERROR_ID( "Material.MaterialFileCouldNot", "Material file '%#' could not be loaded", assetRelativePath );
            return false;
        }
        loadScope.beginPhase( AssetLoadPhase::Upload );

        // 상수 버퍼는 RHI 정렬 단위다(D3D12 CBV 256). 파라미터가 없는 머티리얼도 한 단위를 잡는다. 셰이더가 원소 하나를 읽는다.
        const uint32 bufferSize = MathUtil::align( MathUtil::max( static_cast<uint32>( _data._bytes.size() ), 1u ), constant::render::kConstantBufferAlignment );
        _data._bytes.resize( bufferSize, 0 );
        _bufferGeneration.bump( this ); // 크기를 256 정렬로 맞췄다

        if ( resolveTextureAssets( pRHI ) == false )
        {
            releaseRHI( pRHI ); // 반쯤 빌린 텍스처를 남기지 않는다
            return false;
        }

        // 셰이더 레이아웃도 여기(게임 스레드)서 맞춘다. 결과(레거시 MaterialCB 는 stride 0)는 사본(`getRenderBinding`)이 실어 간다.
        (void)ensureShaderLayout( pRHI->getBackendType(), MaterialRenderInputs::capture() );

        SW_LOG_INFO_ID( "Material.InitializedBytes", "Initialized '%#' (%# bytes, element stride %#)", _desc._name.c_str(), _data._bytes.size(), _elementStride );
        loadScope.setBytes( _data._bytes.size() );
        loadScope.setSucceeded();
        finishInitState._bSucceeded = true;
        return true;
    }

    bool Material::resolveTextureAssets( IRHIDevice* pRHI )
    {
        if ( pRHI == nullptr || engine::isEveryEngineSubsystemBound() == false )
            return true; // 엔진 서비스 없이 도는 도구 · 테스트는 텍스처를 풀지 않는다(텍스처 캐시가 없다)
        // 빌린 장치는 빌리는 이 자리에서 적는다. 늦은 색 공간 알림의 표지 다시 담기(`syncTextureDisplaySignals`)와 인스턴스 덮어쓰기(`getRHIDevice`)가 이 값을 본다.
        _pRHIDevice = pRHI;

        // DX12 · Vulkan 은 셰이더가 전역 bindless 인덱스로 힙 · 배열을 직접 읽는다. DX11 · GL 은 그게 안 되므로
        // (SM5.0 은 리소스 배열 동적 인덱싱이 없고, GL 은 SPIR-V 라 ARB_bindless_texture 를 못 쓴다) 엔진이
        // 머티리얼 텍스처를 t16..t31 고정 슬롯에 바인딩하고 CB 에는 서수를 넣는다.
        // 서수는 텍스처 프로퍼티의 차례(빈 칸 포함)로 고정한다 — 셰이더 변형이 그 수만큼만 칸을 선언하고(MATERIAL_TEXTURE_COUNT, 웹 단계 텍스처 한도),
        // 인스턴스가 빈 칸을 덮어써도 같은 서수다(언리얼 머티리얼의 텍스처 매개변수가 컴파일 때 칸을 받는 것과 같다).
        const bool    bNativeBindless = pRHI->supportsNativeBindlessSampling();
        TextureCache& textures        = engine::getSubsystem<AssetManager>().getAssetCache<TextureCache>();
        uint32        nextOrdinal     = 0;
        auto          recordSlot      = [this]( uint32 slot, const string& name, RHITextureSRVIndex srv )
        {
            if ( _listMaterialTextureSRV.size() <= slot )
            {
                _listMaterialTextureSRV.resize( slot + 1u, kInvalidDescriptorIndex );
                _listMaterialTextureName.resize( slot + 1u );
            }
            _listMaterialTextureSRV[slot]  = srv;
            _listMaterialTextureName[slot] = hashed_string( name.c_str() );
        };
        for ( const MaterialProperty& prop : _data._listProperty )
        {
            if ( MaterialPacking::isTextureType( prop._type ) == false )
                continue;
            const uint32 ordinal = nextOrdinal++;
            if ( prop._assetPath.empty() )
            {
                recordSlot( ordinal, prop._name, kInvalidDescriptorIndex ); // 빈 칸도 자리를 가진다 — 인스턴스가 이 서수로 덮어쓴다
                // 텍스처가 붙지 않은 필드는 머티리얼 데이터에 kInvalidDescriptorIndex 로 실려 셰이더로 간다(`BindlessIndexCheck::TraceAbsent` 면 자리를 남긴다).
                IBindlessIndexValidator* const pValidator = pRHI->findBindlessIndexValidator();
                if ( pValidator != nullptr && pValidator->isEnabled() )
                    pValidator->recordAbsent( hashed_string( _desc._name.c_str() ), hashed_string( prop._name.c_str() ), 0 ); // 수준은 검사가 정하고 자리마다 한 번만 남긴다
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
            // 실패하면 마젠타 체커로 다시 묶는다(R-6) — 그 번호를 한 번 받아 쥐면 된다(밉 올리기 · 핫 리로드도 같은 번호). 언리얼 · 유니티도 스트리밍이 끝날 때까지
            // 기본 텍스처를 그린다(초기화하는 스레드가 디스크를 기다리지 않는다).
            TextureHandle      load = textures.request( prop._assetPath, ExecutionPlacement::Worker, TextureStreamingGroup::Streamable );
            string             borrowedPath;
            RHITextureSRVIndex srv = load.isValid() ? load.getOperation()->getStableSRV() : kInvalidDescriptorIndex;
            if ( srv == kInvalidDescriptorIndex )
            {
                // 시작 전에 실패했거나(경로 · 디바이스 없음) 번호를 예약하지 못했다 — 마젠타 체커를 빌린다. 흰색이면 화면에서 빠진 것을 알 수 없다(Shipping 도 같다).
                SW_LOG_ERROR_ID( "Material.MaterialTextureCouldNot", "Material '%#': texture '%#' for '%#' has no bindless index (%#) — sampling the missing-texture checker.", _desc._name.c_str(),
                                 prop._assetPath.c_str(), prop._name.c_str(), load.hasFailed() ? load.getError().c_str() : "no index was reserved" );
                borrowedPath              = engine::getSubsystem<EngineDefaultAssets>()._missingTexture.get();
                const Texture2D* pStandIn = textures.acquire( borrowedPath );
                if ( pStandIn == nullptr )
                {
                    // 체커는 엔진 필수 데이터다. 그것마저 없으면 흰색으로 그리지 않고 머티리얼 초기화가 실패한다.
                    SW_LOG_ERROR_ID( "Material.MaterialTextureNotReady", "Material '%#': texture '%#' for '%#' has no bindless index and the stand-in texture '%#' could not be loaded either",
                                     _desc._name.c_str(), prop._assetPath.c_str(), prop._name.c_str(), borrowedPath.c_str() );
                    return false;
                }
                srv = pStandIn->getSRV();
            }

            // 표시 신호 렌더 타깃(월드 UI)이면 셰이더가 sRGB 를 풀도록 번호에 표지가 붙는다. 색 공간 알림이 아직이면 알림이 온 뒤 다시 담는다(`syncTextureDisplaySignals`).
            const Texture2D* const pLoadedTexture = load.isValid() && borrowedPath.empty() ? load.getOperation()->getTexture() : nullptr;
            if ( Texture2D::isAwaitingColorSpace( prop._assetPath, pLoadedTexture ) )
                _bAwaitingColorSpace = SW_TRUE;
            _listAcquiredTexturePath.push_back( prop._assetPath );
            _listTextureLoad.push_back( std::move( load ) );
            _listBorrowedTexturePath.push_back( std::move( borrowedPath ) );
            _listTextureLoadOrdinal.push_back( ordinal );
            recordSlot( ordinal, prop._name, srv );
            setTextureParameter( hashed_string( prop._name.c_str() ), Texture2D::getMaterialTextureIndex( *pRHI, srv, ordinal, pLoadedTexture ) );
        }
        MaterialCache* const pCache = MaterialCache::findBound();
        if ( _bAwaitingColorSpace != SW_FALSE && pCache != nullptr )
        {
            pCache->getCompletionWatch().watch( this, []( void* pOwner )
            { return static_cast<const Material*>( pOwner )->hasTextureAwaitingColorSpace() ? MaterialCompletionWatch::PollResult::Pending : MaterialCompletionWatch::PollResult::Complete; } );
        }
        return true;
    }

    bool Material::hasTextureAwaitingColorSpace() const
    {
        for ( size_t index = 0; index < _listTextureLoad.size(); ++index )
        {
            const TextureHandle& load        = _listTextureLoad[index];
            const bool           bOwnTexture = load.isValid() && _listBorrowedTexturePath[index].empty();
            if ( bOwnTexture && Texture2D::isAwaitingColorSpace( _listAcquiredTexturePath[index], load.getOperation()->getTexture() ) )
                return true;
        }
        return false;
    }

    void Material::syncTextureDisplaySignals()
    {
        if ( _bAwaitingColorSpace == SW_FALSE || _pRHIDevice == nullptr )
            return;
        _bAwaitingColorSpace = hasTextureAwaitingColorSpace() ? SW_TRUE : SW_FALSE;
        for ( size_t index = 0; index < _listTextureLoad.size(); ++index )
        {
            const TextureHandle& load = _listTextureLoad[index];
            if ( load.isValid() == false || _listBorrowedTexturePath[index].empty() == false )
                continue;
            const uint32            ordinal     = _listTextureLoadOrdinal[index];
            const uint32            shaderIndex = Texture2D::getMaterialTextureIndex( *_pRHIDevice, _listMaterialTextureSRV[ordinal], ordinal, load.getOperation()->getTexture() );
            const MaterialProperty* pProp       = findProperty( _listMaterialTextureName[ordinal] );
            if ( pProp != nullptr && pProp->_textureIndex != shaderIndex )
                (void)setTextureParameter( _listMaterialTextureName[ordinal], shaderIndex ); // 세대가 올라 인스턴스 사본도 다시 짓는다
        }
    }

    uint32 Material::getTextureSlotCount() const
    {
        return MaterialInternal::countTextureSlots( _data._listProperty );
    }

    optional<uint32> Material::findTextureSlot( hashed_string name ) const
    {
        return VectorUtil::findIndex<uint32>( _listMaterialTextureName, name );
    }

    void Material::collectTexturePaths( vector<string>& outListPath ) const
    {
        for ( const MaterialProperty& prop : _data._listProperty )
        {
            if ( MaterialPacking::isTextureType( prop._type ) && prop._assetPath.empty() == false )
                outListPath.push_back( prop._assetPath );
        }
    }

    void Material::releaseTextureAssets()
    {
        if ( _listAcquiredTexturePath.empty() )
            return;
        if ( engine::isEveryEngineSubsystemBound() )
        {
            TextureCache& textures = engine::getSubsystem<AssetManager>().getAssetCache<TextureCache>();
            for ( const string& path : _listBorrowedTexturePath )
            {
                if ( path.empty() == false )
                    textures.release( path );
            }
        }
        _listAcquiredTexturePath.clear();
        _listTextureLoad.clear(); // 진짜 텍스처의 참조는 핸들이 쥐었다 — 놓으면 캐시에 돌려준다
        _listBorrowedTexturePath.clear();
        _listTextureLoadOrdinal.clear();
        _bAwaitingColorSpace = SW_FALSE; // 지켜보기는 남아도 기다릴 텍스처가 없어 다음 물음에서 끝난다
        _listMaterialTextureSRV.clear();
        _listMaterialTextureName.clear();
        _bufferGeneration.bump( this ); // 슬롯 목록이 비었다 — 놓은 텍스처의 SRV 를 렌더 사본에 남기지 않는다
        for ( MaterialProperty& prop : _data._listProperty )
        {
            if ( MaterialPacking::isTextureType( prop._type ) == false || prop._assetPath.empty() )
                continue;
            // _value 도 비운다. setTextureParameter 가 인덱스를 문자열로도 남기므로, 그대로 두면
            // 다음 패킹이 이미 해제된 인덱스를 숫자 오버라이드로 복원한다.
            prop._textureIndex = kInvalidDescriptorIndex;
            prop._value.clear();
        }
    }

    bool Material::initRHI( IRHIDevice* pDevice )
    {
        // 통보 순서는 정해져 있지 않다. 이미 초기화되어 있으면 그대로 둔다.
        if ( getInitState() == AsyncLoadState::Ready )
            return true;
        // 한 번도 initialize 되지 않은 머티리얼이다. 복원할 내용 자체가 없다.
        if ( pDevice == nullptr || _assetPath.empty() )
            return true;
        return initialize( pDevice, AssetID{ _assetPath } );
    }

    void Material::clearRHI( IRHIDevice* pDevice )
    {
        if ( _pRHIDevice != pDevice )
            return;

        // 빌린 텍스처도 여기서 놓는다. 널 디바이스로 부르면 `TextureCache` 는 참조 수만 줄이고
        // GPU 호출은 하지 않는다(디바이스가 이미 없으므로 그것이 맞다).
        //
        // 주의: `releaseRHI` 와 이 함수는 같은 상태를 남겨야 한다. 목록이 남은 채 `initRHI` 가 오면 `resolveTextureAssets` 가
        // 목록에 덧붙여 `ordinal` 이 0 이 아닌 값에서 시작하고, 네이티브 bindless 가 없는 백엔드(DX11 · GL)는 그 서수를
        // t16..t31 고정 슬롯 번호로 쓰므로 엉뚱한 텍스처를 읽거나, 한도를 넘어 흰색으로 남는다.
        releaseTextureAssets();
        // 상수 버퍼는 프록시의 것이다 — 프록시가 같은 통보를 받는다.
        _pRHIDevice = nullptr;
        setInitState( AsyncLoadState::Idle );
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

    void Material::rebuildCollectionBindings()
    {
        _listCollectionBinding.clear();
        for ( const MaterialProperty& prop : _data._listProperty )
        {
            if ( prop._collectionPath.empty() )
                continue;
            CollectionBinding& binding = _listCollectionBinding.emplace_back();
            binding._property          = hashed_string( string_view( prop._name ) );
            binding._parameter         = hashed_string( string_view( prop._collectionParameter ) );
            binding._path              = prop._collectionPath;
        }
    }

    void Material::syncParameterCollections()
    {
        for ( CollectionBinding& binding : _listCollectionBinding )
        {
            if ( binding._bFailed )
                continue;
            if ( binding._collection == nullptr )
                binding._collection = MaterialParameterCollection::acquire( AssetID{ binding._path } );
            binding._bFailed = binding._collection == nullptr ? SW_TRUE : SW_FALSE; // 이유는 읽기가 남겼다 — 프로퍼티는 파일의 값으로 그린다
            // 레이아웃 오류로 바이트를 비웠으면 쓰지 않는다 — 틀린 바이트가 GPU 에 올라가지 않게 한 상태를 되살리지 않는다.
            if ( binding._bFailed || _data._bytes.empty() )
                continue;
            const uint32 collectionGeneration = binding._collection->getGeneration();
            if ( binding._appliedGeneration == collectionGeneration && binding._handle._layoutGeneration == _layoutGeneration )
                continue; // 값도 배치도 그대로다
            const float4*           pValue = binding._collection->findValue( binding._parameter );
            const MaterialProperty* pProp  = resolveProperty( binding._property, binding._handle );
            uint32                  count{ 0 };
            if ( pProp != nullptr )
            {
                const bool bScalar = pProp->_type == MaterialPropertyKind::Float || pProp->_type == MaterialPropertyKind::Range;
                const bool bVector = pProp->_type == MaterialPropertyKind::Float4 || pProp->_type == MaterialPropertyKind::Color;
                count              = bScalar ? 1u : pProp->_type == MaterialPropertyKind::Float2 ? 2u
                                              : pProp->_type == MaterialPropertyKind::Float3     ? 3u
                                              : bVector                                          ? 4u
                                                                                                 : 0u;
            }
            const bool bNoFloatValue = pValue == nullptr || count == 0;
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

    MaterialRenderBinding Material::getRenderBinding( const MaterialRenderInputs& inputs )
    {
        syncRenderState( inputs );
        if ( _renderData == nullptr || _renderDataGeneration != _bufferGeneration.get() )
        {
            shared_ptr<MaterialRenderSnapshot> data = sw::make_shared<MaterialRenderSnapshot>();
            data->_bytes                            = _data._bytes;
            data->_elementStride                    = _elementStride;
            const size_t slotCount                  = MathUtil::min( _listMaterialTextureSRV.size(), static_cast<size_t>( shaderslot::kMaterialTextureCount ) );
            for ( size_t slot = 0; slot < slotCount; ++slot )
            {
                data->_arrTextureSRV[slot] = _listMaterialTextureSRV[slot];
            }
            _renderData           = std::move( data );
            _renderDataGeneration = _bufferGeneration.get();
        }
        return MaterialRenderBinding{ _renderProxy, _renderData };
    }

    bool Material::ensureShaderLayout( RHIBackend backend, const MaterialRenderInputs& inputs )
    {
        // 머티리얼 바이트의 기준은 .material 의 프로퍼티 순서가 아니라 셰이더의 MaterialData 원소 레이아웃이다(언리얼도
        // 머티리얼 파라미터 레이아웃을 셰이더에서 가져온다). 로드 경로에서도 맞춰야 한다 — XML 순서로 패킹하면 stride 가 0 이고,
        // 그러면 GPUScene 이 CB 크기(256)를 stride 로 써서 원소 1 부터 어긋난다.
        //
        // "맞췄다" 표시는 다시 로드(XML 순서로 다시 쌓는다)가 풀고(applyProperties), 리플렉션 캐시를 비우면 낡는다.
        // 표시가 남으면 XML 순서 바이트와 옛 stride 가 함께 올라간다.
        if ( _desc._shaderPath.empty() )
            return false;
        if ( isShaderLayoutSynced( backend, inputs ) )
            return _elementStride != 0;
        _bShaderLayoutSynced         = SW_TRUE;
        _shaderLayoutBackend         = backend;
        _shaderLayoutCacheGeneration = inputs._shaderReflectionGeneration;

        ShaderReflectionData reflection{};
        if ( reflectMaterialSchema( _desc._shaderPath, backend, reflection ) == false )
        {
            SW_LOG_ERROR_ID( "Material.ShaderReflectionMaterialNot", "Shader reflection for material '%#' not found ('%#') - clearing the bytes and not uploading.", _desc._name.c_str(), _desc._shaderPath.c_str() );
            discardBytesAfterLayoutError();
            return false;
        }
        const bool bAllPacked = syncPropertiesFromReflection( reflection );
        return bAllPacked && _elementStride != 0;
    }

    bool Material::reflectMaterialSchema( const string& shaderPath, RHIBackend targetFormat, ShaderReflectionData& outReflection )
    {
        ShaderCompileDesc desc{};
        desc._source                      = ShaderSourceID{ shaderPath };
        desc._entryPoint                  = ShaderStageInfo::find( ShaderStage::Pixel )._pEntryPoint;
        desc._stage                       = ShaderStage::Pixel;
        desc._targetFormat                = targetFormat;
        ShaderCacheSubsystem& shaderCache = engine::getSubsystem<ShaderCacheSubsystem>();
        if ( shaderCache.getReflection( desc, outReflection ) == false )
            return false;
        // 머티리얼을 정점 셰이더만 읽는 셰이더(바람에 흔드는 식생 · 파도를 옮기는 물)는 픽셀 스테이지에 스키마가 없다 — 정점 스테이지에서 찾는다.
        // 두 스테이지가 함께 읽는 셰이더는 GL(ARB_gl_spirv)이 링크를 거절하므로 스키마는 한 스테이지에만 있다.
        if ( hasMaterialSchema( outReflection ) == false )
        {
            ShaderCompileDesc    vertexDesc = desc;
            ShaderReflectionData vertexReflection{};
            vertexDesc._entryPoint = ShaderStageInfo::find( ShaderStage::Vertex )._pEntryPoint;
            vertexDesc._stage      = ShaderStage::Vertex;
            if ( shaderCache.getReflection( vertexDesc, vertexReflection ) && hasMaterialSchema( vertexReflection ) )
                outReflection = std::move( vertexReflection );
        }
        return true;
    }

    bool Material::isShaderLayoutSynced( RHIBackend backend, const MaterialRenderInputs& inputs ) const
    {
        return _bShaderLayoutSynced != SW_FALSE && _shaderLayoutBackend == backend && _shaderLayoutCacheGeneration == inputs._shaderReflectionGeneration;
    }

    bool Material::hasMaterialSchema( const ShaderReflectionData& reflectionData )
    {
        for ( const ShaderBufferInfo& element : reflectionData._listStructuredElement )
        {
            if ( element._name == shaderslot::kEngineStructuredBufferNames[EngineStructuredBuffer::Materials] && element._listVariable.empty() == false )
                return true;
        }
        for ( const ShaderBufferInfo& cb : reflectionData._listConstantBuffer )
        {
            if ( cb._name == shaderslot::cbname::kMaterial && cb._listVariable.empty() == false )
                return true;
        }
        return false;
    }

    bool Material::syncPropertiesFromReflection( const ShaderReflectionData& reflectionData )
    {
        if ( reflectionData._listConstantBuffer.empty() && reflectionData._listStructuredElement.empty() )
            return true;

        // 스키마 우선순위: GPUScene 머티리얼 데이터(g_SwMaterials 구조버퍼 원소) → MaterialCB. 둘 다 없으면 아래에서 경고하고 끝낸다.
        const ShaderBufferInfo* pSchemaCb = nullptr;
        for ( const ShaderBufferInfo& element : reflectionData._listStructuredElement )
        {
            if ( element._name == shaderslot::kEngineStructuredBufferNames[EngineStructuredBuffer::Materials] && element._listVariable.empty() == false )
            {
                pSchemaCb      = &element;
                _elementStride = element._totalSize;
                break;
            }
        }
        if ( pSchemaCb == nullptr )
        {
            _elementStride = 0;
            for ( const ShaderBufferInfo& cb : reflectionData._listConstantBuffer )
            {
                if ( cb._name == shaderslot::cbname::kMaterial && cb._listVariable.empty() == false )
                {
                    pSchemaCb = &cb;
                    break;
                }
            }
        }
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

        if ( _data._listProperty.empty() )
        {
            fillPropertiesFromSchema( *pSchemaCb );
            _bufferGeneration.bump( this ); // 위에서 stride 가 바뀌었다 — 사본이 stride 를 싣는다(예전에는 다음 값 변경까지 옛 stride 사본이 남을 수 있었다)
            return true;
        }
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

    void Material::fillPropertiesFromSchema( const ShaderBufferInfo& schema )
    {
        for ( const ShaderVariableInfo& var : schema._listVariable )
        {
            if ( shaderslot::isMaterialPaddingField( var._name ) )
                continue; // 채움 칸(SW_MATERIAL_PADDING)은 머티리얼 속성이 아니다
            MaterialProperty prop{};
            prop._name       = var._name;
            prop._offset     = var._offset;
            prop._size       = var._size;
            prop._shaderType = MaterialPacking::shaderTypeFromReflection( var );
            prop._type       = prop._shaderType;
            // 텍스처 인덱스 필드(이름 규칙 — MaterialPacking::isTextureIndexMember)는 텍스처 속성으로 둔다. uint 로 두면 0 이 들어가는데,
            // 0 은 Vulkan 의 첫 실제 텍스처 · DX11 · GL 의 서수 0 이다. 텍스처 속성은 붙은 것이 없으면 kInvalidDescriptorIndex 를 넣는다.
            if ( MaterialPacking::isTextureIndexMember( var ) )
                prop._type = MaterialPropertyKind::Texture2D;
            _data._listProperty.push_back( prop );
        }
        rebuildPropertyNames();
        rebuildPackedBuffer();
        // 순서대로 다시 쌓은 뒤 리플렉션 오프셋을 되돌린다
        for ( MaterialProperty& prop : _data._listProperty )
        {
            for ( const ShaderVariableInfo& var : schema._listVariable )
            {
                if ( var._name == prop._name )
                {
                    prop._offset = var._offset;
                    prop._size   = var._size;
                    break;
                }
            }
        }
        packPropertiesIntoBytes( schema._totalSize );
        SW_LOG_TRACE_ID( "Material.FilledPropertiesShaderReflection", "Filled %# properties from shader reflection.", _data._listProperty.size() );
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

            const ShaderVariableInfo* pVar = nullptr;
            for ( const ShaderVariableInfo& candidate : schema._listVariable )
            {
                if ( candidate._name == prop._name )
                {
                    pVar = &candidate;
                    break;
                }
            }
            if ( pVar == nullptr )
            {
                SW_LOG_ERROR_ID( "Material.PropertyNotInShader", "Material '%#' lists property '%#' that the shader struct does not have - remove it from the .material file (%#)",
                                 _desc._name.c_str(), prop._name.c_str(), _desc._shaderPath.c_str() );
                bAllPacked = false;
                continue;
            }
            const ShaderVariableInfo& var = *pVar;
            // 칸 형식은 셰이더가 정한다 — `.material` 에는 적지 않는다(언리얼 머티리얼 파라미터 · 유니티 ShaderLab Properties 도 칸 형식을 셰이더에서 얻는다). 리플렉션 전의 기본 형식(`getDefaultShaderTypeFor`)은 여기서 바뀐다.
            const MaterialPropertyKind reflected = MaterialPacking::shaderTypeFromReflection( var );
            if ( reflected != MaterialPropertyKind::Unknown )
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
            bool bListed = shaderslot::isMaterialPaddingField( var._name ); // 채움 칸(SW_MATERIAL_PADDING)은 적지 않는다
            for ( const MaterialProperty& prop : _data._listProperty )
            {
                if ( prop._name == var._name )
                {
                    bListed = true;
                    break;
                }
            }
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

        const uint32 alignedTotal = MathUtil::align( static_cast<uint32>( _data._bytes.size() ), 256u );
        _data._bytes.resize( alignedTotal, 0 );
        ++_layoutGeneration;
        _bufferGeneration.bump( this );
    }

    bool Material::rebuildPackedBuffer()
    {
        _data._bytes.clear();

        for ( MaterialProperty& prop : _data._listProperty )
        {
            if ( MaterialPacking::isNonBufferType( prop._type ) )
            {
                prop._offset = 0;
                prop._size   = 0;
                continue;
            }

            if ( prop._shaderType == MaterialPropertyKind::Unknown )
                prop._shaderType = MaterialPacking::getDefaultShaderTypeFor( prop._type );

            // 이 순회는 비버퍼 타입을 0 으로 되돌리고 셰이더 타입을 채우는 것까지다. 오프셋 패킹은 아래 두 번째 순회가 한다.
        }

        bool anyExplicitOffset{ false };
        for ( const MaterialProperty& prop : _data._listProperty )
        {
            if ( MaterialPacking::isNonBufferType( prop._type ) == false && prop._offset != 0 )
            {
                anyExplicitOffset = true;
                break;
            }
        }
        // 리플렉션이 오프셋을 준 재질은 그 값을 그대로 쓰고, 하나도 없을 때만 HLSL 규칙으로
        // 순서대로 쌓는다.
        const bool useSequential = ( anyExplicitOffset == false );

        uint32 currentOffset{ 0 };
        uint32 maxEnd{ 0 };
        for ( MaterialProperty& prop : _data._listProperty )
        {
            if ( MaterialPacking::isNonBufferType( prop._type ) )
                continue;

            if ( prop._shaderType == MaterialPropertyKind::Unknown )
                prop._shaderType = MaterialPacking::getDefaultShaderTypeFor( prop._type );

            uint32 packSize = MaterialPacking::computePackedSizeOf( prop._shaderType );
            if ( prop._size != 0 )
                packSize = prop._size;
            if ( packSize == 0 )
                packSize = 4;
            prop._size = packSize;

            if ( useSequential )
            {
                currentOffset = MaterialPacking::alignOffset( currentOffset, packSize );
                prop._offset  = currentOffset;
                currentOffset += packSize;
            }

            maxEnd = MathUtil::max( maxEnd, prop._offset + prop._size );
        }

        _data._bytes.assign( maxEnd, 0 );
        bool bAllPacked{ true };
        for ( MaterialProperty& prop : _data._listProperty )
        {
            if ( MaterialPacking::packPropertyIntoBuffer( prop, _data._bytes ) == false )
                bAllPacked = false;
        }

        const uint32 alignedTotal = MathUtil::align( static_cast<uint32>( _data._bytes.size() ), 256u );
        if ( alignedTotal > _data._bytes.size() )
            _data._bytes.resize( alignedTotal, 0 );
        ++_layoutGeneration;
        _bufferGeneration.bump( this );
        return bAllPacked;
    }

    bool Material::resetParameterToDefault( hashed_string name )
    {
        MaterialProperty* prop = findProperty( name );
        if ( prop == nullptr )
            return false;
        return setParameter( name, prop->_defaultValue );
    }

    bool Material::packTextureIntoBuffer( const MaterialParameterHandle& handle, uint32 shaderTextureIndex, vector<uint8>& inoutBuffer ) const
    {
        const MaterialProperty* pProp = findProperty( handle );
        if ( pProp == nullptr || MaterialPacking::isNonBufferType( pProp->_type ) )
            return false;

        const uint32 packSize = pProp->_size != 0 ? pProp->_size : 4u;
        if ( inoutBuffer.size() < pProp->_offset + packSize )
            inoutBuffer.resize( pProp->_offset + packSize, 0 );

        Memory::copy( inoutBuffer.data() + pProp->_offset, &shaderTextureIndex, sizeof( shaderTextureIndex ) );
        return true;
    }

    bool Material::packRawDataIntoBuffer( hashed_string name, const void* pData, uint32 byteSize, vector<uint8>& inoutBuffer ) const
    {
        if ( pData == nullptr || byteSize == 0 )
            return false;

        const MaterialProperty* pProp = findProperty( name );
        if ( pProp == nullptr || MaterialPacking::isNonBufferType( pProp->_type ) )
            return false;

        const uint32 copySize = MathUtil::min( pProp->_size != 0 ? pProp->_size : byteSize, byteSize );
        if ( inoutBuffer.size() < pProp->_offset + copySize )
            inoutBuffer.resize( pProp->_offset + copySize, 0 );

        Memory::copy( inoutBuffer.data() + pProp->_offset, pData, copySize );
        return true;
    }

    bool Material::setParameter( hashed_string name, string_view value )
    {
        MaterialProperty* prop = findProperty( name );
        if ( prop == nullptr )
            return false;
        // 쓰지 못한 글(모르는 enum 이름 등)은 프로퍼티 값으로도 남기지 않는다 — 버퍼와 저장되는 값이 어긋나지 않게.
        string previousValue = std::move( prop->_value );
        prop->_value         = value;
        if ( MaterialPacking::packPropertyIntoBuffer( *prop, _data._bytes ) == false )
        {
            prop->_value = std::move( previousValue );
            return false;
        }
        _bufferGeneration.bump( this );

        if ( prop->_type == MaterialPropertyKind::Keyword || prop->_type == MaterialPropertyKind::Bool )
        {
            _bDefinesDirty = SW_TRUE;
            MaterialPermutation::recordPermutationChange( this ); // 키워드 · 불 프로퍼티는 define 이다 — 이 머티리얼을 쓰는 칸이 해시를 다시 구한다
        }

        return true;
    }

    bool Material::setTextureParameter( hashed_string name, uint32 shaderTextureIndex )
    {
        MaterialProperty* pProp = findProperty( name );
        if ( pProp == nullptr )
            return false;
        if ( MaterialPacking::isTextureType( pProp->_type ) == false && pProp->_shaderType != MaterialPropertyKind::Uint )
            return false;
        pProp->_textureIndex = shaderTextureIndex;
        pProp->_value        = to_string( shaderTextureIndex );
        if ( MaterialPacking::packPropertyIntoBuffer( *pProp, _data._bytes ) == false )
            return false;
        _bufferGeneration.bump( this );
        return true;
    }

    bool Material::setStaticSwitch( hashed_string name, bool bEnabled )
    {
        for ( MaterialStaticSwitch& ss : _desc._permutations._listStaticSwitch )
        {
            if ( hashed_string( ss._name.c_str() ) != name && hashed_string( ss._keyword.c_str() ) != name )
                continue;
            if ( ss._bShaderFeature != SW_FALSE )
            {
                SW_LOG_ERROR_ID( "Material.StaticSwitchNotRuntime", "Material '%#': static switch '%#' is a shader feature (bShaderFeature=\"1\") - only its asset state is cooked, so it cannot change at runtime (declare it bShaderFeature=\"0\")",
                                 _desc._name.c_str(), name.c_str() );
                return false;
            }
            if ( ss._bEnabled != ( bEnabled ? 1 : 0 ) )
            {
                ss._bEnabled   = bEnabled ? 1 : 0;
                _bDefinesDirty = SW_TRUE;
                MaterialPermutation::recordPermutationChange( this );
            }
            return true;
        }
        SW_LOG_ERROR_ID( "Material.StaticSwitchUnknown", "Material '%#' has no static switch '%#' - only declared runtime switches (bShaderFeature=\"0\") can change", _desc._name.c_str(),
                         name.c_str() );
        return false;
    }

    bool Material::setScalarParameter( hashed_string name, float32 value )
    {
        MaterialProperty* pProp = findProperty( name );
        if ( pProp == nullptr )
            return false;
        pProp->_value = to_string( value );
        if ( MaterialPacking::packPropertyIntoBuffer( *pProp, _data._bytes ) == false )
            return false;
        _bufferGeneration.bump( this );
        return true;
    }

    MaterialParameterHandle Material::findParameter( hashed_string name ) const
    {
        MaterialParameterHandle handle;
        handle._index            = VectorUtil::findIndex<uint32>( _listPropertyName, name ).value_or( constant::invalid_index::kUint32 );
        handle._layoutGeneration = _layoutGeneration;
        return handle;
    }

    const MaterialProperty* Material::resolveProperty( hashed_string name, MaterialParameterHandle& inoutHandle ) const
    {
        if ( inoutHandle._layoutGeneration != _layoutGeneration )
            inoutHandle = findParameter( name );
        return findProperty( inoutHandle );
    }

    const MaterialProperty* Material::findProperty( const MaterialParameterHandle& handle ) const
    {
        const bool bCurrent = handle._layoutGeneration == _layoutGeneration && handle._index < _data._listProperty.size();
        return bCurrent ? &_data._listProperty[handle._index] : nullptr;
    }

    const MaterialProperty* Material::findProperty( hashed_string name ) const
    {
        for ( size_t index = 0; index < _listPropertyName.size(); ++index )
        {
            if ( _listPropertyName[index] == name )
                return &_data._listProperty[index];
        }
        return nullptr;
    }

    MaterialProperty* Material::findProperty( hashed_string name )
    {
        for ( size_t index = 0; index < _listPropertyName.size(); ++index )
        {
            if ( _listPropertyName[index] == name )
                return &_data._listProperty[index];
        }
        return nullptr;
    }

    const void* Material::getParameterData( string_view name ) const
    {
        for ( const MaterialProperty& prop : _data._listProperty )
        {
            if ( prop._name == name && MaterialPacking::isNonBufferType( prop._type ) == false )
                return _data._bytes.data() + prop._offset;
        }
        return nullptr;
    }

    bool Material::isKeywordEnabled( string_view keyword ) const
    {
        return MaterialPermutation::hasDefineName( getCachedShaderDefines(), keyword );
    }

    bool Material::isDrawnByPass( const MaterialPassFilter& filter ) const
    {
        return filter.shouldDraw( &getCachedShaderDefines() );
    }

    const vector<string>& Material::getCachedShaderDefines() const
    {
        if ( _bDefinesDirty != SW_FALSE )
        {
            computeShaderDefines( _desc, _data._listProperty, _desc._permutations, _qualityLevel, _maxShaderLOD, _listCachedDefine );
            _previousPermutationHash = _cachedPermutationHash; // 처음 만들 때는 0 이다(직전 변형이 없다)
            _cachedPermutationHash   = computePermutationHash( _listCachedDefine );
            _bDefinesDirty           = SW_FALSE;
        }
        return _listCachedDefine;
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

        for ( const MaterialStaticSwitch& entry : permutationDesc._listStaticSwitch )
        {
            if ( entry._bEnabled != 0 )
            {
                if ( entry._keyword.empty() == false )
                    MaterialPermutation::appendUniqueDefine( outListDefine, entry._keyword );
            }
            else if ( entry._keywordOff.empty() == false )
            {
                MaterialPermutation::appendUniqueDefine( outListDefine, entry._keywordOff );
            }
        }

        for ( const MaterialMultiCompile& mc : permutationDesc._listMultiCompile )
        {
            if ( mc._selected.empty() == false )
                MaterialPermutation::appendUniqueDefine( outListDefine, mc._selected );
        }

        for ( const MaterialProperty& prop : listProperty )
        {
            if ( prop._type != MaterialPropertyKind::Keyword && prop._type != MaterialPropertyKind::Bool )
                continue;
            if ( prop._shaderKeyword.empty() )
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
        _qualityLevel  = level;
        _maxShaderLOD  = maxShaderLOD;
        _bDefinesDirty = SW_TRUE;
        MaterialPermutation::recordPermutationChange( this );
    }

    void Material::computeBaseShaderDefines( vector<string>& outListDefine ) const
    {
        MaterialPermutationDef baseDesc     = _desc._permutations;
        uint32                 runtimeCount = 0;
        for ( const MaterialStaticSwitch& entry : baseDesc._listStaticSwitch )
        {
            runtimeCount += entry._bShaderFeature == SW_FALSE ? 1u : 0u;
        }
        // 상한을 넘은 머티리얼은 끈 조합이 쿠킹되지 않는다(`collectRuntimeSwitchVariants`) — 에셋 상태를 기본으로 둔다.
        if ( runtimeCount <= kMaxRuntimeStaticSwitchCount )
        {
            for ( MaterialStaticSwitch& entry : baseDesc._listStaticSwitch )
            {
                if ( entry._bShaderFeature == SW_FALSE )
                    entry._bEnabled = 0;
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
        _desc._shaderPath     = shaderPath;
        _bShaderPathHashDirty = SW_TRUE;
    }

    uint64 Material::getPreviousPermutationHash() const
    {
        if ( _bDefinesDirty != SW_FALSE )
            getCachedShaderDefines();
        return _previousPermutationHash;
    }

    uint64 Material::getShaderPathHash() const
    {
        if ( _bShaderPathHashDirty != SW_FALSE )
        {
            _cachedShaderPathHash = Hash::compute( _desc._shaderPath, TextCase::Exact );
            _bShaderPathHashDirty = SW_FALSE;
        }
        return _cachedShaderPathHash;
    }

    uint64 Material::getPermutationHash() const
    {
        if ( _bDefinesDirty != SW_FALSE )
            getCachedShaderDefines();
        return _cachedPermutationHash;
    }

    bool Material::getScalarParameter( hashed_string name, float32& outValue ) const
    {
        for ( const MaterialProperty& prop : _data._listProperty )
        {
            if ( hashed_string( prop._name.c_str() ) != name )
                continue;
            if ( prop._offset + 4 > _data._bytes.size() )
                return false;
            Memory::copy( &outValue, _data._bytes.data() + prop._offset, 4 );
            return true;
        }
        return false;
    }

    bool Material::loadFromAsset( const AssetID& assetID )
    {
        string text;
        if ( AssetIO::readTextAsset( assetID, text ) == false )
            return false;
        return loadComposed( text, assetID.view(), AssetComposeContext::forSchema( &MaterialXML::makeInheritanceSchema ).withAsset( assetID ) );
    }

    bool Material::loadFromDiskFile( const AbsolutePath& diskPath )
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
        return AssetComposer::saveText( absPath, AssetSaveText::makeWithComplete( doc.saveToString(), fullDoc.saveToString() ) );
    }

    string Material::saveToString() const
    {
        const string fullText = saveFullToString();
        if ( _desc._parentPath.empty() )
            return fullText;
        // 부모를 가리키는 머티리얼은 부모와 다른 칸만 적는다 — 에디터 저장이 부모 구조를 펼쳐 견본 칸을 다시 베끼지 않게.
        // 부모도 같은 직렬화로 펼친 글과 맞댄다 — 손으로 쓴 원문(`0.0` · 빠진 기본 속성)과 비교하면 같은 값도 다르게 보인다.
        const shared_ptr<Material> parent = Material::create();
        string                     deltaText;
        if ( parent->loadFromAsset( AssetID{ _desc._parentPath } ) &&
             DataInheritance::makeDelta( fullText, parent->saveFullToString(), MaterialXML::makeInheritanceSchema(), _desc._parentPath, deltaText ) )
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
        // 루트 칸은 기본값도 모두 쓴다 — 부모와 다른 칸만 남기는 차이(`DataInheritance::makeDelta`)가 적지 않은 칸을 부모 값으로 읽는다.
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
            if ( getScalarParameter( hashed_string( kAlphaCutoffProperty ), cutoff ) == false )
                cutoff = _desc._alphaCutoff;
            rootParams._alphaCutoff = cutoff;
        }
        XMLFields::writeEveryField( root, rootParams );
        MaterialXML::appendRenderProperties( root, _desc );

        XMLNode props = root.appendChild( "_properties" );

        for ( const MaterialProperty& prop : _data._listProperty )
        {
            XMLNode item = props.appendChild( "item" );

            MaterialXML::appendAttribute( item, "name", prop._name );
            MaterialXML::appendAttribute( item, "type", MaterialPacking::typeToString( prop._type ) );
            if ( prop._defaultValue.empty() == false )
                MaterialXML::appendAttribute( item, "defaultValue", prop._defaultValue );
            if ( prop._value.empty() == false && prop._value != prop._defaultValue )
                MaterialXML::appendAttribute( item, "value", prop._value );
            if ( prop._assetPath.empty() == false )
                MaterialXML::appendReference( item, "assetPath", prop._assetPath );
            if ( prop._enumType.empty() == false )
                MaterialXML::appendAttribute( item, "enumType", prop._enumType );
            if ( prop._displayName.empty() == false )
                MaterialXML::appendAttribute( item, "displayName", prop._displayName );
            if ( prop._group.empty() == false )
                MaterialXML::appendAttribute( item, "group", prop._group );
            if ( prop._tooltip.empty() == false )
                MaterialXML::appendAttribute( item, "tooltip", prop._tooltip );
            if ( prop._shaderKeyword.empty() == false )
                MaterialXML::appendAttribute( item, "shaderKeyword", prop._shaderKeyword );
            if ( prop._collectionPath.empty() == false )
            {
                MaterialXML::appendReference( item, "collection", prop._collectionPath );
                MaterialXML::appendAttribute( item, "collectionParameter", prop._collectionParameter );
            }
            if ( prop._type == MaterialPropertyKind::Range )
            {
                item.appendAttribute( "min", prop._min );
                item.appendAttribute( "max", prop._max );
            }
            if ( prop._type == MaterialPropertyKind::Color )
            {
                MaterialXML::appendBoolAttribute( item, "bHdr", prop._bHDR );
                MaterialXML::appendBoolAttribute( item, "bSrgb", prop._bSRGB );
            }
            if ( MaterialPacking::isTextureType( prop._type ) )
                MaterialXML::appendBoolAttribute( item, "bSrgb", prop._bSRGB );
            if ( prop._bHidden )
                MaterialXML::appendBoolAttribute( item, "bHidden", true );
            if ( prop._bAdvanced )
                MaterialXML::appendBoolAttribute( item, "bAdvanced", true );

            if ( prop._listEnumEntry.empty() == false )
            {
                XMLNode list = item.appendChild( "_enumEntries" );
                for ( const MaterialEnumEntry& enumEntry : prop._listEnumEntry )
                {
                    XMLNode eItem = list.appendChild( "item" );
                    MaterialXML::appendAttribute( eItem, "name", enumEntry._name );
                    eItem.appendAttribute( "value", enumEntry._value );
                }
            }
        }

        MaterialXML::appendPermutationNode( root, _desc._permutations );
        return doc.saveToString();
    }

    bool Material::loadFromDetachedText( string_view xmlText )
    {
        return loadComposed( xmlText, "<material>", AssetComposeContext::forSchema( &MaterialXML::makeInheritanceSchema ) );
    }

    bool Material::loadComposed( string_view xmlText, string_view sourceLabel, const AssetComposeContext& context )
    {
        // 부모를 가리키면(`_base="..."`) 부모 칸 위에 자식이 적은 칸만 덮은 한 벌로 펼친 뒤 읽는다 — 손 머티리얼이 견본 칸을 베끼지 않게.
        const string parentPath = DataInheritance::findBasePath( xmlText ); // 저장이 부모와의 차이로 쓴다
        string       flatText;
        bool         bComposed = false;
        if ( AssetComposer::compose( xmlText, sourceLabel, context, flatText, bComposed ) == false )
            return false;
        XMLDocument doc;
        if ( doc.parse( bComposed ? string_view( flatText ) : xmlText ) == false )
            return false;

        XMLNode root = doc.getRoot( "MaterialDef" );
        if ( root.isValid() == false )
            return false;

        if ( AssetXMLFormat::upgradeToCurrentXMLVersion( Material::kAssetType, root ) == false )
            return false;

        // 루트 칸(이름 · 셰이더 · 알파 모드)은 스키마로 읽는다 — 적지 않은 알파 모드는 불투명이고, 모르는 이름은 로드 오류다(불투명으로 조용히 가지 않는다). 렌더 상태 칸은 뒤의 `parseRenderProperties` 가 읽는다.
        const string_view                      sourceName{ root.getAttributeText( "name" ) };
        PropertyReadResult<MaterialRootParams> rootRead = XMLFields::readPropertiesAndReport<MaterialRootParams>( root, sourceName, { "formatVersion" }, &MaterialXML::isRenderStateAttribute );
        if ( rootRead._bValid == false )
            return false;
        const MaterialRootParams& rootParams = rootRead._value; // 람다가 잡는다 — C++17 은 구조적 바인딩을 람다로 잡지 못한다
        // 정의는 새 값에 읽고 다 읽었을 때만 옮긴다. 진 다시 읽기(에디터 미리보기)가 그리던 머티리얼을 반쯤 바꾸지 않게.
        vector<MaterialProperty> listProperty;
        const bool               bRead = StagedRead::into( _desc, [&]( MaterialDef& desc )
                      {
            desc._name       = rootParams._name;
            desc._parentPath = parentPath;
            desc._shaderPath = _desc._shaderPath; // 옮긴 뒤 setShaderPath 가 바꾼다. 경로 해시 표시가 함께 가야 한다

            XMLNode props = root.findChild( "_properties" );
            if ( props.isValid() )
            {
                for ( XMLNode item = props.findChild( "item" ); item; item = item.findNextSibling( "item" ) )
                {
                    MaterialProperty prop{};
                    if ( MaterialXML::parsePropertyNode( item, prop ) == false )
                        return false;
                    if ( prop._name.empty() == false )
                        listProperty.push_back( std::move( prop ) );
                }
            }

            if ( MaterialXML::parsePermutationNode( root, desc._permutations ) == false )
                return false;
            if ( MaterialXML::parseRenderProperties( root, rootParams, sourceName, desc ) == false )
                return false;
            // 그리기 목록과 셰이더가 어긋난 머티리얼은 읽지 않는다 — 블렌드 define 과 알파 모드가 다르면 알파가 새거나 불투명 목록에서 섞인다. 나머지 기능 조합은 아래 `validateFeatures` 가 본다.
            const bool bBlend       = desc._alphaMode == MaterialAlphaMode::Blend;
            const bool bTranslucent = desc._permutations.hasAlwaysDefine( kMaterialTranslucentDefine );
            if ( bTranslucent != bBlend )
            {
                SW_LOG_ERROR_ID( "Material.DrawListMismatch", "Material '%#' (%#): alphaMode Blend %#, %# %# - the define goes with Blend and only with Blend", desc._name, sourceLabel,
                                 bBlend ? "yes" : "no", kMaterialTranslucentDefine, bTranslucent ? "yes" : "no" );
                return false;
            }

            // 적은 문턱값은 셰이더가 읽는 프로퍼티로 간다. 프로퍼티가 없는 셰이더(문턱이 코드에 있다)에는 기본값 밖의 값을 받아 줄 곳이 없다.
            if ( rootParams._alphaCutoff.has_value() )
            {
                bool bApplied = false;
                for ( MaterialProperty& prop : listProperty )
                {
                    if ( string_view( prop._name ) != kAlphaCutoffProperty )
                        continue;
                    prop._value = to_string( desc._alphaCutoff );
                    bApplied    = true;
                }
                if ( bApplied == false && desc._alphaCutoff != MaterialDef{}._alphaCutoff )
                {
                    SW_LOG_ERROR_ID( "Material.AlphaCutoffNoProperty", "%#: alphaCutoff has nowhere to go - the material has no %# property", sourceName, kAlphaCutoffProperty );
                    return false;
                }
            }
            // 낼 수 있는 조합(에셋 상태 + 런타임 스위치)마다 옮기기 전에 본다. 켤 수 있는 스위치가 그려지지 않는 조합을 만들면 여기서 멈춘다(배포에서 켠 뒤 사라지지 않게).
            // 에뮬 백엔드(DX11 · GL · WebGPU)는 머티리얼 텍스처를 고정 칸 `shaderslot::kMaterialTextureCount` 개에만 건다. 같은 플랫폼의 대체 백엔드라 넘으면 백엔드와 무관하게 로드 오류다
            // (언리얼도 SM5 샘플러 16 개를 넘으면 머티리얼 컴파일 오류다). shortcut: Vulkan 하나인 Android 전용 머티리얼도 막는다 — 그 요구가 생기면 대상 플랫폼의 백엔드 목록으로 가른다.
            uint32 textureCount = 0;
            for ( const MaterialProperty& prop : listProperty )
            {
                textureCount += MaterialPacking::isTextureType( prop._type ) ? 1u : 0u;
            }
            if ( textureCount > shaderslot::kMaterialTextureCount )
            {
                SW_LOG_ERROR_ID( "Material.TooManyTextures", "Material '%#' (%#): %# texture properties - DX11, OpenGL and WebGPU bind at most %#", desc._name, sourceLabel, textureCount,
                                               shaderslot::kMaterialTextureCount );
                return false;
            }
            vector<vector<string>> listVariantDefine;
            MaterialInternal::collectRuntimeSwitchDefines( desc, listProperty, _qualityLevel, _maxShaderLOD, listVariantDefine );
            bool bSupported = true;
            for ( const vector<string>& listDefine : listVariantDefine )
            {
                bSupported = MaterialPermutation::validateFeatures( desc, listProperty, listDefine, sourceLabel ) && bSupported;
            }
            return bSupported;
        } );
        if ( bRead == false )
            return false;
        setShaderPath( rootParams._shaderPath.path() );

        _bDefinesDirty = SW_TRUE;
        ++_loadGeneration; // 인스턴스의 정의 캐시가 다시 만든다 — 부모 해시가 같아도 덮은 칸의 뜻이 바뀌었을 수 있다
        // 다시 읽기(에디터 미리보기 · 머티리얼 패널)는 같은 객체를 제자리에서 바꾼다 — 셰이더 · define 이 달라졌을 수 있다. 주인을 적어 장면 빌더가 이 머티리얼을 쓰는 칸만 다시 모은다.
        MaterialPermutation::recordPermutationChange( this );
        applyProperties( std::move( listProperty ) );
        return true;
    }

    void Material::applyProperties( vector<MaterialProperty>&& listProperty )
    {
        _data._listProperty = std::move( listProperty );
        rebuildPropertyNames();
        // 다시 로드하면 프로퍼티가 XML 순서로 다시 쌓인다 — 셰이더 레이아웃에 맞춘 상태도 함께 풀어야 다음 ensureShaderLayout 이 다시 맞춘다.
        // 표시가 남으면 XML 순서 바이트와 옛 stride 가 함께 GPUScene 에 올라간다(셰이더가 읽는 자리에 다른 프로퍼티 값).
        _bShaderLayoutSynced = SW_FALSE;
        _elementStride       = 0;
        rebuildCollectionBindings();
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
