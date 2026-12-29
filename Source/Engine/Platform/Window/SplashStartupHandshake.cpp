#include "pch.h"

#include "Engine/Platform/Window/SplashStartupHandshake.h"

#include "Core/Concurrency/scoped_lock.h"
#include "Core/Time/Duration.h"

namespace sw
{
    bool SplashStartupHandshake::report( const uint8 state )
    {
        bool bReported = false;
        {
            const scoped_lock<mutex> lock{ _mutex };
            bReported = _state == kPending;
            if ( bReported )
                _state = state;
        }
        _condition.notify_all();
        return bReported;
    }

    bool SplashStartupHandshake::markReady()
    {
        return report( kReady );
    }

    void SplashStartupHandshake::markFailed()
    {
        (void)report( kFailed );
    }

    bool SplashStartupHandshake::waitUntilReported( const Duration timeout, bool& outbReady )
    {
        unique_lock<mutex> lock{ _mutex };
        const bool         bReported = _condition.wait_for( lock, timeout.toWaitChrono(), [this]() SW_REQUIRES_LOCK( _mutex )
        { return _state != kPending; } );
        if ( bReported == false )
            _state = kFailed; // 뒤늦은 `markReady` 는 false 를 받는다
        outbReady = _state == kReady;
        return bReported;
    }
} // namespace sw
