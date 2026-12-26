#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/TimedReaction.h"

namespace sw
{
    void TimedReaction::start( Duration delay )
    {
        _phase = TimedReactionPhase::Waiting;
        _remaining.start( delay );
    }

    void TimedReaction::open( Duration window )
    {
        _phase = TimedReactionPhase::Open;
        _remaining.start( window );
    }

    void TimedReaction::update( GameSeconds frameTime, Duration window )
    {
        if ( isActive() == false )
            return;
        (void)_remaining.update( frameTime ); // 기다림이 0 이면 끝난 걸음을 알리지 않으므로 isActive 로 본다
        if ( _remaining.isActive() )
            return;
        if ( isOpen() )
            cancel();
        else
            open( window );
    }

    bool TimedReaction::updateWithPress( GameSeconds frameTime, Duration window, bool bPressed )
    {
        update( frameTime, window );
        return bPressed && press();
    }

    bool TimedReaction::press()
    {
        const bool bCaught = isOpen();
        cancel();
        return bCaught;
    }

    void TimedReaction::cancel()
    {
        _phase = TimedReactionPhase::Idle;
        _remaining.clear();
    }

    float32 TimedReaction::getOpenRatio( Duration window ) const
    {
        return isOpen() ? 1.0f - _remaining.getProgress( window ) : 0.0f;
    }
} // namespace sw
