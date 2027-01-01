#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/TeleportTriggerComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/SceneLinkComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

#include "Game/Framework/Runtime/Base/Flow/WorldSubsystem.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Character/Movement/CharacterMovementComponent.h"

namespace sw
{
    TeleportTriggerComponent::TeleportTriggerComponent( GameObject& owner )
        : TriggerComponent( owner, GameplayAuthority::Server ) // 옮기기는 게임 상태를 바꾼다 — 서버(와 혼자 하는 게임)만 판정한다
        , _bMatchFacing{ SW_TRUE }
        , _listPendingArrival{}
        , _listCrossed{}
    {
        setOnce( false ); // 텔레포터는 들어올 때마다 옮긴다
    }

    void TeleportTriggerComponent::onBeginPlay()
    {
        TriggerComponent::onBeginPlay();
        const GameObject&         owner = getOwner();
        SceneLinkComponent* const pLink = owner.getComponent<SceneLinkComponent>();
        if ( pLink != nullptr && _destination.isValid() )
            SW_LOG_ERROR_ID( "TeleportTrigger.LinkAndDestination", "텔레포트 볼륨 '%#' 은 Scene Link 가 있으면 Destination 을 비워야 합니다 — 링크의 출구를 씁니다", owner.getName().c_str() );
        const bool bNoDestination = pLink != nullptr ? pLink->hasExit() == false : _destination.isValid() == false;
        if ( _transition.empty() == false )
            beginTransitionPortal( pLink );
        else if ( bNoDestination )
            SW_LOG_ERROR_ID( "TeleportTrigger.NoDestination", "Teleport trigger '%#' has no destination - nothing is moved", owner.getName().c_str() );
        _listPendingArrival.clear();
        for ( const GameObjectHandle& arrived : _listArrival )
        {
            _listPendingArrival.push_back( PendingArrival{ arrived, nullopt } );
        }
    }

    void TeleportTriggerComponent::beginTransitionPortal( SceneLinkComponent* pLink ) const
    {
        if ( _destination.isValid() )
            SW_LOG_ERROR_ID( "TeleportTrigger.TransitionAndDestination", "텔레포트 볼륨 '%#' 은 Transition 이 있으면 Destination 을 비워야 합니다 - 도착할 곳은 전환이 정합니다", getOwnerName().c_str() );
        const WorldSubsystem* const pWorlds = GameInstanceSubsystem::findSubsystem<WorldSubsystem>();
        if ( pWorlds == nullptr )
            return; // 게임 인스턴스 없이 선 씬(도구 · 테스트)이다 — 쓰려 할 때 알린다
        // 링크가 없는 포탈은 들어설 때 본다 — 같은 전환을 조건이 맞을 때까지 거절하는 길이 그쪽 하나다.
        if ( pLink != nullptr )
            (void)pWorlds->connectSeamlessLink( _transition.key(), *pLink ); // 까닭은 부른 쪽이 남긴다. 너머가 비어 아무도 넘지 못한다
    }

    void TeleportTriggerComponent::onTick( TickContext& context )
    {
        TriggerComponent::onTick( context );
        if ( _listApproach.empty() == false )
        {
            if ( const SceneLinkComponent* const pLink = getOwner().getComponent<SceneLinkComponent>() )
                updateLinkCrossing( context, *pLink );
            else
                updateButtonEntry( context );
        }
        if ( _listArrival.empty() )
            return;
        // 텔레포트는 다음 물리 프레임의 시작에 바디로 가고 그 걸음이 겹침 진입을 낸다(틱 뒤). 도착 뒤 첫 틱에서 적은 번호보다 걸음이 돌았는데 진입이 없으면 볼륨 밖에 도착했다.
        const uint64             stepCount = context.getManager().getSubsystem<ScenePhysicsSubsystem>().getStepClock().getStepCount();
        vector<GameObjectHandle> listOutside;
        for ( PendingArrival& pending : _listPendingArrival )
        {
            if ( pending._step.has_value() == false )
            {
                pending._step = stepCount;
                continue;
            }
            const bool bMeasurable = stepCount > *pending._step || isMeasuredByDistance( pending._object );
            if ( bMeasurable && isInsideByDistance( pending._object ) == false )
                listOutside.push_back( pending._object );
        }
        for ( const GameObjectHandle& arrived : _listArrival )
        {
            const bool bPending     = VectorUtil::containsBy<&PendingArrival::_object>( _listPendingArrival, arrived );
            const bool bNewMeasured = bPending == false && isMeasuredByDistance( arrived );
            if ( bNewMeasured && isInsideByDistance( arrived ) == false )
                listOutside.push_back( arrived );
        }
        for ( const GameObjectHandle& outside : listOutside )
        {
            removeArrival( outside );
        }
    }

    void TeleportTriggerComponent::updateLinkCrossing( TickContext& context, const SceneLinkComponent& link )
    {
        const GameObjectManager& manager = context.getManager();
        const WorldOrigin&       origin  = manager.getWorldOrigin();
        for ( size_t index = 0; index < _listApproach.size(); )
        {
            LinkApproach&               approach = _listApproach[index];
            const GameObject* const     pObject  = manager.resolveGameObject( approach._object );
            const SceneComponent* const pRoot    = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
            if ( pRoot == nullptr )
            {
                VectorUtil::removeAtSwap( _listApproach, index );
                continue;
            }
            const float3 position    = pRoot->getWorldPosition();
            const bool   bTeleported = approach._teleportCursor.consume( *pRoot ).has_value();
            // 닫힌 링크는 넘지 않는다 — 열린 뒤 다시 지나야 한다(건너편이 없는데 옮기면 빈 세계에 선다)
            const bool bWalked = bTeleported == false && link.canCross();
            if ( bWalked && link.isCrossing( origin.toLocal( approach._previousPosition ), position ) )
                _listCrossed.push_back( approach._object );
            approach._previousPosition = origin.toAbsolute( position );
            ++index;
        }
        deferCrossed( context );
    }

    void TeleportTriggerComponent::updateButtonEntry( TickContext& context )
    {
        const GameObjectManager& manager = context.getManager();
        for ( const LinkApproach& approach : _listApproach )
        {
            const GameObject* const    pObject = manager.resolveGameObject( approach._object );
            const PawnComponent* const pPawn   = pObject != nullptr ? pObject->getComponent<PawnComponent>() : nullptr;
            if ( pPawn != nullptr && pPawn->wasButtonTriggered( pPawn->findButton( _enterButton ) ) )
                _listCrossed.push_back( approach._object );
        }
        deferCrossed( context );
    }

    void TeleportTriggerComponent::deferCrossed( TickContext& context )
    {
        if ( _listCrossed.empty() )
            return;
        // 옮기기는 남의 오브젝트에 쓰므로 틱 뒤다.
        context.deferPostTickOnComponent( *this, []( TeleportTriggerComponent& self, GameObjectManager& postManager )
        { self.activateCrossed( postManager ); } );
    }

    void TeleportTriggerComponent::activateCrossed( GameObjectManager& manager )
    {
        for ( const GameObjectHandle& handle : _listCrossed )
        {
            // 옮긴 것만 지켜보기에서 뺀다 — 상자 링크는 떠난 자리를 다시 견주면 또 넘은 것으로 보인다.
            if ( activate( manager.resolveGameObject( handle ) ) )
                VectorUtil::removeSingleBy<&LinkApproach::_object>( _listApproach, handle );
        }
        _listCrossed.clear();
    }

    void TeleportTriggerComponent::onOwnerActiveInHierarchyChanged()
    {
        TriggerComponent::onOwnerActiveInHierarchyChanged();
        _listArrival.clear();
        _listPendingArrival.clear();
        _listApproach.clear();
    }

    void TeleportTriggerComponent::onPropertyChanged( PropertyName propertyName )
    {
        // 바탕이 다시 켜질 때 겹친 몸을 들이므로 옛 기록을 먼저 비운다.
        if ( propertyName == getActivePropertyName() )
        {
            _listArrival.clear();
            _listPendingArrival.clear();
            _listApproach.clear();
        }
        TriggerComponent::onPropertyChanged( propertyName );
    }

    void TeleportTriggerComponent::onBodyEntered( const GameObject& other )
    {
        const bool bLink = getOwner().getComponent<SceneLinkComponent>() != nullptr;
        if ( bLink == false && _enterButton.empty() )
        {
            TriggerComponent::onBodyEntered( other );
            return;
        }
        const SceneComponent* const    pRoot    = other.getPrimarySceneComponent();
        const GameObjectManager* const pManager = findManager();
        if ( pRoot == nullptr || pManager == nullptr )
            return;
        LinkApproach approach;
        approach._object           = other.getHandle();
        approach._previousPosition = pManager->getWorldOrigin().toAbsolute( pRoot->getWorldPosition() );
        (void)approach._teleportCursor.consume( *pRoot ); // 들어오기 전의 순간이동은 읽고 버린다
        VectorUtil::removeSingleBy<&LinkApproach::_object>( _listApproach, approach._object );
        _listApproach.push_back( approach );
    }

    void TeleportTriggerComponent::onBodyExited( const GameObject& other )
    {
        removeArrival( other.getHandle() );
        VectorUtil::removeSingleBy<&LinkApproach::_object>( _listApproach, other.getHandle() );
    }

    void TeleportTriggerComponent::removeArrival( GameObjectHandle object )
    {
        (void)VectorUtil::removeSingleSwap( _listArrival, object );
        VectorUtil::removeSingleBy<&PendingArrival::_object>( _listPendingArrival, object ); // 기다림은 도착마다 하나다
    }

    bool TeleportTriggerComponent::onVolumeActivated( const GameObject& activator )
    {
        const GameObjectHandle handle = activator.getHandle();
        if ( VectorUtil::contains( _listArrival, handle ) )
        {
            VectorUtil::removeSingleBy<&PendingArrival::_object>( _listPendingArrival, handle );
            return false; // 이 볼륨으로 도착해 아직 나가지 않았다 — 되돌려 보내지 않는다
        }
        GameObjectManager* const pManager = findMutableManager();
        GameObject* const        pTarget  = pManager != nullptr ? pManager->resolveGameObject( handle ) : nullptr;
        WorldSubsystem* const    pWorlds  = _transition.empty() ? nullptr : GameInstanceSubsystem::findSubsystem<WorldSubsystem>();
        if ( _transition.empty() == false && pWorlds == nullptr )
        {
            SW_LOG_ERROR_ID( "TeleportTrigger.NoWorldSubsystem", "텔레포트 볼륨 '%#' 의 전환 '%#' 을 쓸 게임 인스턴스가 없어 '%#' 를 옮기지 않습니다", getOwnerName().c_str(), _transition.c_str(), activator.getName().c_str() );
            return false;
        }
        if ( SceneLinkComponent* const pLink = getOwner().getComponent<SceneLinkComponent>() )
        {
            const bool bUnusable = _destination.isValid() || pTarget == nullptr;
            if ( bUnusable || pLink->canCross() == false )
                return false; // 잘못 놓은 것은 시작할 때 알렸다. 닫힌 링크는 넘기지 않는다
            if ( _transition.empty() == false )
                return pWorlds != nullptr && pWorlds->crossSeamless( _transition.key(), *pLink, *pTarget );
            if ( pLink->traverse( *pTarget ) )
                return true;
            SW_LOG_WARNING_ID( "TeleportTrigger.LinkHasNoExit", "텔레포트 볼륨 '%#' 의 링크에 출구가 없어 '%#' 를 넘기지 못했습니다", getOwnerName().c_str(), activator.getName().c_str() );
            return false;
        }
        if ( pWorlds != nullptr )
            return pWorlds->requestTransition( _transition.key(), &activator );
        GameObject* const           pDestination = pManager != nullptr ? pManager->resolveGameObject( _destination ) : nullptr;
        SceneComponent* const       pRoot        = pTarget != nullptr ? pTarget->getPrimarySceneComponent() : nullptr;
        const SceneComponent* const pPlace       = pDestination != nullptr ? pDestination->getPrimarySceneComponent() : nullptr;
        if ( pRoot == nullptr || pPlace == nullptr )
        {
            SW_LOG_WARNING_ID( "TeleportTrigger.CannotMove", "Teleport trigger '%#' could not move '%#' (no destination or no transform)",
                               getOwnerName().c_str(), activator.getName().c_str() );
            return false;
        }
        pRoot->teleportTo( pPlace->getWorldPosition(), TeleportType::ResetPhysics );
        if ( _bMatchFacing )
        {
            const float32 yaw = OrientationUtil::computeYawFromWorld( pPlace->getWorldMatrix() );
            if ( CharacterMovementComponent* const pMovement = pTarget->getComponent<CharacterMovementComponent>() )
                pMovement->setFacingYaw( yaw );
            if ( PawnComponent* const pPawn = pTarget->getComponent<PawnComponent>() )
                pPawn->requestControlRotation( yaw, pPawn->getIntent()._controlPitch );
        }
        // 버튼으로 드나드는 짝은 다시 누를 때만 옮기므로 도착한 것의 진입을 막아 둘 것이 없다.
        TeleportTriggerComponent* const pPair = pDestination->getComponent<TeleportTriggerComponent>();
        if ( pPair != nullptr && pPair->_enterButton.empty() )
            pPair->expectArrival( handle );
        return true;
    }

    void TeleportTriggerComponent::expectTransitionArrival( GameObjectHandle arrived )
    {
        const bool bWalksIn = _transition.empty() == false && _enterButton.empty();
        if ( bWalksIn )
            expectArrival( arrived );
    }

    void TeleportTriggerComponent::expectArrival( GameObjectHandle arrived )
    {
        if ( isActiveInHierarchy() == false )
            return; // 꺼진 볼륨은 진입을 내지 않는다 — 다시 켜졌을 때 안에 있으면 들어온 것이다(트리거 계약)
        const GameObjectManager* const pManager = findManager();
        // 도착한 채 사라진 것의 표시를 남기지 않는다.
        VectorUtil::removeIf( _listArrival, [pManager]( const GameObjectHandle& handle )
        { return pManager == nullptr || pManager->resolveGameObject( handle ) == nullptr; } );
        if ( VectorUtil::addUnique( _listArrival, arrived ) )
            _listPendingArrival.push_back( PendingArrival{ arrived, nullopt } );
    }
} // namespace sw
