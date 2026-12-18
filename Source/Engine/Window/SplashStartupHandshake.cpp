#include "pch.h"

#include "Engine/Window/SplashStartupHandshake.h"

#include "Core/Base/Duration.h"
#include "Core/Concurrency/ScopedLock.h"

namespace sw
{
    bool SplashStartupHandshake::report( const uint8 state )
    {
        bool bReported = false;
        {
            const ScopedLock<mutex> lock{ _mutex };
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

    bool SplashStartupHandshake::waitUntilReported( const Duration timeout, bool& outReady )
    {
        UniqueLock<mutex> lock{ _mutex };
        const bool        bReported = _condition.wait_for( lock, std::chrono::nanoseconds( timeout.toNanoseconds() ), [this]() SW_REQUIRES_LOCK( _mutex )
               { return _state != kPending; } );
        if ( bReported == false )
            _state = kFailed; // 뒤늦은 `markReady` 는 false 를 받는다
        outReady = _state == kReady;
        return bReported;
    }
} // namespace sw
