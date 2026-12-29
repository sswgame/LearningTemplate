#include "pch.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"

#include "Core/Math/AABB.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Rendering/Graphics/Material/IMaterialChangeListener.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/Rendering/Graphics/Mesh/PrimitiveMeshBuilder.h"
#include "Engine/Rendering/Renderer/Interface/InstanceCustomData.h"
#include "Engine/Rendering/Visual/Component/MeshSectionComponent.h"
#include "Engine/Rendering/Visual/Component/OcclusionSilhouetteComponent.h"
#include "Engine/World/Object/Component/AnimatedValue.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"

namespace sw
{
    namespace
    {
        struct MeshComponentInternal
        {
            static constexpr string_view kMaterialPrefix = "material.";

            /** @brief 머티리얼 교체의 기록에 적을 글입니다(없으면 빈 글). 주소를 함께 적어 이름이 같은 머티리얼로 바꾼 것도 가른다. */
            static string describeMaterial( const Material* pMaterial, const MaterialInstance* pInstance )
            {
                StringBuilder<constant::buffer::kMax256> text;
                if ( pMaterial != nullptr )
                    text.appendFormat( "%# @%#", pMaterial->getName(), Fmt( reinterpret_cast<uint64>( pMaterial ), Format().hex() ) );
                if ( pInstance != nullptr )
                    text.appendFormat( "%#instance @%#", pMaterial != nullptr ? ", " : "", Fmt( reinterpret_cast<uint64>( pInstance ), Format().hex() ) );
                return text.toString();
            }
        };
    } // namespace

    MeshComponent::MeshComponent( GameObject& owner )
        : PrimitiveComponent{ owner }
        , _mesh{}
        , _meshLoad{}
        , _pMaterial{ nullptr }
        , _materialInstance{}
        , _proxyMesh{}
        , _pProxyMaterial{ nullptr }
        , _proxyInstance{}
        , _materialHandle{}
        , _requestedMaterialPath{}
        , _resolvedMeshID{}
        , _spriteFrame{}
        , _vertexAnimationPhase{ 0.0f }
        , _sortKey{ 0 }
        , _highlight{}
        , _appearance{ 1.0f }
        , _appearanceRate{ 0.0f }
        , _cameraFade{}
        , _bTeleportAppearPending{ false }
        , _lodIndex{ 0 }
        , _pPrimitiveRegistry{ nullptr }
        , _bVisible{ SW_TRUE }
        , _bFirstPersonView{ SW_FALSE }
        , _bHiddenFromMainView{ SW_FALSE }
        , _bCastHiddenShadow{ SW_TRUE }
        , _bAwaitingAppearance{ SW_FALSE }
        , _bSkinResultOptional{ SW_FALSE }
        , _bAppearOnTeleport{ SW_FALSE }
        , _bStatic{ SW_FALSE }
    {
        // 월드가 바뀌면 트랜스폼 칸의 프리미티브 번호로 렌더 더티가 찍힌다(`PrimitiveComponent::setPrimitiveIndex`). 훅은 받지 않는다.
        setWorldTransformNotify( false );
    }

    void MeshComponent::onBeginPlay()
    {
        PrimitiveComponent::onBeginPlay();
        resolveRenderAssets();
        // 플레이 뒤에 붙은 메시(외형 조립 · 장비)도 실루엣을 받는다. 실루엣이 아직 시작 전이면 그쪽 시작이 모든 메시에 건다.
        const OcclusionSilhouetteComponent* const pSilhouette = getOwner().getComponent<OcclusionSilhouetteComponent>();
        if ( pSilhouette != nullptr && pSilhouette->hasBegunPlay() )
            setSilhouette( pSilhouette->makeHighlight() );
    }

    void MeshComponent::resolveRenderAssets()
    {
        resolveRuntimeMesh();
        resolveMaterialAsset();
    }

    void MeshComponent::setMaterialPath( string_view path )
    {
        _materialPath = path;
        resolveRenderAssets();
    }

    void MeshComponent::resolveMaterialAsset()
    {
        const hashed_string path = getMaterialPath();
        if ( path == _requestedMaterialPath || engine::EngineScopeUtil::isEveryEngineSubsystemBound() == false )
            return;
        _requestedMaterialPath = path;
        // 새 머티리얼을 넘긴 뒤 옛 것을 놓는다(옮겨 받는 대입이 옛 값을 마지막에 반납한다).
        MaterialCache::Handle handle = engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<MaterialCache>().acquireForDraw( path.view() );
        setMaterial( handle.get() );
        _materialHandle = std::move( handle );
    }

    void MeshComponent::resolveRuntimeMesh()
    {
        // 구간 이름은 지정한 메시의 구간이다. 메시 id 가 비었으면 기본 도형에서 구간을 찾지 않고 실행 중 지정(`setMesh` — 스플라인 길 미리보기)이나
        // 나중에 적는 메시 id(구운 길)를 기다린다. 그동안은 그리지 않는다(기본 도형으로 대신 그리지 않는다).
        if ( _meshID.empty() && _sectionName.empty() == false )
        {
            if ( _mesh == nullptr )
                _meshLoad.reset();
            return;
        }
        const string_view   meshID = getEffectiveMeshID();
        const hashed_string hashedMeshID( meshID ); // 메시 컴포넌트마다 불리는 길이라 글 사본을 만들지 않는다
        const bool          bSameID          = _resolvedMeshID == hashedMeshID;
        const bool          bLoadedOrLoading = _mesh != nullptr || _meshLoad.isLoading();
        if ( bSameID && bLoadedOrLoading )
            return;
        _resolvedMeshID = hashedMeshID;
        // 공유되는 메시를 받는다(`.mesh` 경로는 메시 캐시, 그 밖은 내장 도형). 컴포넌트마다 제 메시를 만들면 배치가 그만큼 갈린다.
        if ( MeshAssetFormat::isMeshAssetPath( meshID ) == false )
        {
            _meshLoad.reset();
            _mesh = PrimitiveMeshBuilder::getOrCreatePrimitive( meshID );
            onMeshAssigned();
            notifyMeshFollowers();
            return;
        }
        // 에셋은 워커에서 읽는다. 다 읽을 때까지 그리지 않고, 도착하면 `AssetArrival` 단계가 넣는다. 읽지 못한 에셋은 메시 없이 남는다(그리지 않는다) —
        // 캐시가 경로마다 한 번 경고하고, 핫 리로드 알림이 다시 해석한다.
        // 그리기만 한다 — CPU 정점을 읽는 쪽(내비 · 에디터 픽킹)은 자기가 `Keep` 으로 요청한다. 스킨 · 모프 메시는 저절로 쥔다.
        _meshLoad = MeshCache::request( meshID, MeshCPUAccess::ReleaseAfterUpload );
        if ( _meshLoad.isLoading() == false )
        {
            applyMeshLoad();
            return;
        }
        _mesh = nullptr;
        onMeshAssigned();
        notifyMeshFollowers();
        if ( _pPrimitiveRegistry != nullptr )
            _pPrimitiveRegistry->addAssetWaiter( this, &MeshComponent::updateLoadCompletion );
    }

    bool MeshComponent::updateLoadCompletion( Component& component, GameSeconds deltaTime )
    {
        // 이 함수를 거는 것은 메시 컴포넌트 자신뿐이다(`addAssetWaiter( this, &MeshComponent::updateLoadCompletion )`).
        MeshComponent& self = static_cast<MeshComponent&>( component );
        if ( self._bTeleportAppearPending.exchange( false, std::memory_order_acq_rel ) )
            self.beginFadeIn();
        if ( self._meshLoad.isLoading() )
            return true;
        if ( self._meshLoad.isValid() )
        {
            self.applyMeshLoad();
            // 도착한 메시로 렌더 에셋을 다시 푼다 — 파생 타입(스켈레탈)이 스킨 사본을 이때 만든다. 메시 id 는 그대로라 메시를 다시 요청하지 않는다.
            // 실패한 로드는 다시 풀지 않는다 — 메시가 없으면 다시 요청하므로 프레임마다 디스크를 읽게 된다(다음 해석 · 핫 리로드가 다시 시도한다).
            if ( self._mesh != nullptr )
            {
                self.resolveRenderAssets();
                // 로드 뒤에 나타나는 메시는 한 프레임에 튀지 않고 서서히 나타난다(디더 등장). 준비가 더 필요하면(캐릭터의 애니메이션) 그때까지 숨는다.
                self.holdFadeUntilReady();
            }
            if ( self._meshLoad.isLoading() )
                return true;
        }
        return self.advanceFade( deltaTime );
    }

    uint64 MeshComponent::getMotionHistoryKey() const
    {
        const uint16 serial = static_cast<uint16>( getTeleportSerial() + getOriginShiftSerial() ); // 원점 이동도 지난 행렬을 잇지 않는다(다른 좌표다)
        return ( getComponentID() << 16 ) | static_cast<uint64>( serial );                         // 차례는 감겨도 된다 — 열쇠는 지난 한 프레임과만 견준다
    }

    void MeshComponent::onTeleported( TeleportType type )
    {
        PrimitiveComponent::onTeleported( type );
        // 화면 속도의 기록을 버린다 — 순간이동 차례가 올라 열쇠가 바뀌어 렌더 쪽이 지난 행렬을 찾지 못한다. 트랜스폼만 바뀐 프레임은 후보를 다시 채우지 않으므로 렌더 상태 더티로 열쇠를 다시 읽게 한다.
        markRenderStateDirty();
        // 원점 이동은 나타난 것이 아니다 — 넓은 월드를 걷는 것만으로 모습이 다시 피어나면 안 된다.
        const bool bAppearDisabled = _bAppearOnTeleport == SW_FALSE || _pPrimitiveRegistry == nullptr;
        if ( type == TeleportType::WorldOriginShift || bAppearDisabled )
            return;
        // 틱 중(워커)에도 불린다 — 표시만 하고(원자값) 등장은 씬 프레임의 도착 단계가 시작한다. 거는 것은 레지스트리가 잠근다.
        _bTeleportAppearPending.store( true, std::memory_order_release );
        _pPrimitiveRegistry->addAssetWaiter( this, &MeshComponent::updateLoadCompletion );
    }

    void MeshComponent::beginFadeIn()
    {
        _bAwaitingAppearance = SW_FALSE;
        startFadeRamp( 1.0f );
    }

    void MeshComponent::beginFadeOut()
    {
        _bAwaitingAppearance = SW_FALSE;
        startFadeRamp( -1.0f );
    }

    void MeshComponent::holdFadeUntilReady()
    {
        _appearance          = 0.0f;
        _appearanceRate      = 0.0f;
        _bAwaitingAppearance = SW_TRUE;
        markRenderStateDirty();
        if ( _pPrimitiveRegistry != nullptr )
            _pPrimitiveRegistry->addAssetWaiter( this, &MeshComponent::updateLoadCompletion );
    }

    void MeshComponent::startFadeRamp( float32 direction )
    {
        // 시간이 0 이면 바로 끝 값이다(등장을 끈 물체, 데이터 `_appear`). 플레이 전 씬(에디터 편집 · 로드 중)도 그렇다. 씬 시간이 흐르지 않아(편집 모드는
        // 경과 0) 램프가 끝나지 않고 메시가 0 에 머문다(유니티 편집 모드 · 언리얼 에디터 월드도 등장 페이드를 하지 않는다).
        const GameObjectManager* const pManager = findManager(); // 읽기다 — 틱(보이기 바꾸기)에서 불린다
        const bool                     bPlaying = pManager != nullptr && pManager->hasBegunPlay();
        if ( _appear <= Duration::zero() || bPlaying == false )
        {
            _appearance     = direction > 0.0f ? 1.0f : 0.0f;
            _appearanceRate = 0.0f;
            markRenderStateDirty();
            return;
        }
        if ( direction > 0.0f && _appearance >= 1.0f )
            _appearance = 0.0f; // 다 보이던 것을 다시 나타나게 한다(텔레포트)
        _appearanceRate = direction / _appear.toSecondsFloat32();
        markRenderStateDirty();
        if ( _pPrimitiveRegistry != nullptr )
            _pPrimitiveRegistry->addAssetWaiter( this, &MeshComponent::updateLoadCompletion );
    }

    bool MeshComponent::advanceFade( GameSeconds deltaTime )
    {
        if ( _bAwaitingAppearance == SW_TRUE )
        {
            if ( pollReadyToAppear() == false )
                return true;
            beginFadeIn();
        }
        if ( _appearanceRate == 0.0f )
            return false;
        markRenderStateDirty();
        return stepFadeRamp( _appearance, _appearanceRate, deltaTime.count() );
    }

    bool MeshComponent::stepFadeRamp( float32& inoutAppearance, float32& inoutRate, float32 deltaSeconds )
    {
        if ( inoutRate == 0.0f )
            return false;
        inoutAppearance = MathUtil::clamp( inoutAppearance + inoutRate * deltaSeconds, 0.0f, 1.0f );
        // 끝은 램프 방향의 끝 값이다. 방향 없이 "0 이하 또는 1 이상" 으로 보면 0 에서 오르기 시작한 램프가 시간 0 인 걸음(텔레포트 직후 · 멈춘 프레임)에서
        // 바로 끝나 등장 비율 0 으로 굳었다 — 플레이어 몸이 그림자만 남고 보이지 않았다.
        const bool bRampDone = inoutRate > 0.0f ? inoutAppearance >= 1.0f : inoutAppearance <= 0.0f;
        if ( bRampDone )
            inoutRate = 0.0f;
        return bRampDone == false;
    }

    void MeshComponent::applyMeshLoad()
    {
        _mesh = _meshLoad.get();
        _meshLoad.reset();
        onMeshAssigned();
        notifyMeshFollowers();
    }

    void MeshComponent::onMeshAssigned()
    {
        validateSectionName();
        _lodIndex            = 0;
        _bSkinResultOptional = SW_FALSE; // 단계 판정이 새 메시로 다시 적을 때까지 꼭 그리는 칸이다
        const bool bHasLODs  = _mesh != nullptr && _mesh->getLODCount() > 1;
        if ( _pPrimitiveRegistry != nullptr )
        {
            if ( bHasLODs )
                _pPrimitiveRegistry->addLODPrimitive( this );
            else
                _pPrimitiveRegistry->removeLODPrimitive( this );
        }
        markRenderStateDirty();
    }

    void MeshComponent::setLODIndex( uint32 lodIndex )
    {
        const uint32 lastIndex = _mesh != nullptr ? _mesh->getLODCount() - 1 : 0u;
        const uint8  clamped   = static_cast<uint8>( MathUtil::min( lodIndex, lastIndex ) );
        if ( _lodIndex == clamped )
            return;
        _lodIndex = clamped;
        markRenderStateDirty();
        // 구간 컴포넌트는 주 메시와 같은 단계를 그린다 — 스킨 결과는 칸마다 고른 단계 하나만 변형하므로 단계가 갈리면 구간이 변형되지 않은 정점을 읽는다.
        // 단계는 구간이 따르는 주 메시(`findSourceMeshComponent`)만 건넨다. 오너의 다른 메시 컴포넌트까지 건네면 LOD 목록에 든 차례(비동기 로드 도착 순)로 이긴 쪽이 갈린다.
        const GameObject& owner = getOwner();
        if ( castTo<MeshSectionComponent>( this ) != nullptr )
            return;
        owner.forEachComponentOfType<MeshSectionComponent>( [this, clamped]( MeshSectionComponent* pSection )
        {
            if ( pSection->findSourceMeshComponent() == this )
                pSection->setLODIndex( clamped );
        } );
    }

    void MeshComponent::setSectionName( const hashed_string& sectionName )
    {
        _sectionName = sectionName;
        validateSectionName();
        markRenderStateDirty();
    }

    bool MeshComponent::tryGetDrawSection( uint32& outFirstIndex, uint32& outIndexCount ) const
    {
        outFirstIndex         = 0;
        outIndexCount         = 0;
        const size_t lodCount = _mesh != nullptr ? _mesh->getLODs().size() : 0u;
        const size_t lodSlot  = MathUtil::min( static_cast<size_t>( _lodIndex ), lodCount ); // 메시가 제자리에서 다시 읽혀 단계가 줄었으면 가장 낮은 단계를 그린다
        if ( _sectionName.empty() )
        {
            // 스킨드 메시의 GPU 스키닝(모프 풀의 스킨 구간)은 LOD 0 뒤의 낮은 단계 정점까지 변형하므로(`GPUDeformPool::rebuildSkinSources`) 같은 범위로 그린다.
            if ( lodSlot > 0 )
            {
                const MeshLOD& lod = _mesh->getLODs()[lodSlot - 1];
                outFirstIndex      = lod._firstIndex;
                outIndexCount      = lod._indexCount;
            }
            return true;
        }
        const optional<uint32> sectionIndex = ( _mesh != nullptr ) ? _mesh->findSectionIndex( _sectionName ) : nullopt;
        if ( sectionIndex.has_value() == false )
            return false;
        // 낮은 단계면 그 단계의 구간 범위(`Mesh::setLODs` 가 구간마다 범위를 받았다).
        // 렌더 수집 워커가 부르므로 범위가 없으면(어긋난 메시) 그리지 않는다.
        const MeshSection&         section = _mesh->getSections()[*sectionIndex];
        const MeshLODSectionRange* pLower  = lodSlot > 0 ? _mesh->getLODs()[lodSlot - 1].findSectionRange( *sectionIndex ) : nullptr;
        if ( lodSlot > 0 && pLower == nullptr )
            return false;
        outFirstIndex = pLower != nullptr ? pLower->_firstIndex : section._firstIndex;
        outIndexCount = pLower != nullptr ? pLower->_indexCount : section._indexCount;
        return outIndexCount > 0; // 빈 구간(조립이 덮인 삼각형을 모두 뺐다)은 그리지 않는다 — (0, 0) 은 "메시 전체" 라 넘기면 안 된다
    }

    void MeshComponent::validateSectionName() const
    {
        const bool bResolvable = _sectionName.empty() || _mesh == nullptr || _mesh->findSectionIndex( _sectionName ).has_value();
        if ( bResolvable )
            return;
        SW_LOG_ERROR_ID( "MeshComponent.MeshNoSectionComponent", "Mesh '%#' has no section '%#' - the component draws nothing", _meshID.c_str(), _sectionName.c_str() );
    }

    void MeshComponent::setFirstPersonView( bool bFirstPerson )
    {
        const uint8 firstPersonFlag = bFirstPerson ? SW_TRUE : SW_FALSE;
        if ( _bFirstPersonView == firstPersonFlag )
            return;
        _bFirstPersonView = firstPersonFlag;
        markRenderStateDirty();
    }

    void MeshComponent::setFirstPersonViewOnObject( const GameObject& owner, bool bFirstPerson )
    {
        owner.forEachComponentOfType<MeshComponent>( [bFirstPerson]( MeshComponent* pMeshComponent )
        { pMeshComponent->setFirstPersonView( bFirstPerson ); } );
        GameObjectEvents::broadcast( owner, &GameObjectEvents::_firstPersonViewChanged, bFirstPerson );
    }

    void MeshComponent::setHiddenFromMainView( bool bHidden, bool bCastHiddenShadow )
    {
        const uint8 hiddenFlag = bHidden ? SW_TRUE : SW_FALSE;
        const uint8 shadowFlag = bCastHiddenShadow ? SW_TRUE : SW_FALSE;
        if ( _bHiddenFromMainView == hiddenFlag && _bCastHiddenShadow == shadowFlag )
            return;
        _bHiddenFromMainView = hiddenFlag;
        _bCastHiddenShadow   = shadowFlag;
        markRenderStateDirty();
    }

    bool MeshComponent::isVisibleInCurrentPerson() const
    {
        const optional<uint32> sectionIndex = ( _mesh != nullptr && _sectionName.empty() == false ) ? _mesh->findSectionIndex( _sectionName ) : nullopt;
        if ( sectionIndex.has_value() == false )
            return true;
        return _mesh->getSections()[*sectionIndex]._personVisibility != MeshViewVisibility::FirstPersonOnly || _bFirstPersonView == SW_TRUE;
    }

    bool MeshComponent::isHiddenFromMainView() const
    {
        if ( _bHiddenFromMainView == SW_TRUE )
            return true;
        const bool bNoSection = _mesh == nullptr || _sectionName.empty();
        if ( _bFirstPersonView == SW_FALSE || bNoSection )
            return false;
        const optional<uint32> sectionIndex = _mesh->findSectionIndex( _sectionName );
        return sectionIndex.has_value() && _mesh->getSections()[*sectionIndex]._personVisibility == MeshViewVisibility::ThirdPersonOnly;
    }

    void MeshComponent::notifyMeshFollowers()
    {
        const GameObject& owner = getOwner();
        // 구간 컴포넌트는 이 오브젝트의 주 메시 컴포넌트의 메시 객체를 그린다(MeshSectionComponent::resolveRenderAssets) — 메시가 바뀌면 다시 따라간다.
        owner.forEachComponentOfType<MeshSectionComponent>( [this]( MeshSectionComponent* pSection )
        {
            if ( pSection != this )
                pSection->followSourceMesh();
        } );
    }

    void MeshComponent::onRegister( GameObjectManager& manager )
    {
        PrimitiveComponent::onRegister( manager );
        _pPrimitiveRegistry = &manager.getPrimitiveRegistry();
        _pPrimitiveRegistry->add( this );
        // 등록 전에 받은 메시가 LOD 를 가졌으면 이제부터 LOD 고르기가 본다.
        if ( _mesh != nullptr && _mesh->getLODCount() > 1 )
            _pPrimitiveRegistry->addLODPrimitive( this );
        // 등록 전에 요청한 메시 로드가 아직 끝나지 않았으면 이제부터 씬 프레임이 기다린다. 등록 전에 시작한 등장 · 대기도 이제부터 씬 프레임이 진행한다.
        const bool bAppearancePending = _bAwaitingAppearance == SW_TRUE || _appearanceRate != 0.0f;
        if ( _meshLoad.isLoading() || bAppearancePending )
            _pPrimitiveRegistry->addAssetWaiter( this, &MeshComponent::updateLoadCompletion );
        // 픽셀 퍼펙트 카메라가 이미 정한 스냅 단위를 이어받는다(정한 뒤에 생긴 스프라이트도 격자에 붙는다).
        setPixelSnapUnit( manager.getCameraRegistry().getPixelSnapUnit() );
    }

    void MeshComponent::onUnregister( GameObjectManager& manager )
    {
        manager.getPrimitiveRegistry().remove( this );
        _pPrimitiveRegistry = nullptr;
        if ( _materialHandle.get() != nullptr )
            _pMaterial = nullptr;
        _materialHandle.reset();
        _requestedMaterialPath = hashed_string{};
        PrimitiveComponent::onUnregister( manager );
    }

    void MeshComponent::markRenderStateDirty()
    {
        if ( _pPrimitiveRegistry != nullptr )
            _pPrimitiveRegistry->markDirty( this );
    }

    void MeshComponent::markMeshGeometryDirty()
    {
        markRenderStateDirty();
        const GameObject& owner = getOwner();
        owner.forEachComponentOfType<MeshSectionComponent>( []( MeshSectionComponent* pSection )
        { pSection->markRenderStateDirty(); } );
    }

    void MeshComponent::onPropertyChanged( PropertyName propertyName )
    {
        // 트랜스폼 PROPERTY 는 여기서 markTransformDirty 로 이어지고, 그 결과 월드 행렬이 다시
        // 계산될 때 트랜스폼 칸의 프리미티브 번호로 렌더 더티가 찍힌다. 그래서 여기서는 렌더 관련
        // PROPERTY 만 보면 된다. 어느 쪽이든 빠지는 경로가 없다.
        PrimitiveComponent::onPropertyChanged( propertyName );
        if ( propertyName == SW_PROPERTY_NAME( MeshComponent, _materialPath ) || propertyName == SW_PROPERTY_NAME( MeshComponent, _meshID ) )
            resolveRenderAssets();
        if ( propertyName == SW_PROPERTY_NAME( MeshComponent, _sectionName ) )
            validateSectionName();
        if ( propertyName == SW_PROPERTY_NAME( MeshComponent, _bStatic ) && _pPrimitiveRegistry != nullptr )
            _pPrimitiveRegistry->markSetDirty(); // setStatic 과 같은 까닭
        markRenderStateDirty();
    }

    void MeshComponent::onOwnerActiveInHierarchyChanged()
    {
        // 부분 수집은 더티 칸의 포함 여부가 바뀐 것을 보고 전체 수집으로 넘어간다(`setVisible` 과 같은 길).
        markRenderStateDirty();
    }

    void MeshComponent::setMesh( shared_ptr<Mesh> mesh )
    {
        _mesh = std::move( mesh );
        _meshLoad.reset(); // 런타임 지정이 이긴다 — 읽던 에셋이 도착해도 덮지 않는다
        // 지금 id 의 메시로 삼는다 — 시작 · 로드 뒤 해석이 런타임 지정을 덮지 않고, id 가 바뀌면 그 id 의 것으로 바뀐다.
        _resolvedMeshID = hashed_string( getEffectiveMeshID() );
        onMeshAssigned();
        notifyMeshFollowers();
    }

    void MeshComponent::assignMeshWithoutFollowers( shared_ptr<Mesh> mesh )
    {
        if ( _mesh == mesh )
            return;
        _mesh = std::move( mesh );
        onMeshAssigned();
    }

    void MeshComponent::setMeshID( string_view meshID )
    {
        _meshID = meshID;
        resolveRuntimeMesh();
    }

    void MeshComponent::setMeshIDAndSection( string_view meshID, const hashed_string& sectionName )
    {
        _sectionName                  = sectionName;
        _meshID                       = meshID;
        const Mesh* const pBeforeMesh = _mesh.get();
        resolveRuntimeMesh();
        if ( _mesh.get() == pBeforeMesh )
            validateSectionName(); // 메시가 그대로면 해석이 일찍 돌아와 대조하지 않았다(바뀌었으면 `onMeshAssigned` 가 대조했다)
        markRenderStateDirty();
    }

    void MeshComponent::setMaterial( Material* pMaterial )
    {
        const ScopedMaterialChange change( MaterialChangeType::Material, this, getOwner().getName().view(), hashed_string{}, [this]
        { return MeshComponentInternal::describeMaterial( _pMaterial, _materialInstance.get() ); } );
        _pMaterial = pMaterial;
        markRenderStateDirty();
    }

    void MeshComponent::setMaterialInstance( shared_ptr<MaterialInstance> instance )
    {
        if ( _materialInstance == instance )
            return; // 같은 인스턴스다 — 뷰는 무엇을 걸었는지 따로 적지 않고 프레임마다 다시 걸어도 된다
        const ScopedMaterialChange change( MaterialChangeType::Material, this, getOwner().getName().view(), hashed_string{}, [this]
        { return MeshComponentInternal::describeMaterial( _pMaterial, _materialInstance.get() ); } );
        _materialInstance = std::move( instance );
        markRenderStateDirty();
    }

    void MeshComponent::setDrawProxy( shared_ptr<Mesh> mesh, Material* pMaterial, shared_ptr<MaterialInstance> instance )
    {
        if ( _proxyMesh == mesh && _proxyInstance == instance )
            return;
        _proxyMesh      = std::move( mesh );
        _pProxyMaterial = pMaterial;
        _proxyInstance  = std::move( instance );
        markRenderStateDirty();
    }

    MaterialInstance* MeshComponent::getOrCreateMaterialInstance()
    {
        if ( _materialInstance == nullptr && _pMaterial != nullptr )
            setMaterialInstance( MaterialInstance::create( _pMaterial ) );
        return _materialInstance.get();
    }

    bool MeshComponent::readAnimatedValue( const string_view path, AnimatedValue& outValue ) const
    {
        if ( StringUtil::startsWith( path, MeshComponentInternal::kMaterialPrefix ) == false )
            return PrimitiveComponent::readAnimatedValue( path, outValue );
        if ( _pMaterial == nullptr )
            return false;
        const hashed_string name( path.substr( MeshComponentInternal::kMaterialPrefix.size() ) );
        float4              value{};
        bool                bOverridden = false;
        const uint32        count       = MaterialInstance::readFloatParameter( *_pMaterial, _materialInstance.get(), name, value, bOverridden );
        if ( count == 0 )
            return false;
        outValue = AnimatedValue::makeFromFloat4( value, count, bOverridden == false );
        return true;
    }

    bool MeshComponent::writeAnimatedValue( const string_view path, const AnimatedValue& value )
    {
        if ( StringUtil::startsWith( path, MeshComponentInternal::kMaterialPrefix ) == false )
            return PrimitiveComponent::writeAnimatedValue( path, value );
        MaterialInstance* pInstance = getOrCreateMaterialInstance();
        if ( pInstance == nullptr )
            return false;
        const hashed_string name( path.substr( MeshComponentInternal::kMaterialPrefix.size() ) );
        if ( value._bUnset )
        {
            pInstance->clearParameter( name );
            return true;
        }
        pInstance->writeFloatParameter( name, value.toFloat4(), value._channelCount );
        return true;
    }

    void MeshComponent::setSpriteFrame( const float4& uvRect, const float4& tint )
    {
        // 프레임 · 색을 바꾸는 쪽은 스냅 단위를 모른다 — 지금 값을 지킨다.
        InstanceSpriteFrame merged = _spriteFrame;
        merged._uvRect             = uvRect;
        merged._tint               = tint;
        if ( _spriteFrame == merged )
            return;
        _spriteFrame = merged;
        markRenderStateDirty();
    }

    void MeshComponent::setCustomData( uint32 index, const float4& value )
    {
        if ( index >= InstanceCustomData::kCount )
        {
            SW_LOG_ERROR_ID( "MeshComponent.CustomDataIndex", "Custom data index %# is out of range (%# slots)", index, InstanceCustomData::kCount );
            return;
        }
        float4& slot = index == 0u ? _customData0 : _customData1;
        if ( Memory::compare( &slot, &value, sizeof( float4 ) ) == 0 )
            return;
        slot = value;
        markRenderStateDirty();
    }

    InstanceCustomData MeshComponent::getInstanceCustomData() const
    {
        InstanceCustomData data{};
        data._values[0] = _customData0;
        data._values[1] = _customData1;
        return data;
    }

    void MeshComponent::setPixelSnapUnit( float32 unit )
    {
        InstanceSpriteFrame snapped = _spriteFrame;
        snapped._pixelSnap          = MathUtil::max( unit, 0.0f );
        if ( _spriteFrame == snapped )
            return;
        _spriteFrame = snapped;
        markRenderStateDirty();
    }

    void MeshComponent::setHighlight( InstanceHighlightStyle style, const float3& color, float32 opacity )
    {
        const InstanceHighlight highlight{ style, color, opacity };
        if ( _highlight == highlight )
            return;
        _highlight = highlight;
        markRenderStateDirty();
    }

    void MeshComponent::setCameraFade( const InstanceCameraFade& fade )
    {
        if ( _cameraFade == fade )
            return;
        _cameraFade = fade;
        markRenderStateDirty();
    }

    void MeshComponent::setCameraFadeOnObject( const GameObject& owner, const InstanceCameraFade& fade )
    {
        owner.forEachComponentOfType<MeshComponent>( [&fade]( MeshComponent* pMesh )
        { pMesh->setCameraFade( fade ); } );
    }

    void MeshComponent::setSilhouette( const InstanceHighlight& silhouette )
    {
        if ( _silhouette == silhouette )
            return;
        _silhouette = silhouette;
        markRenderStateDirty();
    }

    void MeshComponent::setRenderFlags( const PrimitiveRenderFlags& renderFlags )
    {
        if ( _renderFlags == renderFlags )
            return;
        _renderFlags = renderFlags;
        markRenderStateDirty(); // 정적 메시면 더티 칸이 정적 그림자 세대를 올려 그림자 캐시를 다시 그린다
    }

    void MeshComponent::setSortKey( uint32 sortKey )
    {
        if ( _sortKey == sortKey )
            return;
        _sortKey = sortKey;
        markRenderStateDirty();
    }

    void MeshComponent::setStatic( bool bStatic )
    {
        const uint8 value = bStatic ? SW_TRUE : SW_FALSE;
        if ( _bStatic == value )
            return;
        _bStatic = value;
        markRenderStateDirty();
        // 정적 집합이 바뀌었다 — 빌더가 정적 그림자 세대를 다시 잰다(움직이는 쪽으로 바뀐 메시는 더티 슬롯만으로는 보이지 않는다).
        if ( _pPrimitiveRegistry != nullptr )
            _pPrimitiveRegistry->markSetDirty();
    }

    bool MeshComponent::tryGetWorldBounds( float3& outCenter, float32& outRadius ) const
    {
        const float4x4 world = getWorldMatrix();
        outCenter            = float3::transform( getLocalBoundsCenter(), world ); // 구의 중심은 메시 상자 중심이다(`Mesh::getBoundingRadius`)
        outRadius            = getBoundsRadius() * world.getMaximumAxisLength();   // GPU 컬링(`GPUSceneBuilder`)과 같은 구
        return true;
    }

    bool MeshComponent::tryGetWorldBox( AABB& outBox ) const
    {
        const AABB local = ( _mesh != nullptr && _mesh->getVertexCount() > 0 ) ? AABB{
                                                                                     _mesh->getLocalBoundsMin(), _mesh->getLocalBoundsMax()
        }
                                                                               : AABB{ float3{ -0.5f, -0.5f, -0.5f }, float3{ 0.5f, 0.5f, 0.5f } };
        outBox           = local.transformedBy( getWorldMatrix() );
        return true;
    }

    bool MeshComponent::tryComputeVisibleBounds( const GameObjectManager& manager, AABB& outBounds )
    {
        outBounds = AABB::empty();
        for ( const MeshComponent* pMesh : manager.getPrimitiveRegistry().getAll() )
        {
            const bool bLive  = pMesh != nullptr && pMesh->isPendingDestroy() == false;
            const bool bShown = bLive && pMesh->isActiveInHierarchy() && pMesh->isVisible();
            if ( bShown == false )
                continue;
            AABB box;
            if ( pMesh->getRawMesh() != nullptr && pMesh->tryGetWorldBox( box ) ) // 메시가 없으면 단위 상자를 돌려준다
                outBounds = outBounds.unionWith( box );
        }
        return outBounds.isValid();
    }

    bool MeshComponent::tryComputeStreamingBounds( AABB& outBox ) const
    {
        shared_ptr<Mesh> mesh = _mesh;
        if ( mesh == nullptr && MeshAssetFormat::isMeshAssetPath( _meshID.path() ) )
            mesh = MeshCache::load( _meshID.path(), MeshCPUAccess::ReleaseAfterUpload );
        if ( mesh == nullptr || mesh->getVertexCount() == 0 )
            return false;
        outBox = AABB{ mesh->getLocalBoundsMin(), mesh->getLocalBoundsMax() }.transformedBy( getWorldMatrix() );
        return true;
    }

    float3 MeshComponent::getLocalBoundsCenter() const
    {
        return ( _mesh != nullptr ) ? _mesh->getLocalBoundsCenter() : float3{};
    }

    float32 MeshComponent::getBoundsRadius() const
    {
        // 메시가 아는 경계를 덮는다 — 적어 둔 값은 키우기만 한다(정점 애니메이션 · 셰이더 변형의 여유). 적어 둔 값(기본 단위 상자 0.866)
        // 만 쓰면 그보다 큰 도형(캡슐 끝 · 평면)이 보이는데도 컬링에 잘린다.
        const float32 meshRadius = ( _mesh != nullptr ) ? _mesh->getBoundingRadius() : 0.0f;
        return MathUtil::max( _boundsRadius, meshRadius );
    }

    void MeshComponent::setBoundsRadius( float32 radius )
    {
        _boundsRadius = radius;
        markRenderStateDirty();
    }

    void MeshComponent::setGPUSpinSeed( uint32 seed )
    {
        _gpuSpinSeed = seed;
        markRenderStateDirty();
    }

    void MeshComponent::setVertexAnimationPhase( float32 phaseSeconds )
    {
        if ( Memory::compare( &_vertexAnimationPhase, &phaseSeconds, sizeof( phaseSeconds ) ) == 0 )
            return;
        _vertexAnimationPhase = phaseSeconds;
        markRenderStateDirty();
    }

    void MeshComponent::setVisible( bool bVisible )
    {
        // 같은 값이면 렌더 상태를 다시 짓지 않는다. 뷰가 프레임마다 불러도 비용이 없게 해 호출부마다 가드를 두지 않는다.
        if ( isVisible() == bVisible )
            return;
        _bVisible = bVisible ? SW_TRUE : SW_FALSE;
        markRenderStateDirty();
    }

    void MeshComponent::setVisibleOnObject( const GameObject& owner, bool bVisible )
    {
        owner.forEachComponentOfType<MeshComponent>( [bVisible]( MeshComponent* pMesh )
        { pMesh->setVisible( bVisible ); } );
    }

} // namespace sw
