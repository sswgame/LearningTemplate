#include "pch.h"

#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Rendering/Graphics/Material/IMaterialChangeListener.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialCache.h"
#include "Engine/Rendering/Graphics/Material/MaterialPacking.h"
#include "Engine/Rendering/Graphics/Material/MaterialPermutation.h"
#include "Engine/Rendering/Graphics/Material/MaterialRenderProxy.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHI.h"
#include "Engine/Rendering/Graphics/RHI/RHIRenderResource.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"

namespace sw
{
    namespace
    {
        struct MaterialInstanceInternal
        {
            /** @brief 실수 칸의 성분 수입니다. 실수가 아니면 0 입니다. */
            static uint32 getFloatComponentCount( MaterialPropertyKind type )
            {
                switch ( type )
                {
                    case MaterialPropertyKind::Float:
                    case MaterialPropertyKind::Range:
                        return 1;
                    case MaterialPropertyKind::Float2:
                        return 2;
                    case MaterialPropertyKind::Float3:
                        return 3;
                    case MaterialPropertyKind::Float4:
                    case MaterialPropertyKind::Color:
                        return 4;
                    default:
                        return 0;
                }
            }

            /**
             * @brief 부모의 매개변수 모양(셰이더 타입)이 쓰려는 값의 모양과 맞는지 봅니다. 어긋나면 로그 id 와 함께 false 입니다.
             * @details float4 글("0.5 0 0 0")을 스칼라(Float/Range)에 쓰면 패킹이 못 읽는 글로 거절한다. 부모에 없는 이름은 다른 변형이 쓸 수 있어 통과시킨다.
             *          쓸 때가 아니라 렌더 사본을 만들 때(`rebuildRenderData`, 게임 스레드, 부모 초기화 뒤) 본다 — 부모의 속성 목록은 디바이스 초기화가 채우고
             *          맞추므로 쓸 때 읽으면 비어 있거나(검사가 조용히 빠진다) 비동기 씬 로드 워커에서 게임 스레드의 초기화와 겹친다(언리얼 MID 도 쓸 때는 이름 · 값만 둔다).
             */
            [[nodiscard]] static bool validateShape( const MaterialProperty* pProp, bool bScalar )
            {
                if ( pProp == nullptr )
                    return true;
                const MaterialPropertyKind shaderType     = pProp->_shaderType;
                const bool                 bIsScalar      = shaderType == MaterialPropertyKind::Float;
                const bool                 bIsVector      = shaderType == MaterialPropertyKind::Float2 || shaderType == MaterialPropertyKind::Float3 || shaderType == MaterialPropertyKind::Float4;
                const bool                 bShapeMismatch = bScalar ? bIsVector : bIsScalar;
                if ( bShapeMismatch )
                {
                    SW_LOG_ERROR_ID( "Material.ParameterShapeMismatch", "Material parameter '%#' is %# and cannot take a %# value", pProp->_name, MaterialPacking::typeToString( shaderType ),
                                     bScalar ? "scalar" : "vector" );
                    return false;
                }
                return true;
            }

            /** @brief 값을 넣거나 바꿉니다. 이미 같은 값이면 false 입니다(매 프레임 같은 키워드를 켜는 코드가 퍼뮤테이션 변경을 적지 않게). */
            static bool insertOrAssign( vector<pair<hashed_string, bool>>& listPair, hashed_string key, bool bState )
            {
                for ( pair<hashed_string, bool>& entry : listPair )
                {
                    if ( entry.first == key )
                    {
                        if ( entry.second == bState )
                            return false;
                        entry.second = bState;
                        return true;
                    }
                }
                listPair.push_back( { key, bState } );
                return true;
            }

            /** @brief 덮어쓴 텍스처 @p load 가 쥔 텍스처입니다. 없거나 실패했으면 nullptr(표지 없음)입니다. */
            static const Texture2D* findLoadedTexture( const TextureHandle& load ) { return load.isValid() && load.hasFailed() == false ? load.getOperation()->getTexture() : nullptr; }

            /** @brief 부모의 @p name 칸이 키워드를 내는 Bool · Keyword 칸(`shaderKeyword`)이면 true 입니다 — 그 값 덮어쓰기는 define 을 바꾼다(`Material::computeShaderDefines`). */
            static bool isKeywordValueProperty( const Material* pParent, hashed_string name )
            {
                const MaterialProperty* pProp = pParent != nullptr ? pParent->findProperty( name ) : nullptr;
                return pProp != nullptr && ( pProp->_type == MaterialPropertyKind::Bool || pProp->_type == MaterialPropertyKind::Keyword ) && pProp->_shaderKeyword.empty() == false;
            }
        };
    } // namespace

    shared_ptr<MaterialInstance> MaterialInstance::create( Material* pParentMaterial )
    {
        return sw::make_shared<MaterialInstance>( CreateKey{}, pParentMaterial );
    }

    MaterialInstance::MaterialInstance( const CreateKey&, Material* pParentMaterial )
        : _pParentMaterial{ pParentMaterial }
        , _listValueOverride{}
        , _listTextureOverride{}
        , _listKeywordOverride{}
        , _renderProxy{ MaterialRenderProxy::create() }
        , _renderData{}
        , _parentBufferGeneration{ 0 }
        , _overrideRevision{}
        , _renderDataOverrideRevision{ 0 }
        , _pTextureDevice{ nullptr }
        , _defineCache{}
        , _parentPermutationHash{ 0 }
        , _parentLoadGeneration{ 0 }
        , _bRebuildAll{ SW_TRUE }
        , _instReserved{ 0 }
        , _renderResourceHook{ make_unique<RHIRenderResourceHook<MaterialInstance>>( *this ) }
    {
    }

    MaterialInstance::~MaterialInstance()
    {
        // 지켜보기에서 먼저 뺀다. 묻는 중이면 끝날 때까지 기다리므로, 아래에서 놓는 덮어쓰기를 다른 스레드의 묻기가 읽지 않는다.
        MaterialCache* const pCache = AssetManager::findAssetCache<MaterialCache>( engine::findSubsystem<AssetManager>() );
        if ( pCache != nullptr )
            pCache->getCompletionWatch().untrack( this );
        // 텍스처를 요청한 디바이스가 죽었으면 clearRHI 가 이미 비웠다. 남아 있으면 살아 있는 디바이스다. 상수 버퍼는 프록시가 놓는다.
        releaseTextureOverrides();
    }

    MaterialPendingLoadTracker::PollResult MaterialInstance::pollTextureCompletion( void* pOwner )
    {
        return static_cast<const MaterialInstance*>( pOwner )->hasPendingTextureLoad() ? MaterialPendingLoadTracker::PollResult::Pending : MaterialPendingLoadTracker::PollResult::Complete;
    }

    bool MaterialInstance::hasPendingTextureLoad() const
    {
        for ( const TextureOverride& texture : _listTextureOverride )
        {
            const bool bLoadComplete = texture._load.isReady() || texture._load.hasFailed();
            if ( texture._load.isValid() && bLoadComplete == false )
                return true;
            // 머티리얼이 위젯 · 카메라보다 먼저 렌더 타깃을 빌렸다. 색 공간이 알려지면 표시 신호 표지를 다시 정해 담는다(`syncTextureOverrides`).
            if ( Texture2D::isAwaitingColorSpace( texture._assetPath, MaterialInstanceInternal::findLoadedTexture( texture._load ) ) )
                return true;
        }
        return false;
    }

    void MaterialInstance::clearRHI( IRHIDevice* pDevice )
    {
        // 텍스처는 디바이스와 함께 갔다(TextureCache 의 Texture2D 도 같은 통보를 받는다). 참조만 놓는다.
        if ( _pTextureDevice == pDevice )
            releaseTextureOverrides();
    }

    void MaterialInstance::releaseRHI( IRHIDevice* pRHI )
    {
        if ( pRHI == nullptr || _pTextureDevice == pRHI )
            releaseTextureOverrides();
    }

    MaterialRenderBinding MaterialInstance::getRenderBinding( const MaterialRenderInputs& inputs )
    {
        if ( _pParentMaterial == nullptr )
            return MaterialRenderBinding{};
        // 부모를 직접 그리지 않아도 부모의 레이아웃 · 텍스처 SRV 를 맞춘다 — 그래야 아래 세대 비교가 부모의 새 바이트를 본다.
        _pParentMaterial->syncRenderState( inputs );
        // 텍스처는 부모가 빌린 디바이스로 요청한다. 부모가 아직 초기화 전이면 디바이스가 없어 덮어쓴 텍스처를 미룬다(그동안 부모 텍스처가 보인다).
        IRHIDevice* pDevice = _pParentMaterial->findRHIDevice();
        // 텍스처 덮어쓰기의 새 SRV(다시 올림 · 비동기 로드 끝)는 텍스처 캐시의 세대가 알린다 — 장면 스냅샷도 그 세대를 함께 본다.
        const bool bTextureChanged = pDevice != nullptr && syncTextureOverrides( pDevice );
        // 부모 값이 바뀌었으면(값 · 레이아웃 · 다시 로드 · 텍스처 슬롯) 사본도 낡았다. 덮어쓰기가 바뀔 때만 다시 만들면 덮어쓰지 않은 파라미터에서
        // 부모의 값 변경과 다시 맞춘 레이아웃을 놓친다.
        const bool bParentChanged   = _parentBufferGeneration != _pParentMaterial->getBufferGeneration();
        const bool bOverrideChanged = _overrideRevision.get() != _renderDataOverrideRevision;
        const bool bInputsChanged   = bTextureChanged || bParentChanged;
        const bool bNoCurrentData   = _bRebuildAll == SW_TRUE || _renderData == nullptr;
        if ( bInputsChanged || bNoCurrentData )
            rebuildRenderData( pDevice );
        else if ( bOverrideChanged )
            patchRenderData();
        return MaterialRenderBinding{ _renderProxy, _renderData };
    }

    void MaterialInstance::rebuildRenderData( IRHIDevice* pDevice )
    {
        shared_ptr<MaterialRenderSnapshot> data = sw::make_shared<MaterialRenderSnapshot>();
        data->_bytes                            = _pParentMaterial->getBuffer();
        data->_elementStride                    = _pParentMaterial->getElementStride();
#if defined( SW_DO_CHECKS )
        data->_debugName = hashed_string( _pParentMaterial->getName() );
#endif
        _parentBufferGeneration     = _pParentMaterial->getBufferGeneration();
        _renderDataOverrideRevision = _overrideRevision.get();
        _bRebuildAll                = SW_FALSE;
        // 부모 바이트가 비었으면(레이아웃 오류 — 오류는 부모가 남겼다) 빈 사본이다. 렌더 스레드는 빈 바이트를 올리지 않는다.
        if ( data->_bytes.empty() == false )
        {
            dropShapeMismatchedOverrides();
            for ( ValueOverride& valueOverride : _listValueOverride )
            {
                packValueOverride( valueOverride, data->_bytes );
            }
            // 덮어쓴 텍스처: 네이티브 bindless 는 지금 SRV 인덱스를, 슬롯 바인딩 백엔드(DX11 · GL)는 부모의 슬롯 서수를 넣는다(부모와 같은 입구 `Texture2D::getMaterialTextureIndex`).
            const bool bNativeBindless = pDevice != nullptr && pDevice->supportsNativeBindlessSampling();
            for ( TextureOverride& texture : _listTextureOverride )
            {
                const RHITextureSRVIndex srv = texture.getStableSRV();
                if ( srv == kInvalidDescriptorIndex || pDevice == nullptr )
                    continue;
                const optional<uint32> ordinal = bNativeBindless ? optional<uint32>{ 0u } : findTextureSlot( texture._name ); // 네이티브는 서수를 읽지 않는다
                if ( ordinal.has_value() && _pParentMaterial->resolveProperty( texture._name, texture._handle ) != nullptr )
                    _pParentMaterial->packTextureIntoBuffer( texture._handle, Texture2D::getMaterialTextureIndex( *pDevice, srv, *ordinal, MaterialInstanceInternal::findLoadedTexture( texture._load ) ), data->_bytes );
            }
        }
        fillTextureSlots( data->_arrTextureSRV, shaderslot::kMaterialTextureCount );
        _renderData = std::move( data );
    }

    void MaterialInstance::patchRenderData()
    {
        _renderDataOverrideRevision = _overrideRevision.get();
        if ( _renderData->_bytes.empty() )
            return; // 부모의 레이아웃 오류 — 부모가 다시 맞춰지면 통째로 짓는다
        shared_ptr<MaterialRenderSnapshot> data;
        const vector<uint8>&               parentBytes = _pParentMaterial->getBuffer();
        for ( ValueOverride& valueOverride : _listValueOverride )
        {
            if ( valueOverride._bDirty == SW_FALSE )
                continue;
            const MaterialProperty* pProp = _pParentMaterial->resolveProperty( valueOverride._name, valueOverride._handle );
            if ( pProp == nullptr )
            {
                valueOverride._bDirty = SW_FALSE; // 부모에 없는 이름이다(다른 변형이 쓸 수 있다)
                continue;
            }
            if ( MaterialPacking::isTextureType( pProp->_type ) )
            {
                rebuildRenderData( _pParentMaterial->findRHIDevice() ); // 텍스처 칸에 글로 쓴 값 — 같은 칸의 텍스처 덮어쓰기가 뒤에 얹혀야 한다
                return;
            }
            if ( data == nullptr )
                data = sw::make_shared<MaterialRenderSnapshot>( *_renderData );
            // 거절된 값(모양 어긋남 · 못 읽는 글)은 앞 값이 아니라 부모 값이다 — 칸을 부모 값으로 되돌린 뒤 쓴다(통째로 짓는 길과 같은 결과).
            if ( pProp->_offset + pProp->_size <= parentBytes.size() && pProp->_offset + pProp->_size <= data->_bytes.size() )
                Memory::copy( data->_bytes.data() + pProp->_offset, parentBytes.data() + pProp->_offset, pProp->_size );
            if ( valueOverride._kind == ValueKind::Text || MaterialInstanceInternal::validateShape( pProp, valueOverride._kind == ValueKind::Scalar ) )
                packValueOverride( valueOverride, data->_bytes );
            else
                valueOverride._name = hashed_string{}; // 알렸다 — 아래에서 뺀다
        }
        VectorUtil::removeIf( _listValueOverride, []( const ValueOverride& valueOverride )
        { return valueOverride._name.empty(); } );
        if ( data != nullptr )
            _renderData = std::move( data );
    }

    void MaterialInstance::packValueOverride( ValueOverride& inoutOverride, vector<uint8>& inoutBytes ) const
    {
        inoutOverride._bDirty         = SW_FALSE;
        const MaterialProperty* pProp = _pParentMaterial->resolveProperty( inoutOverride._name, inoutOverride._handle );
        if ( pProp == nullptr )
            return;
        // 못 읽는 값은 패커가 오류로 남기고 칸은 부모 값 그대로다.
        if ( inoutOverride._kind == ValueKind::Text )
            (void)MaterialPacking::packValueIntoBuffer( *pProp, inoutOverride._text, inoutBytes );
        else if ( inoutOverride._kind == ValueKind::LinearColor )
            (void)MaterialPacking::packLinearColorIntoBuffer( *pProp, inoutOverride._arrValue, inoutBytes );
        else
            (void)MaterialPacking::packFloatsIntoBuffer( *pProp, inoutOverride._arrValue, inoutOverride.getFloatCount(), inoutBytes );
    }

    void MaterialInstance::dropShapeMismatchedOverrides()
    {
        // 어긋난 값은 한 번 알리고 버린다(쓸 때 거절하던 것과 같은 결과) — 남겨 두면 사본을 만들 때마다 다시 알린다.
        const Material* pParent = _pParentMaterial;
        VectorUtil::removeIf( _listValueOverride, [pParent]( const ValueOverride& valueOverride )
        { return valueOverride._kind != ValueKind::Text && MaterialInstanceInternal::validateShape( pParent->findProperty( valueOverride._name ), valueOverride._kind == ValueKind::Scalar ) == false; } );
    }

    string MaterialInstance::ValueOverride::makeText() const
    {
        return _kind == ValueKind::Text ? _text : MaterialPacking::formatFloats( _arrValue, getFloatCount() );
    }

    const MaterialInstance::ValueOverride* MaterialInstance::findValueOverride( hashed_string name ) const
    {
        return VectorUtil::findBy<&ValueOverride::_name>( _listValueOverride, name );
    }

    MaterialInstance::ValueOverride* MaterialInstance::findValueOverride( hashed_string name )
    {
        return VectorUtil::findBy<&ValueOverride::_name>( _listValueOverride, name );
    }

    void MaterialInstance::assignFloats( hashed_string name, ValueKind kind, const float32* pValue, uint32 count )
    {
        if ( rejectStaticValue( name ) )
            return;
        const ScopedMaterialChange change( MaterialChangeKind::Parameter, this, getParentName(), name, [this, name]
        { return describeValue( MaterialChangeKind::Parameter, name ); } );
        ValueOverride*             pOverride = findValueOverride( name );
        if ( pOverride == nullptr )
        {
            pOverride        = &_listValueOverride.emplace_back();
            pOverride->_name = name;
        }
        else if ( pOverride->_kind == kind && Memory::compare( pOverride->_arrValue, pValue, count * sizeof( float32 ) ) == 0 )
        {
            return;
        }
        pOverride->_text.clear();
        pOverride->_kind   = kind;
        pOverride->_bDirty = SW_TRUE;
        Memory::copy( pOverride->_arrValue, pValue, count * sizeof( float32 ) );
        markRenderDirty();
    }

    bool MaterialInstance::syncTextureOverrides( IRHIDevice* pRHI )
    {
        if ( _listTextureOverride.empty() )
            return false; // 인스턴스마다 getRenderBinding 이 부르므로 비었으면 캐시 조회 전에 나간다
        TextureCache* const pTextures = AssetManager::findAssetCache<TextureCache>( engine::findSubsystem<AssetManager>() );
        if ( pTextures == nullptr )
            return false;
        TextureCache& textures = *pTextures;
        bool          bChanged{ false };
        // 디바이스가 바뀌었으면 옛 디바이스로 요청한 것을 놓고 새로 요청한다(옛 것이 이미 죽었으면 clearRHI 가 먼저 와서 비웠다).
        if ( _pTextureDevice != nullptr && _pTextureDevice != pRHI )
        {
            releaseTextureOverrides();
            bChanged = true;
        }
        _pTextureDevice = pRHI;

        for ( TextureOverride& texture : _listTextureOverride )
        {
            if ( texture._acquiredPath != texture._assetPath )
            {
                texture._load.reset();
                texture._acquiredPath = texture._assetPath;
                bChanged              = true;
                // 게임 스레드가 디스크를 기다리지 않게 워커가 읽는다 — 다 읽기 전 프레임은 로드 중 텍스처가 보인다(`Material` 의 텍스처 자리와 같은 길, 언리얼 MID 도
                // 스트리밍 중인 텍스처 파라미터는 낮은 밉 · 기본 텍스처로 그린다). 요청이 곧바로 번호를 주고 업로드가 끝나면 같은 번호를 다시 묶으므로(R-6) 다시 패킹하지 않는다.
                if ( texture._assetPath.empty() == false )
                    texture._load = textures.request( texture._assetPath, TaskExecutionThread::Worker, TextureStreamingGroup::Streamable );
                // 끝나는 때(성공 · 실패)를 머티리얼 캐시가 지켜본다 — 끝나면 이 인스턴스가 렌더 값 변경 기록에 실려 다음 맞추기가 다시 본다(실패면 부모 텍스처로 다시 패킹).
                // 아무도 이 인스턴스를 만지지 않는 프레임에 실패가 오면, 바뀐 주인만 맞추는 장면 빌더가 그것을 보지 못한다.
                MaterialCache* const pCache = AssetManager::findAssetCache<MaterialCache>( engine::findSubsystem<AssetManager>() );
                if ( pCache != nullptr && hasPendingTextureLoad() )
                    pCache->getCompletionWatch().track( this, &MaterialInstance::pollTextureCompletion );
            }
            if ( texture._load.hasFailed() )
            {
                SW_LOG_WARNING_ID( "MaterialInstance.MaterialInstanceTextureCouldNot", "Material instance of '%#': texture '%#' for '%#' could not be loaded (%#) — the parent's texture stays.", getParentName(),
                                   texture._assetPath.c_str(), texture._name.c_str(), texture._load.getError().c_str() );
                texture._load.reset(); // 경로는 적어 두었다 — 다시 묻지 않는다(같은 경로를 다시 주면 `setTextureParameter` 가 다시 시도하게 한다)
                bChanged = true;       // 쥐던 번호(누락 체커)를 놓았다 — 부모의 텍스처로 다시 패킹한다
            }
            const Texture2D* const pLoaded        = MaterialInstanceInternal::findLoadedTexture( texture._load );
            const bool             bDisplaySignal = pLoaded != nullptr && pLoaded->isDisplaySignal();
            if ( bDisplaySignal != texture._bDisplaySignal )
            {
                texture._bDisplaySignal = bDisplaySignal;
                bChanged                = true; // 렌더 타깃의 색 공간 알림이 뒤에 왔다 — 표지를 바꿔 다시 담는다
            }
        }
        // 지운 덮어쓰기(빈 경로)는 놓은 뒤 뺀다.
        VectorUtil::removeIf( _listTextureOverride, []( const TextureOverride& texture )
        { return texture._assetPath.empty() && texture._load.isValid() == false; } );

        return bChanged;
    }

    void MaterialInstance::releaseTextureOverrides()
    {
        for ( TextureOverride& texture : _listTextureOverride )
        {
            texture._load.reset(); // 참조는 핸들이 쥐었다 — 놓으면 캐시에 돌려준다(`Material::releaseTextureAssets` 와 같다)
            texture._acquiredPath.clear();
        }
        _pTextureDevice = nullptr;
        _bRebuildAll    = SW_TRUE;
        markRenderDirty();
    }

    optional<uint32> MaterialInstance::findTextureSlot( hashed_string name ) const
    {
        if ( _pParentMaterial == nullptr )
            return nullopt;
        // 서수는 부모의 텍스처 프로퍼티 차례로 고정이다(빈 칸 포함) — 덮어쓰기는 같은 칸에 든다. 셰이더 변형이 그 칸만 선언하므로 뒤에 칸을 잇지 않는다.
        const optional<uint32> parentSlot = _pParentMaterial->findTextureSlot( name );
        return parentSlot.has_value() && *parentSlot < shaderslot::kMaterialTextureCount ? parentSlot : nullopt;
    }

    void MaterialInstance::fillTextureSlots( RHITextureSRVIndex* pOutSlot, uint32 slotCount ) const
    {
        if ( pOutSlot == nullptr || _pParentMaterial == nullptr )
            return;
        _pParentMaterial->copyTextureSRVs( pOutSlot, slotCount );
        for ( const TextureOverride& texture : _listTextureOverride )
        {
            const RHITextureSRVIndex srv = texture.getStableSRV();
            if ( srv == kInvalidDescriptorIndex )
                continue;
            const optional<uint32> slot = findTextureSlot( texture._name );
            if ( slot.has_value() && *slot < slotCount )
                pOutSlot[*slot] = srv;
        }
    }

    void MaterialInstance::clearOverrides()
    {
        // 지운 값은 하나씩 적지 않고 덮어쓰기 수로 적는다.
        const ScopedMaterialChange change( MaterialChangeKind::Parameter, this, getParentName(), hashed_string( "(all overrides)" ), [this]
        {
            StringBuilder<constant::buffer::kMax32> text;
            text.appendFormat( "%# overrides", static_cast<uint32>( _listValueOverride.size() + _listKeywordOverride.size() ) );
            return text.toString();
        } );
        _listValueOverride.clear();
        // 텍스처는 돌려준 뒤 뺀다(syncTextureOverrides) — 여기서 지우면 빌린 참조를 잃는다.
        for ( TextureOverride& texture : _listTextureOverride )
        {
            texture._assetPath.clear();
        }
        _listKeywordOverride.clear();
        _bRebuildAll = SW_TRUE;
        _defineCache.markChanged( this );
        markRenderDirty();
    }

    bool MaterialInstance::enableKeyword( hashed_string keyword )
    {
        return setRuntimeSwitch( keyword, true );
    }

    bool MaterialInstance::disableKeyword( hashed_string keyword )
    {
        return setRuntimeSwitch( keyword, false );
    }

    bool MaterialInstance::setRuntimeSwitch( hashed_string keyword, bool bEnabled )
    {
        const MaterialStaticSwitch* pSwitch = _pParentMaterial != nullptr ? _pParentMaterial->getPermutations().findSwitch( keyword, true ) : nullptr;
        if ( pSwitch == nullptr )
        {
            SW_LOG_ERROR_ID( "MaterialInstance.KeywordUnknown", "Material instance: the parent material '%#' declares no static switch '%#'", getParentName(), keyword.c_str() );
            return false;
        }
        if ( pSwitch->_bShaderFeature != SW_FALSE )
        {
            SW_LOG_ERROR_ID( "MaterialInstance.KeywordNotRuntime", "Material instance of '%#': static switch '%#' is a shader feature (bShaderFeature=\"1\") - only asset states are cooked, so set it in a child material (_base)",
                             getParentName(), keyword.c_str() );
            return false;
        }
        // 덮어쓰기는 스위치 이름으로 든다 — 키워드로 켜도 이름으로 켜도 한 칸이다.
        const hashed_string        name( pSwitch->_name.c_str() );
        const ScopedMaterialChange change( MaterialChangeKind::Permutation, this, getParentName(), name, [this, name]
        { return describeValue( MaterialChangeKind::Permutation, name ); } );
        if ( MaterialInstanceInternal::insertOrAssign( _listKeywordOverride, name, bEnabled ) == false )
            return true; // 이미 그 상태다 — 퍼뮤테이션이 그대로다
        _defineCache.markChanged( this );
        markRenderDirty();
        return true;
    }

    bool MaterialInstance::rejectStaticValue( hashed_string name ) const
    {
        if ( MaterialInstanceInternal::isKeywordValueProperty( _pParentMaterial, name ) == false )
            return false;
        SW_LOG_ERROR_ID( "MaterialInstance.StaticValueRejected",
                         "Material instance of '%#': '%#' emits a shader keyword - a runtime value would make an uncooked permutation, so set it in a child material (_base) or use a runtime switch (enableKeyword)",
                         getParentName(), name.c_str() );
        return true;
    }

    bool MaterialInstance::setParameter( hashed_string name, string_view value )
    {
        if ( rejectStaticValue( name ) )
            return false;
        const ScopedMaterialChange change( MaterialChangeKind::Parameter, this, getParentName(), name, [this, name]
        { return describeValue( MaterialChangeKind::Parameter, name ); } );
        ValueOverride*             pOverride = findValueOverride( name );
        if ( pOverride == nullptr )
        {
            pOverride        = &_listValueOverride.emplace_back();
            pOverride->_name = name;
        }
        else if ( pOverride->_kind == ValueKind::Text && pOverride->_text == value )
        {
            return true;
        }
        pOverride->_kind   = ValueKind::Text;
        pOverride->_text   = value;
        pOverride->_bDirty = SW_TRUE;
        markRenderDirty();
        return true;
    }

    void MaterialInstance::setScalarParameter( hashed_string name, float32 value )
    {
        assignFloats( name, ValueKind::Scalar, &value, 1 );
    }

    void MaterialInstance::setVectorParameter( hashed_string name, const float4& value )
    {
        const float32 arrValue[4] = { value._x, value._y, value._z, value._w };
        assignFloats( name, ValueKind::Vector, arrValue, 4 );
    }

    void MaterialInstance::setLinearColorParameter( hashed_string name, const float4& linearColor )
    {
        const float32 arrValue[4] = { linearColor._x, linearColor._y, linearColor._z, linearColor._w };
        assignFloats( name, ValueKind::LinearColor, arrValue, 4 );
    }

    void MaterialInstance::setTextureParameter( hashed_string name, string_view textureAssetPath )
    {
        const ScopedMaterialChange change( MaterialChangeKind::Texture, this, getParentName(), name, [this, name]
        { return describeValue( MaterialChangeKind::Texture, name ); } );
        // 원하는 경로만 적는다. 빌리고 돌려주는 것은 다음 getRenderBinding 이다(syncTextureOverrides).
        _bRebuildAll = SW_TRUE;
        markRenderDirty();
        for ( TextureOverride& texture : _listTextureOverride )
        {
            if ( texture._name != name )
                continue;
            texture._assetPath = string( textureAssetPath );
            // 같은 경로를 다시 주면 지난번에 읽지 못한 것을 다시 시도한다(파일을 고친 뒤). 읽는 중이거나 준비된 것은 그대로 둔다.
            if ( texture._load.isValid() == false )
                texture._acquiredPath.clear();
            return;
        }
        if ( textureAssetPath.empty() )
            return;
        TextureOverride texture{};
        texture._name      = name;
        texture._assetPath = string( textureAssetPath );
        _listTextureOverride.push_back( std::move( texture ) );
    }

    string_view MaterialInstance::getParentName() const
    {
        return _pParentMaterial != nullptr ? string_view( _pParentMaterial->getName() ) : string_view( "<none>" );
    }

    MaterialPermutationDef MaterialInstance::makePermutations() const
    {
        MaterialPermutationDef permutations = _pParentMaterial->getPermutations();
        for ( const pair<hashed_string, bool>& keywordOverride : _listKeywordOverride )
        {
            const hashed_string&  name    = keywordOverride.first;
            MaterialStaticSwitch* pSwitch = permutations.findSwitch( name, false );
            if ( pSwitch == nullptr )
            {
                // 켠 뒤 부모를 다시 읽어 스위치가 없어졌다 — 부모가 선언한 칸만 define 이 되어, 쿠킹하지 않은 define 글이 퍼뮤테이션에 섞이지 않는다.
                SW_LOG_ERROR_ID( "MaterialInstance.KeywordUnknown", "Material instance: the parent material '%#' declares no static switch '%#'", getParentName(), name.c_str() );
                continue;
            }
            pSwitch->_bEnabled = keywordOverride.second ? 1 : 0;
        }
        return permutations;
    }

    uint32 MaterialInstance::readFloatParameter( const Material& parent, const MaterialInstance* pInstance, hashed_string name, float4& outValue, bool& outbOverridden )
    {
        outValue                      = float4{ 0.0f, 0.0f, 0.0f, 0.0f };
        outbOverridden                = false;
        const MaterialProperty* pProp = parent.findProperty( name );
        const uint32            count = pProp != nullptr ? MaterialInstanceInternal::getFloatComponentCount( pProp->_type ) : 0;
        if ( count == 0 )
            return 0;
        const ValueOverride* pOverride = pInstance != nullptr ? pInstance->findValueOverride( name ) : nullptr;
        outbOverridden                 = pOverride != nullptr;
        float32 arrValue[4]{};
        if ( pOverride != nullptr && pOverride->_kind != ValueKind::Text )
        {
            Memory::copy( arrValue, pOverride->_arrValue, sizeof( arrValue ) );
        }
        else
        {
            const string&     parentText = pProp->_value.empty() == false ? pProp->_value : pProp->_defaultValue;
            const string_view text       = pOverride != nullptr ? string_view{ pOverride->_text } : string_view{ parentText };
            StringSplitParams params{};
            params._bDropEmpty = true;
            size_t      cursor = 0;
            string_view token;
            for ( uint32 index = 0; index < count && StringUtil::takeToken( text, cursor, " ,", params, token ); ++index )
            {
                if ( StringUtil::parseFloat( token, arrValue[index] ) == false )
                    return 0;
            }
        }
        outValue = float4{ arrValue[0], arrValue[1], arrValue[2], arrValue[3] };
        return count;
    }

    void MaterialInstance::writeFloatParameter( hashed_string name, const float4& value, uint32 count )
    {
        const ValueOverride* pOverride = findValueOverride( name );
        if ( count == 1 )
            setScalarParameter( name, value._x );
        else if ( pOverride != nullptr && pOverride->_kind == ValueKind::LinearColor )
            setLinearColorParameter( name, value );
        else
            setVectorParameter( name, value );
    }

    void MaterialInstance::clearParameter( hashed_string name )
    {
        ValueOverride* pOverride = findValueOverride( name );
        if ( pOverride == nullptr )
            return;
        const ScopedMaterialChange change( MaterialChangeKind::Parameter, this, getParentName(), name, [this, name]
        { return describeValue( MaterialChangeKind::Parameter, name ); } );
        VectorUtil::removeIf( _listValueOverride, [name]( const ValueOverride& valueOverride )
        { return valueOverride._name == name; } );
        _bRebuildAll = SW_TRUE; // 지운 칸의 바이트는 통째로 다시 지어야 부모 값이 된다
        markRenderDirty();
    }

    bool MaterialInstance::getParameter( hashed_string name, string& outValue ) const
    {
        const ValueOverride* pOverride = findValueOverride( name );
        if ( pOverride != nullptr )
        {
            outValue = pOverride->makeText();
            return true;
        }
        if ( _pParentMaterial != nullptr )
        {
            const MaterialProperty* pProp = _pParentMaterial->findProperty( name );
            if ( pProp != nullptr )
            {
                outValue = pProp->_value.empty() == false ? pProp->_value : pProp->_defaultValue;
                return true;
            }
        }
        return false;
    }

    string MaterialInstance::describeValue( MaterialChangeKind kind, hashed_string name ) const
    {
        string text;
        if ( kind == MaterialChangeKind::Permutation )
        {
            const pair<hashed_string, bool>* const pOverride = VectorUtil::findIf( _listKeywordOverride, [name]( const pair<hashed_string, bool>& entry )
            { return entry.first == name; } );
            const MaterialStaticSwitch* const      pSwitch   = _pParentMaterial->getPermutations().findSwitch( name, false );
            const bool                             bParent   = pSwitch != nullptr && pSwitch->_bEnabled;
            return ( pOverride != nullptr ? pOverride->second : bParent ) ? "on" : "off";
        }
        if ( kind == MaterialChangeKind::Texture )
        {
            const TextureOverride* const pTexture = VectorUtil::findBy<&TextureOverride::_name>( _listTextureOverride, name );
            if ( pTexture != nullptr && pTexture->_assetPath.empty() == false )
                return pTexture->_assetPath;
        }
        (void)getParameter( name, text ); // 없는 이름(다른 변형이 쓰는 칸)이면 빈 글이다
        return text;
    }

    bool MaterialInstance::isKeywordEnabled( string_view keyword ) const
    {
        return MaterialPermutation::hasDefineName( getCachedShaderDefines(), keyword );
    }

    bool MaterialInstance::isDrawnByPass( const MaterialPassFilter& filter ) const
    {
        return filter.shouldDraw( &getCachedShaderDefines() );
    }

    const vector<string>& MaterialInstance::getCachedShaderDefines() const
    {
        refreshCachedDefines();
        return _defineCache._listDefine;
    }

    void MaterialInstance::refreshCachedDefines() const
    {
        // 부모 해시만 보면 부모를 다시 읽어 덮은 칸의 뜻(스위치 키워드 이름 · 키워드 칸 선언)만 바뀐 경우를 놓친다 — 읽기 세대도 함께 본다.
        const uint64 currentParentHash           = _pParentMaterial != nullptr ? _pParentMaterial->getPermutationHash() : 0;
        const uint32 currentParentLoadGeneration = _pParentMaterial != nullptr ? _pParentMaterial->getLoadGeneration() : 0;
        if ( _parentPermutationHash != currentParentHash || _parentLoadGeneration != currentParentLoadGeneration )
        {
            _parentPermutationHash = currentParentHash;
            _parentLoadGeneration  = currentParentLoadGeneration;
            _defineCache._bDirty   = true; // 부모가 바뀐 것은 부모가 이미 변경으로 적었다
        }

        _defineCache.refresh( [this]( vector<string>& outListDefine ) -> uint64
        {
            if ( _pParentMaterial == nullptr )
            {
                outListDefine.clear();
                Hasher defineHasher;
                defineHasher.addEach( outListDefine, TextCase::Exact );
                return defineHasher.finish();
            }
            // 부모와 같은 정의 함수 · 해시 규칙이다 — 렌더 상태 · 그리기 순서는 부모의 것이라 다른 렌더 상태의 부모가 한 배치로 합쳐지지 않는다.
            Material::computeShaderDefines( _pParentMaterial->getDesc(), _pParentMaterial->getProperties(), makePermutations(), _pParentMaterial->getQualityLevel(),
                                            _pParentMaterial->getMaxShaderLOD(), outListDefine );
            return _pParentMaterial->computePermutationHash( outListDefine );
        } );
    }

    uint64 MaterialInstance::getPermutationHash() const
    {
        refreshCachedDefines();
        return _defineCache._hash;
    }

    uint64 MaterialInstance::getPreviousPermutationHash() const
    {
        refreshCachedDefines();
        return _defineCache._previousHash;
    }

    bool MaterialInstance::isParameterOverridden( hashed_string name ) const
    {
        if ( VectorUtil::containsBy<&ValueOverride::_name>( _listValueOverride, name ) )
            return true;
        const bool bTextureSet = ContainerUtil::containsIf( _listTextureOverride, [&name]( const TextureOverride& texture )
        { return texture._name == name && texture._assetPath.empty() == false; } );
        return bTextureSet || ContainerUtil::containsIf( _listKeywordOverride, [&name]( const pair<hashed_string, bool>& entry )
        { return entry.first == name; } );
    }

} // namespace sw
