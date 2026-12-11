#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Character/Socket/SocketSetComponent.h"
#include "Engine/Content/AssetID.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Object/GameObject/Subsystem/SceneSpatialGridSubsystem.h"
#include "Engine/Presentation/InstanceHighlight.h"
#include "Engine/Visual/Component/MeshComponent.h"

#include "Game/Framework/Runtime/Base/Event/GameEventUtil.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/IInteractionAuthority.h"

namespace sw
{
    InteractableComponent::InteractableComponent()
        : _bEnabled{ SW_TRUE }
        , _pOverrideDef{}
        , _pCatalog{}
        , _pDef{ nullptr }
        , _catalogReload{}
        , _appliedHighlight{}
        , _completed{}
        , _completedCount{ 0 }
        , _bHighlightRequested{ SW_FALSE }
        , _bHasOverride{ SW_FALSE }
        , _arrSpatialEntry{}
    {
    }

    namespace
    {
        // 3D 는 XZ(위 = Y), 2D 는 XY 다(Z 는 그리기 순서). 평면에 내린 거리는 그 공간의 거리보다 길지 않아 반 크기 = 도달 거리 상자가 닿는 하는 쪽을 빠뜨리지 않는다.
        const SpatialGridLayerDesc kSpatialLayer3D{ "Interactable3D", WorldPlane::XZ, InteractableComponent::kMinInteractorCountForGrid };
        const SpatialGridLayerDesc kSpatialLayer2D{ "Interactable2D", WorldPlane::XY, InteractableComponent::kMinInteractorCountForGrid };
    } // namespace

    const SpatialGridLayerDesc& InteractableComponent::getSpatialLayer( InteractionSpace space )
    {
        return space == InteractionSpace::Space2D ? kSpatialLayer2D : kSpatialLayer3D;
    }

    float32 InteractableComponent::getSpatialExtent() const
    {
        const InteractionDef* pDef = getDefinition();
        return pDef != nullptr ? MathUtil::max( pDef->_maxDistance, 0.0f ) : 0.0f;
    }

    void InteractableComponent::syncSpatialExtent()
    {
        const GameObject*        pOwner   = getOwner();
        const GameObjectManager* pManager = pOwner != nullptr ? pOwner->getManager() : nullptr;
        if ( pManager == nullptr || _arrSpatialEntry[0].isValid() == false )
            return;
        // 테이블을 다시 읽은 틱(워커)에서도 불린다 — 색인은 게임 스레드에서만 고친다.
        pManager->executeOrDeferPostTickOnComponent( *this, []( InteractableComponent& component )
        {
            GameObjectManager* pTarget = component.getOwner() != nullptr ? component.getOwner()->getMutableManager() : nullptr;
            if ( pTarget == nullptr )
                return;
            SceneSpatialGridSubsystem& grid = pTarget->getSubsystem<SceneSpatialGridSubsystem>();
            for ( const SlotHandle entry : component._arrSpatialEntry )
            {
                if ( entry.isValid() )
                    grid.setExtent( entry, component.getSpatialExtent() );
            }
        } );
    }

    void InteractableComponent::resolveDefinition()
    {
        findDefinition();
        syncSpatialExtent();
    }

    void InteractableComponent::findDefinition()
    {
        if ( _bHasOverride == SW_TRUE )
        {
            _pDef = _pOverrideDef.get();
            return;
        }
        _pDef = nullptr;
        _pCatalog.reset();
        _catalogReload.markSeen();
        if ( _interactionID.empty() )
            return;
        if ( _catalogPath.empty() )
        {
            SW_LOG_ERROR_ID( "InteractableComponent.InteractionNoCatalogPath", "Interaction '%#' has no catalog path - set Catalog", _interactionID.c_str() );
            return;
        }
        _pCatalog = SharedAssetCache<InteractionCatalog>::acquire( _catalogPath ).snapshot();
        _pDef     = _pCatalog != nullptr ? _pCatalog->findInteraction( _interactionID.key() ) : nullptr;
        if ( _pDef == nullptr )
            SW_LOG_ERROR_ID( "InteractableComponent.InteractionNot", "Interaction '%#' is not in %#", _interactionID.c_str(), _catalogPath.c_str() );
    }

    void InteractableComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        // 위치가 없는 대상(씬 컴포넌트 없음)은 격자에 오르지 않는다 — 하는 쪽도 그런 대상은 고르지 않는다.
        const SceneComponent* pScene = getOwner() != nullptr ? getOwner()->getPrimarySceneComponent() : nullptr;
        if ( pScene == nullptr )
            return;
        SceneSpatialGridSubsystem& grid = manager.getSubsystem<SceneSpatialGridSubsystem>();
        _arrSpatialEntry[0]             = grid.add( kSpatialLayer3D, *this, *pScene, getSpatialExtent() );
        _arrSpatialEntry[1]             = grid.add( kSpatialLayer2D, *this, *pScene, getSpatialExtent() );
    }

    void InteractableComponent::onUnregister( GameObjectManager& manager )
    {
        SceneSpatialGridSubsystem& grid = manager.getSubsystem<SceneSpatialGridSubsystem>();
        for ( SlotHandle& entry : _arrSpatialEntry )
        {
            grid.remove( entry );
        }
        Component::onUnregister( manager );
    }

    void InteractableComponent::onPostLoad()
    {
        Component::onPostLoad();
        resolveDefinition();
    }

    void InteractableComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( _pDef == nullptr )
            resolveDefinition();
    }

    void InteractableComponent::onPropertyChanged( hashed_string propertyName )
    {
        Component::onPropertyChanged( propertyName );
        resolveDefinition();
    }

    void InteractableComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        // 상호작용 테이블 파일이 바뀌었으므로 새 테이블에서 정의를 다시 찾는다. 진행 중인 세션은 옛 테이블을 쥐고 있어(`shareDefinition`) 끝까지 옛 정의를 읽는다.
        if ( _bHasOverride == SW_FALSE && _catalogReload.isStale() )
            resolveDefinition();
        if ( _cooldownRemaining > 0.0f )
            _cooldownRemaining = MathUtil::max( 0.0f, _cooldownRemaining - context.getDeltaTime().count() );
        applyHighlightToMeshes();
    }

    void InteractableComponent::applyHighlightToMeshes()
    {
        const InstanceHighlightStyle style = getHighlightRequest();
        const InteractionDef*        pDef  = getDefinition();
        const float3                 color = pDef != nullptr ? pDef->_highlightColor.toLinearRGB() : float3{}; // 외곽선은 톤맵 앞 장면 색에 그린다
        const InstanceHighlight      applied{ style, color };
        // 강조가 없었고 지금도 없으면 할 일이 없다. 강조하는 동안은 매번 옮긴다 — 외형 조립이 뒤늦게 붙인 메시도 받고, 같은 값은 메시가 거른다(`MeshComponent::setHighlight`).
        if ( applied == InstanceHighlight{} && _appliedHighlight == InstanceHighlight{} )
            return;
        GameObject* pOwner = getOwner();
        if ( pOwner == nullptr )
            return;
        _appliedHighlight = applied;
        pOwner->forEachComponentOfType<MeshComponent>( [style, &color]( MeshComponent* pMesh )
        { pMesh->setHighlight( style, color ); } );
    }

    void InteractableComponent::setDefinition( const InteractionDef& def )
    {
        _pOverrideDef = make_shared<const InteractionDef>( def ); // 진행 중인 세션은 앞 정의를 나눠 쥔 채 끝까지 읽는다
        _bHasOverride = SW_TRUE;
        _pDef         = _pOverrideDef.get();
        syncSpatialExtent();
    }

    shared_ptr<const InteractionDef> InteractableComponent::shareDefinition() const
    {
        // 세션이 나눠 쥔다 — 대상이 진행 중에 사라져도 끝(취소 효과 · 시작 효과 지우기)까지 읽는다.
        if ( _bHasOverride == SW_TRUE )
            return _pOverrideDef;
        return shared_ptr<const InteractionDef>{ _pCatalog, _pDef };
    }

    const InteractionDef* InteractableComponent::getDefinition() const
    {
        return _bHasOverride == SW_TRUE ? _pOverrideDef.get() : _pDef;
    }

    optional<float32> InteractableComponent::findHeldMaxDistance() const
    {
        const InteractionDef* const pDef = getDefinition();
        if ( pDef == nullptr )
            return nullopt;
        return pDef->_maxDistance;
    }

    void InteractableComponent::setInteractionID( const hashed_string& id )
    {
        _interactionID = CatalogKey<InteractionDef>( id );
        resolveDefinition();
    }

    void InteractableComponent::setCatalogPath( string_view path )
    {
        _catalogPath = path;
        resolveDefinition();
    }

    InteractionBlockReason InteractableComponent::findBlockReason( const GameObject& interactor ) const
    {
        const InteractionDef* pDef = getDefinition();
        if ( pDef == nullptr )
            return InteractionBlockReason::NoDefinition;
        if ( _bEnabled == false )
            return InteractionBlockReason::Disabled;
        if ( _cooldownRemaining > 0.0f )
            return InteractionBlockReason::Cooldown;
        if ( interactor.getTags().hasAllTags( pDef->_requiredTags ) == false )
            return InteractionBlockReason::MissingRequiredTag;
        if ( pDef->allowsInteractor( interactor.getTags() ) == false )
            return InteractionBlockReason::ForbiddenTag; // 필수는 맞았으니 금지 태그다(판정은 allowsInteractor 하나 — 사유만 나눈다)
        return InteractionBlockReason::None;
    }

    bool InteractableComponent::computeAlignmentPoint( float3& outPosition, float32& outYaw ) const
    {
        const GameObject*     pOwner = getOwner();
        const SceneComponent* pScene = pOwner != nullptr ? pOwner->getPrimarySceneComponent() : nullptr;
        if ( pScene == nullptr )
        {
            outPosition = float3{};
            outYaw      = 0.0f;
            return false;
        }
        // 정의의 마커를 이 오브젝트의 소켓과 마커 테이블에서 찾는다. 마커의 +Z 가 하는 쪽이 볼 방향이다. 없으면 오브젝트의 원점과 앞 방향을 쓴다.
        const InteractionDef* pDef  = getDefinition();
        float4x4              world = pScene->getWorldMatrix();
        const bool            bMarker =
            pDef != nullptr && pDef->_alignmentMarker.empty() == false && SocketSetComponent::findSocketWorldTransform( *pOwner, pDef->_alignmentMarker, world );
        if ( bMarker == false )
            world = pScene->getWorldMatrix();
        outPosition          = world.getTranslation();
        const float3 forward = float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, world );
        outYaw               = MathUtil::atan2( forward._x, forward._z );
        return bMarker;
    }

    InstanceHighlightStyle InteractableComponent::getHighlightRequest() const
    {
        const InteractionDef* pDef = getDefinition();
        if ( pDef == nullptr || _bHighlightRequested.load( std::memory_order_relaxed ) == SW_FALSE )
            return InstanceHighlightStyle::None;
        return pDef->_highlight;
    }

    InteractableComponent* InteractableComponent::findOnOwner( const Component& component )
    {
        const GameObject* pOwner = component.getOwner();
        return pOwner != nullptr ? pOwner->getComponent<InteractableComponent>() : nullptr;
    }

    void InteractableComponent::completeInteraction( const GameObject& interactor )
    {
        const InteractionDef* pDef   = getDefinition();
        GameObject*           pOwner = getOwner();
        if ( pDef == nullptr || pOwner == nullptr )
            return;
        // 완료는 틱 뒤로 미뤄진다 — 그 사이 다른 하는 쪽이 먼저 끝냈으면(쿨다운이 섰다) · 대상이 꺼졌으면 다시 내지 않는다.
        // 쿨다운 0 인 대상은 같은 프레임의 두 완료가 둘 다 이 검사를 지나 보상이 둘이 된다 — 한 프레임에 한 번만 끝낸다(언리얼 SmartObject 의 Claim 과 같은 몫).
        const GameObjectManager* pManager    = pOwner->getManager();
        const uint64             updateCount = pManager != nullptr ? pManager->getUpdateCount() : 0;
        if ( findBlockReason( interactor ) != InteractionBlockReason::None || _completedUpdateCount == optional<uint64>{ updateCount } )
            return;
        _completedUpdateCount = updateCount;
        _cooldownRemaining    = pDef->_cooldownSeconds.toSecondsFloat32();
        _lastInteractor       = interactor.getHandle(); // 완료 수보다 먼저 — 수가 늘어난 것을 본 장치(채집 · 밀기 · 숨기)이 끝낸 쪽을 읽는다
        _completedCount.fetch_add( 1, std::memory_order_relaxed );
        InteractionCompletedEvent event;
        event._request._interactor        = interactor.getHandle();
        event._request._interactable      = pOwner->getHandle();
        event._request._interaction       = pDef->_id;
        IInteractionAuthority* pAuthority = game::findSubsystem<IInteractionAuthority>();
        if ( pAuthority != nullptr )
            pAuthority->notifyInteractionCompleted( event._request );
        GameEventUtil::send( event );
        _completed.broadcast( interactor );
    }
} // namespace sw
