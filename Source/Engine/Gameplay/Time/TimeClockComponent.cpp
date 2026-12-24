#include "pch.h"

#include "Engine/Gameplay/Time/TimeClockComponent.h"

#include "Core/Log/Logger.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

namespace sw
{
    TimeClockComponent::TimeClockComponent( GameObject& owner )
        : Component{ owner }
        , _selfPause{}
        , _othersPause{}
    {
    }

    void TimeClockComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        _pManager = &manager;
    }

    void TimeClockComponent::onUnregister( GameObjectManager& manager )
    {
        releaseClock();
        _pManager = nullptr;
        Component::onUnregister( manager );
    }

    void TimeClockComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( _pManager == nullptr || _clock != SceneTimeClocks::kInheritClock )
            return;
        _localTime = Duration::zero();
        _clock     = _pManager->getTimeClocks().addClock( computeParentClock() );
        getOwner().setTimeClock( _clock );
        applyToClock();
    }

    void TimeClockComponent::onEndPlay()
    {
        releaseClock();
        Component::onEndPlay();
    }

    void TimeClockComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        _localTime += Duration::fromSeconds( context.getDeltaTime().count() );
        if ( _clock == SceneTimeClocks::kInheritClock )
            return;
        // 시작 뒤에 부모를 바꿨으면 시계의 부모도 옮긴다. 시계 트리는 틱 밖에서만 바꾼다.
        const SceneTimeClocks& clocks = static_cast<const GameObjectManager*>( _pManager )->getTimeClocks();
        if ( clocks.getParent( _clock ) != computeParentClock() )
        {
            context.deferPostTickOnComponent( *this, []( TimeClockComponent& self )
            { self.applyToClock(); } );
        }
    }

    void TimeClockComponent::onStateApplied( bool bRestored )
    {
        Component::onStateApplied( bRestored );
        applyToClock();
    }

    void TimeClockComponent::onPropertyChanged( hashed_string propertyName )
    {
        Component::onPropertyChanged( propertyName );
        applyToClock();
    }

    bool TimeClockComponent::setTimeScale( float32 scale )
    {
        const bool bInRange = SceneTimeClocks::kMinScale <= scale && scale <= SceneTimeClocks::kMaxScale;
        if ( bInRange == false )
            return false;
        _timeScale = scale;
        applyToClock();
        return true;
    }

    void TimeClockComponent::setPaused( bool bPaused )
    {
        _bPaused = bPaused ? SW_TRUE : SW_FALSE;
        applyToClock();
    }

    void TimeClockComponent::setStopOthers( bool bStopOthers )
    {
        _bStopOthers = bStopOthers ? SW_TRUE : SW_FALSE;
        applyToClock();
    }

    float32 TimeClockComponent::getEffectiveScale() const
    {
        if ( _clock == SceneTimeClocks::kInheritClock )
            return 1.0f;
        return static_cast<const GameObjectManager*>( _pManager )->getTimeClocks().computeScale( _clock );
    }

    uint16 TimeClockComponent::computeParentClock() const
    {
        const bool bUnderWorld = _bIgnoreGroup == SW_TRUE || _bStopOthers == SW_TRUE;
        if ( bUnderWorld )
            return SceneTimeClocks::kWorldClock;
        const GameObject* pParent = getOwner().getParent();
        return pParent != nullptr ? pParent->getTimeClock() : SceneTimeClocks::kDefaultGroupClock;
    }

    void TimeClockComponent::applyToClock()
    {
        if ( _clock == SceneTimeClocks::kInheritClock )
            return;
        SceneTimeClocks& clocks = _pManager->getTimeClocks();
        if ( clocks.setScale( _clock, _timeScale ) == false )
            SW_LOG_ERROR_ID( "TimeClock.BadScale", "'%#' 의 시간 배속 %# 은 범위 밖이라 받지 않는다", getOwnerName().c_str(), _timeScale );
        if ( clocks.setParent( _clock, computeParentClock() ) == false )
            SW_LOG_ERROR_ID( "TimeClock.BadParent", "'%#' 의 시계 부모를 옮기지 못했다(순환)", getOwnerName().c_str() );
        if ( _bPaused == SW_TRUE && _selfPause.isActive() == false )
            _selfPause = clocks.addPauseRequest( _clock );
        else if ( _bPaused == SW_FALSE )
            _selfPause.reset();
        if ( _bStopOthers == SW_TRUE && _othersPause.isActive() == false )
            _othersPause = clocks.addPauseRequest( SceneTimeClocks::kDefaultGroupClock );
        else if ( _bStopOthers == SW_FALSE )
            _othersPause.reset();
    }

    void TimeClockComponent::releaseClock()
    {
        _selfPause.reset();
        _othersPause.reset();
        if ( _clock == SceneTimeClocks::kInheritClock )
            return;
        getOwner().setTimeClock( SceneTimeClocks::kInheritClock );
        _pManager->getTimeClocks().removeClock( _clock );
        _clock = SceneTimeClocks::kInheritClock;
    }
} // namespace sw
