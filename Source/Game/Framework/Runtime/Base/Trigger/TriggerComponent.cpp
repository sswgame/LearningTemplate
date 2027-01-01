#include "pch.h"

#include "Game/Framework/Runtime/Base/Trigger/TriggerComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringUtil.h"

#include "Engine/Gameplay/Behavior/GameplayContext.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/ObjectIDAllocatorSubsystem.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/Condition/IGameFlagsOwner.h"
#include "Game/Framework/Runtime/Base/GameFrameworkOverlapAccess.h"
#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"

namespace sw
{
    void TriggerSpawnInterval::markAppeared( const GameObjectManager& manager )
    {
        _appearedFrame     = manager.getRunningUpdateCount();
        _appearedStep      = manager.getSubsystem<ScenePhysicsSubsystem>().getStepClock().getStepCount();
        _watermarkFrame    = _appearedFrame;
        _watermarkPrevious = manager.getObjectIDAllocator().peekNextObjectID();
        _watermarkCurrent  = _watermarkPrevious;
    }

    void TriggerSpawnInterval::advance( const GameObjectManager& manager )
    {
        // 창 하나 전에 적은 다음 id 보다 크거나 같은 오브젝트는 창 둘 안에 생겼다.
        if ( manager.getRunningUpdateCount() < _watermarkFrame + kFrames )
            return;
        _watermarkPrevious = _watermarkCurrent;
        _watermarkCurrent  = manager.getObjectIDAllocator().peekNextObjectID();
        _watermarkFrame    = manager.getRunningUpdateCount();
    }

    bool TriggerSpawnInterval::isOverlapSpawnEntry( const GameObjectManager& manager, const OverlapInfo& overlap ) const
    {
        // 볼륨 쪽: 나타난 뒤 첫 물리 스텝의 진입. 활성자 쪽: 물리가 상대 첫 바디의 첫 스텝 진입을 표시했다 — 둘 다 스텝으로 재고 프레임 수를 가정하지 않는다.
        const bool bVolumeAppeared = manager.getSubsystem<ScenePhysicsSubsystem>().getStepClock().getStepCount() <= _appearedStep + 1;
        return bVolumeAppeared || overlap._bOtherSpawnedInside == SW_TRUE;
    }

    bool TriggerSpawnInterval::isSampledSpawnEntry( const GameObjectManager& manager, const GameObject& activator ) const
    {
        // 볼륨 쪽: 나타났을 때 이미 안에 있던 것만 — 첫 표본 프레임에서 온 진입이다.
        const bool bVolumeAppeared = manager.getRunningUpdateCount() <= _appearedFrame + 1;
        const bool bActivatorNew   = activator.getObjectID() >= _watermarkPrevious;
        return bVolumeAppeared || bActivatorNew;
    }

    TriggerComponent::TriggerComponent( GameObject& owner )
        : TriggerComponent( owner, GameplayAuthority::Local ) // 동작마다 판정 자리가 다르다 — 서버 일 동작은 스스로 거른다
    {
    }

    TriggerComponent::TriggerComponent( GameObject& owner, GameplayAuthority authority )
        : Component{ owner }
        , _listEnterCall{}
        , _spawnInterval{}
        , _authority{ authority }
        , _bActivatorInside{ SW_FALSE }
        , _bWasActiveSelf{ SW_TRUE }
        , _bOnce{ SW_TRUE }
        , _bIgnoreSpawnInside{ SW_FALSE }
        , _bEnterActionsBroken{ SW_FALSE }
    {
    }

    void TriggerComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _bWasActiveSelf = isActiveSelf();
        markAppeared();
        refreshSubTicks();
    }

    void TriggerComponent::refreshSubTicks()
    {
        if ( _radius > 0.0f )
            (void)registerSubTick( TickGroup::DuringPhysics, kDistanceSubTickID, TickPhase::Early );
        else
            (void)unregisterSubTick( kDistanceSubTickID );
        // 대기는 늘 두고 0 이면 바로 돌아간다 — 발동(겹침 콜백 · 틱 뒤 일)마다 틱을 붙이고 떼지 않는다.
        if ( _cooldown > Duration::zero() )
            (void)registerSubTick( TickGroup::DuringPhysics, kCooldownSubTickID, TickPhase::Normal );
        else
            (void)unregisterSubTick( kCooldownSubTickID );
    }

    void TriggerComponent::onSubTick( uint32 subTickID, TickContext& context )
    {
        Component::onSubTick( subTickID, context );
        if ( subTickID == kCooldownSubTickID )
        {
            (void)_cooldownLeft.update( context.getDeltaTime() ); // 끝난 걸음은 쓰지 않는다
            return;
        }
        if ( subTickID != kDistanceSubTickID )
            return;
        if ( isActiveInHierarchy() == false )
        {
            _bActivatorInside = false; // 꺼진 볼륨(꺼진 컴포넌트가 틱을 받는 구성이어도)은 재지 않고 안의 활성자를 내보낸다
            return;
        }
        const GameObjectManager& manager = context.getManager();
        if ( _bIgnoreSpawnInside )
            _spawnInterval.advance( manager ); // 거리 판정의 나타남 창(`isSampledSpawnEntry`)
        // 한 번만 하는 볼륨도 발동한 뒤에 계속 잰다 — 멈추면 "안" 이 굳어 나간 것을 모른다. 두 번째 발동은 `activate` 가 막는다.
        if ( _radius <= 0.0f )
            return;
        const GameObject*     pActivator  = manager.resolveGameObject( _activator );
        const SceneComponent* pSelf       = findOwnerScene();
        const SceneComponent* pOther      = pActivator != nullptr ? pActivator->getPrimarySceneComponent() : nullptr;
        const bool            bBothPlaced = pSelf != nullptr && pOther != nullptr;
        if ( bBothPlaced == false || pActivator->isActiveInHierarchy() == false )
        {
            _bActivatorInside = false; // 활성자가 사라졌거나 꺼졌다(파괴 · 로그아웃 · 비활성) — 나간 것이다. 다시 생겨 안이면 들어오는 순간이 된다
            return;
        }
        const bool bInside  = float3::isWithinDistance( pSelf->getWorldPosition(), pOther->getWorldPosition(), _radius ); // 틱마다 재므로 제곱근을 피한다
        const bool bEntered = bInside && _bActivatorInside == false;
        _bActivatorInside   = bInside;
        // 나타남의 진입을 받지 않는 볼륨은 안에 있는 것으로만 적는다 — 나갔다 다시 들어올 때 들어온 것이다.
        const bool bSpawnIgnored = bEntered && _bIgnoreSpawnInside && _spawnInterval.isSampledSpawnEntry( manager, *pActivator );
        if ( bEntered == false || bSpawnIgnored )
            return;
        context.deferPostTickOnComponent( *this, []( TriggerComponent& volume, GameObjectManager& deferredManager )
        { (void)volume.activate( deferredManager.resolveGameObject( volume._activator ) ); } );
    }

    void TriggerComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        _overlapSubscription    = GameObjectEvents::listen<&TriggerComponent::handleOverlapBegin>( *this, GameFrameworkOverlapAccess::getOverlapBeginEvent() );
        _overlapEndSubscription = GameObjectEvents::listen<&TriggerComponent::handleOverlapEnd>( *this, GameFrameworkOverlapAccess::overlapEnd() );
        compileEnterActions();
    }

    void TriggerComponent::compileEnterActions()
    {
        _listEnterCall.clear();
        _bEnterActionsBroken = false;
        StringBuilder<constant::buffer::kMax256> sourceNameBuilder;
        sourceNameBuilder.appendFormat( "volume '%#'", getOwnerName().c_str() );
        for ( const string_view token : GameActionCall::splitCallList( _onEnter ) )
        {
            GameActionCall call;
            if ( GameActionCall::compileText( token, sourceNameBuilder.view(), call ) == false )
                _bEnterActionsBroken = true; // 로그는 읽기가 남겼다
            else
                _listEnterCall.push_back( std::move( call ) );
        }
        if ( _bEnterActionsBroken )
            _listEnterCall.clear();
    }

    bool TriggerComponent::setEnterActions( string_view text )
    {
        _onEnter = string( text );
        compileEnterActions();
        return _bEnterActionsBroken == false;
    }

    bool TriggerComponent::onVolumeActivated( const GameObject& /*activator*/ )
    {
        return true; // 바탕은 제 일이 없다 — 발동은 진입 동작이 정한다
    }

    bool TriggerComponent::runEnterActions( const GameObject& activator ) const
    {
        if ( _listEnterCall.empty() )
            return true;
        GameObject* const pTarget = resolveMutableActivator( activator );
        const GameObject& owner   = getOwner();
        if ( pTarget == nullptr )
            return false;
        const ActionSource source{ hashed_string( owner.getName().c_str() ), owner.getHandle() };
        ActionContext      actionContext;
        GameplayAuthorityInfo::setActionTarget( actionContext._world, pTarget );
        actionContext._world.set<ActionSourceContextKey>( &source );
        actionContext._pOwner = pTarget;
        GameConditions::fillWritableFlags( findManager(), pTarget, actionContext._world );
        bool bDone = false;
        for ( const GameActionCall& call : _listEnterCall )
        {
            // 실패(받는 쪽 계약 없음 · 이 월드의 판정 자리 아님)는 상태 변경 이력(`state.changes on Action`)이 남긴다 — 다음 동작은 그대로 부른다(지역 모듈과 같다).
            const ActionResult result = call.invoke( actionContext );
            bDone                     = bDone || result != ActionResult::Failed;
        }
        return bDone;
    }

    void TriggerComponent::handleOverlapEnd( const OverlapInfo& overlap )
    {
        if ( overlap._bOtherTrigger == SW_FALSE && overlap._pOther != nullptr )
            onBodyExited( *overlap._pOther );
    }

    void TriggerComponent::handleOverlapBegin( const OverlapInfo& overlap )
    {
        // 상대의 트리거(감지 범위)는 활성자가 아니다 — 몸이 들어와야 한다. 거리로 재는 활성자는 거리 판정만 들인다(몸도 있으면 두 길이 한 진입을 두 번 낸다).
        if ( overlap._bOtherTrigger == SW_TRUE || overlap._pOther == nullptr )
            return;
        if ( _radius > 0.0f && overlap._pOther->getHandle() == _activator )
            return;
        onBodyOverlapped( *overlap._pOther );
        // 나타남의 진입을 받지 않는 볼륨 — 이 쌍의 다음 진입은 이탈 뒤에만 오므로(트리거 계약) 따로 기억할 것이 없다.
        const GameObjectManager* pManager     = findManager();
        const bool               bChecksSpawn = _bIgnoreSpawnInside && pManager != nullptr;
        if ( bChecksSpawn && _spawnInterval.isOverlapSpawnEntry( *pManager, overlap ) )
            return;
        onBodyEntered( *overlap._pOther );
    }

    void TriggerComponent::deliverOverlaps( GameObjectManager& manager, bool bBegin )
    {
        vector<uint64> listOther;
        manager.getSubsystem<ScenePhysicsSubsystem>().getContacts().getOverlapTracker().collectOverlappingBodies( getOwner().getObjectID(), listOther );
        for ( const uint64 otherID : listOther )
        {
            // 앞 몸의 진입 동작이 볼륨을 끄거나 없앴을 수 있다.
            const bool bStopped = isPendingDestroy() || ( bBegin && isActiveInHierarchy() == false );
            if ( bStopped )
                return;
            OverlapInfo overlap;
            overlap._pOther              = manager.findGameObjectByID( otherID );
            overlap._bSelfTrigger        = SW_TRUE;
            overlap._bOtherSpawnedInside = bBegin ? SW_TRUE : SW_FALSE; // 다시 켜짐은 나타남이다 — 그 사이 돈 물리 스텝 수에 기대지 않는다
            if ( bBegin )
                handleOverlapBegin( overlap );
            else
                handleOverlapEnd( overlap );
        }
    }

    void TriggerComponent::onOwnerActiveInHierarchyChanged()
    {
        Component::onOwnerActiveInHierarchyChanged();
        // 꺼진 볼륨은 안의 활성자를 내보낸다 — 다시 켜면 안에 있는 활성자가 들어오는 순간이 된다(물리 트리거가 몸을 놓고 다시 얹는 것과 같다). 다시 켜짐은 나타남이다.
        _bActivatorInside = false;
        markAppeared();
    }

    void TriggerComponent::onPropertyChanged( PropertyName propertyName )
    {
        Component::onPropertyChanged( propertyName );
        if ( propertyName == getActivePropertyName() )
        {
            _bActivatorInside = false; // 컴포넌트를 끄고 켜도 위와 같다
            markAppeared();
            const GameObjectManager* const pManager = findManager();
            const bool                     bChanged = ( _bWasActiveSelf == SW_TRUE ) != isActiveSelf();
            _bWasActiveSelf                         = isActiveSelf();
            // 콜라이더는 켜진 채라 물리는 사건을 내지 않고, 꺼진 컴포넌트에는 사건이 오지 않는다(`GameObjectEvents::listen`) — 겹친 몸을 스스로 내보내고 들인다.
            if ( bChanged && pManager != nullptr )
            {
                // 틱 뒤 일은 값을 붙잡지 못한다(명령 버퍼 규칙) — 진입과 이탈을 따로 건다.
                if ( isActiveSelf() )
                {
                    pManager->executeOrDeferPostTickOnComponent( *this, []( TriggerComponent& self, GameObjectManager& manager )
                    { self.deliverOverlaps( manager, true ); } );
                }
                else
                {
                    pManager->executeOrDeferPostTickOnComponent( *this, []( TriggerComponent& self, GameObjectManager& manager )
                    { self.deliverOverlaps( manager, false ); } );
                }
            }
        }
        const bool bSubTickProperty = propertyName == SW_PROPERTY_NAME( TriggerComponent, _radius ) || propertyName == SW_PROPERTY_NAME( TriggerComponent, _cooldown );
        if ( bSubTickProperty && hasBegunPlay() )
            refreshSubTicks();
        if ( propertyName == SW_PROPERTY_NAME( TriggerComponent, _onEnter ) )
            compileEnterActions();
    }

    bool TriggerComponent::hasFired() const
    {
        if ( _fireCount > 0 )
            return true;
        if ( _progressFlag.isValid() == false )
            return false;
        // 활성자 없이 묻는 자리다. 파티 · 플레이어 플래그는 누구의 몫인지 정해지지 않아 발동 수만 본다.
        IGameFlagsOwner* const pOwner = IGameFlagsOwner::findOpenOwner( findManager() );
        const GameFlags* const pFlags = pOwner != nullptr ? pOwner->findScopedFlags( _progressFlag, nullptr ) : nullptr;
        return pFlags != nullptr && pFlags->hasFlag( _progressFlag );
    }

    bool TriggerComponent::activate( const GameObject* pActivator )
    {
        // 진행 플래그가 없으면 한 번은 이 볼륨의 발동 수로, 있으면 그 플래그로 정한다(파티 · 플레이어 범위면 활성자마다 따로).
        const bool bOnceSpent  = _bOnce && _progressFlag.isValid() == false && _fireCount > 0;
        const bool bCannotFire = pActivator == nullptr || bOnceSpent;
        if ( bCannotFire || hasActivationAuthority() == false )
            return false;
        if ( _bEnterActionsBroken || _cooldownLeft.isActive() )
            return false;
        if ( hasActivatorTag( *pActivator ) == false )
            return false;
        GameFlags* pFlags = _progressFlag.isValid() ? findProgressFlags( *pActivator ) : nullptr;
        if ( _progressFlag.isValid() && pFlags == nullptr )
            return false; // 오류는 찾기가 남겼다 — 진행을 적을 곳이 없으면 일하지 않는다(볼륨의 발동 수로 대신하지 않는다)
        const bool bAlreadyPassed = pFlags != nullptr && pFlags->hasFlag( _progressFlag );
        if ( _bOnce && bAlreadyPassed )
            return false; // 이미 지난 진행(세이브에서 돌아온 플래그 · 같은 플래그의 다른 볼륨)
        if ( onVolumeActivated( *pActivator ) == false || runEnterActions( *pActivator ) == false )
            return false;
        ++_fireCount;
        _cooldownLeft.start( _cooldown );
        if ( pFlags != nullptr )
            (void)pFlags->addFlag( _progressFlag, 1 );
        return true;
    }

    bool TriggerComponent::hasActivatorTag( const GameObject& object ) const
    {
        return _activatorTag.isValid() == false || object.getTags().hasTag( _activatorTag );
    }

    optional<GameObjectHandle> TriggerComponent::findMeasuredOccupant() const
    {
        const bool bInside = usesDistance() && _bActivatorInside;
        return bInside ? optional<GameObjectHandle>{ _activator } : nullopt;
    }

    GameObject* TriggerComponent::resolveMutableActivator( const GameObject& activator ) const
    {
        GameObjectManager* const pManager = findMutableManager();
        return pManager != nullptr ? pManager->resolveGameObject( activator.getHandle() ) : nullptr;
    }

    bool TriggerComponent::hasActivationAuthority() const
    {
        const GameObjectManager* pManager  = findManager();
        const GameplayAuthority  authority = _progressFlag.isValid() ? GameplayAuthority::Server : _authority; // 플래그는 서버만 쓴다
        return pManager == nullptr || GameplayAuthorityInfo::hasAuthority( authority, *pManager );             // 월드 밖(등록 전)은 넷 링크가 없는 것과 같다
    }

    GameFlags* TriggerComponent::findProgressFlags( const GameObject& activator ) const
    {
        GameplayContext context;
        GameConditions::fillWritableFlags( findManager(), &activator, context );
        GameFlags* const pFlags = GameConditions::findWritableFlags( context, _progressFlag );
        if ( pFlags == nullptr )
        {
            SW_LOG_ERROR_ID( "Trigger.ProgressFlagNoSession", "Trigger '%#' records progress flag '%#' but the scene has no open GameStateComponent, or the flag is per party or player and '%#' has no controller with a PlayerStateComponent - it does nothing",
                             getOwnerName().c_str(), _progressFlag.getString(), activator.getName().c_str() );
        }
        return pFlags;
    }

    void TriggerComponent::markAppeared()
    {
        const GameObjectManager* pManager = findManager();
        if ( pManager != nullptr )
            _spawnInterval.markAppeared( *pManager );
    }
} // namespace sw
