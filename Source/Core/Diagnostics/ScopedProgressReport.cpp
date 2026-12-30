#include "pch.h"

#include "Core/Diagnostics/ScopedProgressReport.h"

#include "Core/Log/Logger.h"
#include "Core/Time/MonotonicClock.h"

namespace sw
{
    ScopedProgressReport::ScopedProgressReport( string what )
        : _what{ std::move( what ) }
        , _start{ MonotonicClock::now() }
        , _bDone{ SW_FALSE }
        , _thread{ ThreadCreationKey{}, "ProgressReport", &ScopedProgressReport::run, this }
    {
    }

    ScopedProgressReport::~ScopedProgressReport()
    {
        {
            const scoped_lock<mutex> lock{ _mutex };
            _bDone = SW_TRUE;
        }
        _cv.notify_one();
        _thread.join();
    }

    void ScopedProgressReport::run()
    {
        unique_lock<mutex> lock{ _mutex };
        while ( _cv.wait_for( lock, kInterval.toWaitChrono(), [this]() SW_REQUIRES_LOCK( _mutex )
        { return _bDone == SW_TRUE; } ) == false )
        {
            const Duration elapsed = MonotonicClock::now() - _start;
            lock.unlock(); // 잎 잠금 — 로그는 놓고 쓴다
            SW_LOG_INFO_ID( "ProgressReport.StillWorking", "%# still running after %# s", _what.c_str(), elapsed.toMilliseconds() / constant::time::kMillisecondsPerSecond );
            lock.lock();
        }
    }
} // namespace sw
