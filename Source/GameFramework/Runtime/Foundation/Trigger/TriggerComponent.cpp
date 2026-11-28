#include "pch.h"

#include "GameFramework/Runtime/Foundation/Trigger/TriggerComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/String/formatString.h"

#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectEvents.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/ObjectIDAllocatorSubsystem.h"
#include "Engine/Object/GameObject/Subsystem/SceneNetLinkSubsystem.h"
#include "Engine/Physics/Scene/ScenePhysicsSubsystem.h"

#include "GameFramework/Runtime/Foundation/Condition/GameConditions.h"
#include "GameFramework/Runtime/Foundation/Condition/GameFlags.h"
#include "GameFramework/Runtime/Foundation/Condition/IGameFlagsOwner.h"

namespace sw
{
    void TriggerSpawnWindow::markAppeared( const GameObjectManager& manager )
    {
        _appearedFrame     = manager.getRunningUpdateCount();
        _appearedStep      = manager.getSubsystem<ScenePhysicsSubsystem>().getStepCount();
        _watermarkFrame    = _appearedFrame;
        _watermarkPrevious = manager.getObjectIDAllocator().peekNextObjectID();
        _watermarkCurrent  = _watermarkPrevious;
    }

    void TriggerSpawnWindow::advance( const GameObjectManager& manager )
    {
        // 창 하나 전에 적은 다음 id 보다 크거나 같은 오브젝트는 창 둘 안에 생겼다.
        if ( manager.getRunningUpdateCount() < _watermarkFrame + kFrames )
            return;
        _watermarkPrevious = _watermarkCurrent;
        _watermarkCurrent  = manager.getObjectIDAllocator().peekNextObjectID();
        _watermarkFrame    = manager.getRunningUpdateCount();
    }

    bool TriggerSpawnWindow::isOverlapSpawnEntry( const GameObjectManager& manager, const OverlapInfo& overlap ) const
    {
        // 볼륨 쪽: 나타난 뒤 첫 물리 스텝의 진입. 활성자 쪽: 물리가 상대 첫 바디의 첫 스텝 진입을 표시했다 — 둘 다 스텝으로 재고 프레임 수를 가정하지 않는다.
        const bool bVolumeAppeared = manager.getSubsystem<ScenePhysicsSubsystem>().getStepCount() <= _appearedStep + 1;
        return bVolumeAppeared || overlap._bOtherSpawnedInside == SW_TRUE;
    }

    bool TriggerSpawnWindow::isSampledSpawnEntry( const GameObjectManager& manager, const GameObject& activator ) const
    {
        // 볼륨 쪽: 나타났을 때 이미 안에 있던 것만 — 첫 표본 프레임에서 온 진입이다.
        const bool bVolumeAppeared = manager.getRunningUpdateCount() <= _appearedFrame + 1;
        const bool bActivatorNew   = activator.getObjectID() >= _watermarkPrevious;
        return bVolumeAppeared || bActivatorNew;
    }

    TriggerComponent::TriggerComponent()
        : TriggerComponent( TriggerAuthority::Local ) // 동작마다 판정 자리가 다르다 — 서버 일 동작은 스스로 거른다
    {
    }

    TriggerComponent::TriggerComponent( TriggerAuthority authority )
        : _onEnter{}
        , _listEnterCall{}
        , _cooldown{ 0.0f }
        , _cooldownLeft{ 0.0f }
        , _activatorTag{}
        , _activator{}
        , _radius{ 0.0f }
        , _fireCount{ 0 }
        , _progressFlag{}
        , _spawnWindow{}
        , _authority{ authority }
        , _bOnce{ true }
        , _spawnInside{ TriggerSpawnInside::Activate }
        , _bActivatorInside{ false }
        , _bEnterActionsBroken{ false }
    {
    }

    void TriggerComponent::onBeginPlay()
    {
        Component::onBeginPlay();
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
        if ( _cooldown > 0.0f )
            (void)registerSubTick( TickGroup::DuringPhysics, kCooldownSubTickID, TickPhase::Normal );
        else
            (void)unregisterSubTick( kCooldownSubTickID );
    }

    void TriggerComponent::onSubTick( uint32 subTickID, TickContext& context )
    {
        Component::onSubTick( subTickID, context );
        if ( subTickID == kCooldownSubTickID )
        {
            _cooldownLeft = MathUtil::max( 0.0f, _cooldownLeft - context.getDeltaTime().count() );
            return;
        }
        if ( subTickID != kDistanceSubTickID )
            return;
        if ( isActive() == false )
        {
            _bActivatorInside = false; // 꺼진 볼륨(꺼진 컴포넌트가 틱을 받는 구성이어도)은 재지 않고 안의 활성자를 내보낸다
            return;
        }
        const GameObjectManager& manager = context.getManager();
        if ( _spawnInside == TriggerSpawnInside::Ignore )
            _spawnWindow.advance( manager );                                              // 거리 판정의 나타남 창(`isSampledSpawnEntry`)
        const bool bSpentHere        = _bOnce && _progressFlag.empty() && _fireCount > 0; // 플래그로 적는 볼륨은 활성자마다 다를 수 있어(플레이어별 기록) 계속 잰다
        const bool bNothingToMeasure = _radius <= 0.0f || bSpentHere;
        if ( bNothingToMeasure )
            return;
        const GameObject*     pOwner     = getOwner();
        const GameObject*     pActivator = manager.resolveGameObject( _activator );
        const SceneComponent* pSelf      = pOwner != nullptr ? pOwner->getPrimarySceneComponent() : nullptr;
        const SceneComponent* pOther     = pActivator != nullptr ? pActivator->getPrimarySceneComponent() : nullptr;
        if ( pSelf == nullptr || pOther == nullptr || pActivator->isActiveInHierarchy() == false )
        {
            _bActivatorInside = false; // 활성자가 사라졌거나 꺼졌다(파괴 · 로그아웃 · 비활성) — 나간 것이다. 다시 생겨 안이면 들어오는 순간이 된다
            return;
        }
        const bool bInside  = float3::getDistance( pSelf->getWorldPosition(), pOther->getWorldPosition() ) <= _radius;
        const bool bEntered = bInside && _bActivatorInside == false;
        _bActivatorInside   = bInside;
        // 나타남의 진입을 받지 않는 볼륨은 안에 있는 것으로만 적는다 — 나갔다 다시 들어올 때 들어온 것이다.
        const bool bSpawnIgnored = bEntered && _spawnInside == TriggerSpawnInside::Ignore && _spawnWindow.isSampledSpawnEntry( manager, *pActivator );
        if ( bEntered == false || bSpawnIgnored )
            return;
        context.deferPostTickOnComponent( *this, []( TriggerComponent& volume, GameObjectManager& deferredManager )
        { (void)volume.activate( deferredManager.resolveGameObject( volume._activator ) ); } );
    }

    void TriggerComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        _overlapSubscription    = GameObjectEvents::listen<&TriggerComponent::handleOverlapBegin>( *this, &GameObjectEvents::_overlapBegin );
        _overlapEndSubscription = GameObjectEvents::listen<&TriggerComponent::handleOverlapEnd>( *this, &GameObjectEvents::_overlapEnd );
        compileEnterActions();
    }

    void TriggerComponent::compileEnterActions()
    {
        _listEnterCall.clear();
        _bEnterActionsBroken = false;
        StringBuilder<constant::buffer::kMax256> sourceNameBuilder;
        sourceNameBuilder.appendFormat( "volume '%#'", getOwner() != nullptr ? getOwner()->getName().c_str() : "?" );
        for ( const string_view token : StringUtil::split( _onEnter, ";", StringSplitOptions{ true, true } ) )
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

    void TriggerComponent::setCooldown( float32 seconds )
    {
        _cooldown = MathUtil::max( 0.0f, seconds );
        if ( hasBegunPlay() )
            refreshSubTicks(); // 시작 전이면 `onBeginPlay` 가 둔다
    }

    bool TriggerComponent::setEnterActions( string_view text )
    {
        _onEnter = string( text );
        compileEnterActions();
        return _bEnterActionsBroken == false;
    }

    bool TriggerComponent::onVolumeActivated( const GameObject& activator )
    {
        (void)activator;
        return true; // 바탕은 제 일이 없다 — 발동은 진입 동작이 정한다
    }

    bool TriggerComponent::runEnterActions( const GameObject& activator ) const
    {
        if ( _listEnterCall.empty() )
            return true;
        GameObject* const pTarget = resolveMutableActivator( activator );
        const GameObject* pOwner  = getOwner();
        if ( pTarget == nullptr || pOwner == nullptr )
            return false;
        const ActionSource source{ hashed_string( pOwner->getName().c_str() ), pOwner->getHandle() };
        ActionContext      actionContext;
        actionContext._world.set<ActionTargetSlot>( pTarget );
        actionContext._world.set<ActionSourceSlot>( &source );
        actionContext._pOwner = pTarget;
        bool bDone            = false;
        for ( const GameActionCall& call : _listEnterCall )
        {
            // 실패(받는 쪽 계약 없음 · 이 월드의 판정 자리 아님)는 추적(ActionTrace)이 남긴다 — 다음 동작은 그대로 부른다(지역 모듈과 같다).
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
        // 나타남의 진입을 받지 않는 볼륨 — 이 쌍의 다음 진입은 이탈 뒤에만 오므로(트리거 계약) 따로 기억할 것이 없다.
        const GameObjectManager* pManager = getOwner() != nullptr ? getOwner()->getManager() : nullptr;
        if ( _spawnInside == TriggerSpawnInside::Ignore && pManager != nullptr && _spawnWindow.isOverlapSpawnEntry( *pManager, overlap ) )
            return;
        (void)activate( overlap._pOther );
    }

    void TriggerComponent::onOwnerActiveInHierarchyChanged()
    {
        Component::onOwnerActiveInHierarchyChanged();
        // 꺼진 볼륨은 안의 활성자를 내보낸다 — 다시 켜면 안에 있는 활성자가 들어오는 순간이 된다(물리 트리거가 몸을 놓고 다시 얹는 것과 같다). 다시 켜짐은 나타남이다.
        _bActivatorInside = false;
        markAppeared();
    }

    void TriggerComponent::onPropertyChanged( hashed_string propertyName )
    {
        Component::onPropertyChanged( propertyName );
        if ( propertyName == getActivePropertyName() )
        {
            _bActivatorInside = false; // 컴포넌트를 끄고 켜도 위와 같다
            markAppeared();
        }
        if ( ( propertyName == hashed_string( "_radius" ) || propertyName == hashed_string( "_cooldown" ) ) && hasBegunPlay() )
            refreshSubTicks();
        if ( propertyName == hashed_string( "_onEnter" ) )
            compileEnterActions();
    }

    bool TriggerComponent::hasFired() const
    {
        if ( _fireCount > 0 )
            return true;
        const GameFlags* pFlags = _progressFlag.empty() ? nullptr : findProgressFlags( nullptr );
        return pFlags != nullptr && pFlags->hasFlag( _progressFlag );
    }

    bool TriggerComponent::activate( const GameObject* pActivator )
    {
        // 진행 플래그가 없으면 한 번은 이 볼륨의 발동 수로, 있으면 그 플래그로 정한다(플레이어별 기록이면 활성자마다 따로).
        if ( pActivator == nullptr || ( _bOnce && _progressFlag.empty() && _fireCount > 0 ) || hasActivationAuthority() == false )
            return false;
        if ( _bEnterActionsBroken || _cooldownLeft > 0.0f )
            return false;
        if ( hasActivatorTag( *pActivator ) == false )
            return false;
        GameFlags* pFlags = _progressFlag.empty() ? nullptr : findProgressFlags( pActivator );
        if ( _progressFlag.empty() == false && pFlags == nullptr )
            return false; // 오류는 찾기가 남겼다 — 진행을 적을 곳이 없으면 일하지 않는다(볼륨의 발동 수로 대신하지 않는다)
        if ( _bOnce && pFlags != nullptr && pFlags->hasFlag( _progressFlag ) )
            return false; // 이미 지난 진행(세이브에서 돌아온 플래그 · 같은 플래그의 다른 볼륨)
        if ( onVolumeActivated( *pActivator ) == false || runEnterActions( *pActivator ) == false )
            return false;
        ++_fireCount;
        _cooldownLeft = _cooldown;
        if ( pFlags != nullptr )
            (void)pFlags->addFlag( _progressFlag, 1 );
        return true;
    }

    bool TriggerComponent::hasActivatorTag( const GameObject& object ) const
    {
        return _activatorTag.isValid() == false || object.hasTag( _activatorTag );
    }

    GameObject* TriggerComponent::resolveMutableActivator( const GameObject& activator ) const
    {
        GameObject* const        pOwner   = getOwner();
        GameObjectManager* const pManager = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        return pManager != nullptr ? pManager->resolveGameObject( activator.getHandle() ) : nullptr;
    }

    void TriggerComponent::setProximity( GameObjectHandle activator, float32 radius )
    {
        _activator = activator;
        _radius    = radius;
        if ( hasBegunPlay() )
            refreshSubTicks(); // 시작 전이면 `onBeginPlay` 가 둔다
    }

    void TriggerComponent::resetActivation( TagID activatorTag )
    {
        _activatorTag     = activatorTag;
        _fireCount        = 0;
        _bActivatorInside = false;
    }

    bool TriggerAuthorityRule::hasAuthority( TriggerAuthority authority, const GameObjectManager& manager )
    {
        if ( authority == TriggerAuthority::Local )
            return true;
        // 서버 판정 — 클라이언트 월드도 같은 트리거 계약으로 진입을 내지만 일하지 않는다(서버가 낸 결과를 복제로 받는다).
        return manager.getSubsystem<SceneNetLinkSubsystem>().hasAuthority();
    }

    bool TriggerComponent::hasActivationAuthority() const
    {
        const GameObject*        pOwner   = getOwner();
        const GameObjectManager* pManager = pOwner != nullptr ? pOwner->getManager() : nullptr;
        return pManager == nullptr || TriggerAuthorityRule::hasAuthority( _authority, *pManager ); // 월드 밖(등록 전)은 넷 링크가 없는 것과 같다
    }

    GameFlags* TriggerComponent::findProgressFlags( const GameObject* pActivator ) const
    {
        (void)pActivator; // 바탕은 세션 기록이다 — 플레이어별 기록은 파생이 고른다(`SequenceTriggerComponent::_audience`)
        const GameObject* pOwner = getOwner();
        GameFlags*        pFlags = IGameFlagsOwner::findOpen( pOwner != nullptr ? pOwner->getManager() : nullptr ); // 감시 값 `Session.Flag` 와 같은 월드 상태(씬에 하나)
        if ( pFlags == nullptr )
        {
            SW_LOG_ERROR_ID( "Trigger.ProgressFlagNoSession", "Trigger '%#' records progress flag '%#' but the scene has no open GameStateComponent - it does nothing",
                             pOwner != nullptr ? pOwner->getName().c_str() : "?", _progressFlag.c_str() );
        }
        return pFlags;
    }

    void TriggerComponent::markAppeared()
    {
        const GameObjectManager* pManager = getOwner() != nullptr ? getOwner()->getManager() : nullptr;
        if ( pManager != nullptr )
            _spawnWindow.markAppeared( *pManager );
    }
} // namespace sw
