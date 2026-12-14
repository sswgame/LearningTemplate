#include "pch.h"

#include "Game/Framework/Runtime/Character/Camera/CameraManagerComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Animation/Scene/AnimationLODState.h"
#include "Engine/Animation/Scene/AnimationSubsystem.h"
#include "Engine/Input/InputSubsystem.h"
#include "Engine/Input/Map/GameInputView.h"
#include "Engine/Input/Map/InputMap.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Object/GameObject/Tick/TickContext.h"
#include "Engine/Scene/SceneSubsystem.h"
#include "Engine/Visual/MeshLODSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Camera/CameraPose.h"
#include "Game/Framework/Runtime/Character/Camera/CameraSystem.h"
#include "Game/Framework/Runtime/Character/Camera/CameraUserSettings.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"

namespace sw
{
    CameraManagerComponent::CameraManagerComponent()
        : _previousTarget{}
        , _pendingView{}
        , _pendingViewMulticast{}
        , _pendingViewID{ 0 }
        , _pendingViewSubscriptions{ SW_DELEGATE_METHOD( SubscriptionList<>::ReleaseFunction, &CameraManagerComponent::releasePendingView, this ) }
        , _blender{}
        , _impulseListener{}
        , _shakeSubscription{}
        , _pendingDeltaTime{ 0.0f }
        , _bResolvePending{ SW_FALSE }
        , _bPendingLODViewSet{ SW_FALSE }
    {
        setCanEverTick( true );
    }

    void CameraManagerComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        (void)CameraSystem::getOrCreate( manager );
    }

    void CameraManagerComponent::onUnregister( GameObjectManager& manager )
    {
        CameraSystem::releaseIfUnused( manager );
        Component::onUnregister( manager );
    }

    void CameraManagerComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        updateCamera( 0.0f );
        GameObject*        pOwner   = getOwner();
        GameObjectManager* pManager = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        if ( pManager != nullptr )
        {
            _shakeSubscription = pManager->getCameraRegistry().getShakeChannel().add(
                SW_DELEGATE_METHOD( CameraShakeRequestCallback, &CameraManagerComponent::onCameraShakeRequested, this ) );
        }
    }

    void CameraManagerComponent::onEndPlay()
    {
        _shakeSubscription.reset();
        clearPendingLODView(); // 사라진 매니저의 대기 뷰가 LOD 에 남아 그 시점을 계속 미리 보지 않게
        Component::onEndPlay();
    }

    void CameraManagerComponent::onCameraShakeRequested( const CameraShakeRequest& request )
    {
        _impulseListener.addRequest( request );
    }

    void CameraManagerComponent::onWorldOriginShifted( const float3& delta )
    {
        _blender.applyWorldOffset( delta );
        _impulseListener.applyWorldOffset( delta );
    }

    void CameraManagerComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const GameObject* const        pOwner   = getOwner();
        const GameObjectManager* const pManager = pOwner != nullptr ? pOwner->getManager() : nullptr;
        // 리플레이를 트는 동안은 실제 키로 시점을 돌리지 않는다(`ControlSystem::findLiveInput`).
        const InputSubsystem* pInput = _cycleAction.empty() == false && pManager != nullptr ? ControlSystem::findLiveInput( *pManager ) : nullptr;
        if ( pInput != nullptr && GameInputView( pInput->getInputMap(), game::findSubsystem<IInputCaptureQuery>() ).wasActionTriggered( _cycleAction ) )
            (void)cycleViewTarget( _cycleRole );
        updateCamera( context.getDeltaTime().count() );
    }

    void CameraManagerComponent::setViewTarget( const GameObjectHandle& target, const BlendCurveDef& blend )
    {
        if ( target == _viewTarget )
            return;
        // 블렌드가 없던 때 바꾸면 나가는 타깃 카메라를 블렌드 동안 계속 읽는다(움직이는 카메라에서 출발).
        _previousTarget = _blender.start( blend ) ? _viewTarget : GameObjectHandle{};
        _viewTarget     = target;
    }

    void CameraManagerComponent::blendFromPose( const CameraPose& from, const BlendCurveDef& blend )
    {
        _previousTarget = GameObjectHandle{};
        _blender.startFromPose( from, blend );
    }

    Subscription CameraManagerComponent::setPendingView( const CameraPendingView& view )
    {
        _pendingViewSubscriptions.detach( _pendingViewID ); // 앞 예고는 갈음됐다
        ++_pendingViewID;
        _pendingView = view;
        _pendingViewMulticast.broadcast( _pendingView );
        return _pendingViewSubscriptions.issue( _pendingViewID );
    }

    void CameraManagerComponent::releasePendingView( uint64 id )
    {
        if ( id != _pendingViewID || hasPendingView() == false )
            return;
        _pendingView = CameraPendingView{};
        _pendingViewMulticast.broadcast( _pendingView );
    }

    string CameraManagerComponent::describePendingCamera() const
    {
        const GameObject* const        pOwner   = getOwner();
        const GameObjectManager* const pManager = pOwner != nullptr && hasPendingView() ? pOwner->getManager() : nullptr;
        const GameObject* const        pPending = pManager != nullptr ? pManager->resolveGameObject( _pendingView._camera ) : nullptr;
        return pPending != nullptr ? string( pPending->getName().c_str() ) : string( "none" );
    }

    Subscription CameraManagerComponent::registerPendingViewListener( const OnCameraPendingViewDelegate& delegate )
    {
        return _pendingViewMulticast.add( delegate );
    }

    GameObjectHandle CameraManagerComponent::cycleViewTarget( CameraRole role )
    {
        const GameObject*        pOwner   = getOwner();
        const GameObjectManager* pManager = pOwner != nullptr ? pOwner->getManager() : nullptr;
        if ( pManager == nullptr )
            return _viewTarget;
        vector<CameraComponent*> listCamera;
        findCamerasByRole( *pManager, role, listCamera );
        vector<GameObjectHandle> listCandidate;
        for ( const CameraComponent* pCamera : listCamera )
        {
            if ( pCamera->getOwner() != pOwner )
                listCandidate.push_back( pCamera->getOwner()->getHandle() );
        }
        if ( listCandidate.empty() )
            return _viewTarget;
        size_t nextIndex = 0;
        for ( size_t index = 0; index < listCandidate.size(); ++index )
        {
            if ( listCandidate[index] == _viewTarget )
            {
                nextIndex = ( index + 1 ) % listCandidate.size();
                break;
            }
        }
        setViewTarget( listCandidate[nextIndex] );
        return _viewTarget;
    }

    void CameraManagerComponent::findCamerasByRole( const GameObjectManager& manager, CameraRole role, vector<CameraComponent*>& outListCamera )
    {
        for ( CameraComponent* pCamera : manager.getCameraRegistry().getAll() )
        {
            if ( CameraRegistry::isUsableCamera( pCamera ) && pCamera->getRole() == role )
                outListCamera.push_back( pCamera );
        }
    }

    CameraManagerComponent* CameraManagerComponent::findForPlayer( const GameObjectManager& manager, uint32 playerIndex )
    {
        for ( CameraComponent* pCamera : manager.getCameraRegistry().getAll() )
        {
            GameObject*             pOwner         = pCamera != nullptr ? pCamera->getOwner() : nullptr;
            CameraManagerComponent* pCameraManager = pOwner != nullptr ? pOwner->getComponent<CameraManagerComponent>() : nullptr;
            if ( pCameraManager != nullptr && pCameraManager->getLocalPlayerIndex() == playerIndex )
                return pCameraManager;
        }
        return nullptr;
    }

    bool CameraManagerComponent::isViewTarget( const GameObjectManager& manager, const GameObjectHandle& object )
    {
        for ( const CameraManagerComponent* pCameraManager : manager.getComponentRegistry().getAll<CameraManagerComponent>() )
        {
            const bool bAlive = pCameraManager != nullptr && pCameraManager->isPendingDestroy() == false;
            if ( bAlive && pCameraManager->getViewTarget() == object )
                return true;
        }
        return false;
    }

    void CameraManagerComponent::updateCamera( float32 deltaTime )
    {
        _pendingDeltaTime += MathUtil::max( 0.0f, deltaTime );
        const GameObject*        pOwner   = getOwner();
        const GameObjectManager* pManager = pOwner != nullptr ? pOwner->getManager() : nullptr;
        if ( pManager != nullptr && pManager->isStructuralMutationFrozen() )
        {
            _bResolvePending = true; // 카메라 시스템이 늦은 틱 뒤에 디렉터 다음으로 푼다
            return;
        }
        resolveCamera();
    }

    void CameraManagerComponent::resolvePendingCamera()
    {
        if ( _bResolvePending )
            resolveCamera();
    }

    CameraComponent* CameraManagerComponent::findTargetCamera( const GameObjectHandle& target ) const
    {
        const GameObject*        pOwner   = getOwner();
        const GameObjectManager* pManager = pOwner != nullptr ? pOwner->getManager() : nullptr;
        const GameObject*        pObject  = pManager != nullptr ? pManager->resolveGameObject( target ) : nullptr;
        if ( pObject == nullptr || pObject == pOwner )
            return nullptr;
        return pObject->getComponent<CameraComponent>();
    }

    void CameraManagerComponent::resolveCamera()
    {
        const float32    deltaTime = _pendingDeltaTime;
        GameObject*      pOwner    = getOwner();
        CameraComponent* pCamera   = pOwner != nullptr ? pOwner->getComponent<CameraComponent>() : nullptr;
        _pendingDeltaTime          = 0.0f;
        _bResolvePending           = false;
        if ( pCamera == nullptr )
            return;
        CameraComponent* pTargetCamera = findTargetCamera( _viewTarget );
        // 타깃이 없으면 지금 화면을 지킨다(타깃이 사라진 프레임에 원점으로 튀지 않게).
        CameraPose incoming = _blender.hasPose() ? _blender.getPose() : CameraPose::makePoseFromCamera( *pCamera );
        if ( pTargetCamera != nullptr )
            incoming = CameraPose::makePoseFromCamera( *pTargetCamera );
        CameraPose             liveFrom{};
        const CameraPose*      pLiveFrom       = nullptr;
        const CameraComponent* pPreviousCamera = _blender.isFromLive() ? findTargetCamera( _previousTarget ) : nullptr;
        if ( pPreviousCamera != nullptr )
        {
            liveFrom  = CameraPose::makePoseFromCamera( *pPreviousCamera );
            pLiveFrom = &liveFrom;
        }
        const CameraPose& blended = _blender.step( deltaTime, incoming, pLiveFrom );
        _impulseListener.step( deltaTime );
        const float32    shakeScale = CameraUserSettings::makeFromGlobalVariables()._shakeScale;
        const CameraPose output     = _impulseListener.isActive() ? CameraPose::applyShake( blended, _impulseListener.computeOffset( blended._position ) * shakeScale ) : blended;
        CameraPose::applyToCamera( *pCamera, output );
        // 블렌드 없는 전환, 또는 타깃 카메라 자신의 컷(디렉터의 컷 전환)은 이 카메라의 화면도 끊는다.
        const bool bTargetCut = pTargetCamera != nullptr && pTargetCamera->consumeCut( CameraCutReader::Follow ); // 타깃 카메라가 자기 뷰로도 그려지면 렌더 쪽 표시는 그대로 남는다
        if ( _blender.consumeCut() || bTargetCut )
            pCamera->markCut();
        updatePendingLODView();
    }

    void CameraManagerComponent::updatePendingLODView()
    {
        // 대기 뷰(컷 프리롤)의 카메라를 애니메이션 LOD 에 넣는다 — 그 시점에서 보일 캐릭터가 컷 첫 프레임부터 제 LOD · 새 포즈다.
        GameObject*        pOwner   = getOwner();
        GameObjectManager* pManager = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        if ( pManager == nullptr )
            return;
        AnimationSubsystem&    animation      = pManager->getSubsystem<AnimationSubsystem>();
        MeshLODSubsystem&      meshLOD        = pManager->getSubsystem<MeshLODSubsystem>();
        const CameraComponent* pPendingCamera = hasPendingView() ? findTargetCamera( _pendingView._camera ) : nullptr;
        // 대기 뷰는 컷 뒤 이 매니저의 카메라가 그린다 — 그 카메라가 실제로 그린 뷰의 비로 투영한다(분할 화면 칸 · 세로 화면). 아직 그린 적이 없으면 비를 모르므로 미리 보지 않는다.
        const CameraComponent* pOwnCamera  = pOwner->getComponent<CameraComponent>();
        const float32          drawnAspect = pOwnCamera != nullptr ? pOwnCamera->getDrawnAspect() : 0.0f;
        if ( pPendingCamera == nullptr || drawnAspect <= 0.0f )
        {
            clearPendingLODView();
            return;
        }
        const LODView pendingView = LODView::make( pPendingCamera->getViewProjectionMatrix( drawnAspect ), pPendingCamera->getCameraPosition() );
        animation.setPendingLODView( pendingView );
        // 메시 LOD 도 그 시점의 단계로 미리 둔다 — 컷 첫 프레임에 단계가 바뀌어 보이지 않게.
        meshLOD.setPendingView( pendingView );
        _bPendingLODViewSet = SW_TRUE;
    }

    void CameraManagerComponent::clearPendingLODView()
    {
        // 대기 뷰 칸은 씬에 하나다. 이 매니저가 넣은 것만 지운다 — 대기 뷰 없는 다른 플레이어(분할 화면)의 매니저가 남의 컷 프리롤을 프레임마다 지우지 않게.
        if ( _bPendingLODViewSet == SW_FALSE )
            return;
        _bPendingLODViewSet         = SW_FALSE;
        GameObject*        pOwner   = getOwner();
        GameObjectManager* pManager = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        if ( pManager == nullptr )
            return;
        pManager->getSubsystem<AnimationSubsystem>().clearPendingLODView();
        pManager->getSubsystem<MeshLODSubsystem>().clearPendingView();
    }
} // namespace sw
