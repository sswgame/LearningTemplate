#include "pch.h"

#include "Framework/HostFrameTestRun.h"

#include "Core/Concurrency/scoped_lock.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/thread.h"
#include "Core/Concurrency/condition_variable.h"

#include "Framework/TestStepContext.h"
#include "Framework/ThreadTestAccess.h"

namespace sw::test
{
    /**
     * @struct HostFrameTestRun::State
     * @brief 실행기 스레드와 호스트 스레드가 주고받는 칸입니다. 맡긴 본문(`_bPending`)이 있는 동안은 호스트만, 없는 동안은 실행기만 돈다.
     */
    struct HostFrameTestRun::State
    {
        mutex                       _mutex;
        condition_variable _changed;
        TestHostCall _pendingCall   SW_GUARDED_BY( _mutex ){};
        TestStep _pendingWait       SW_GUARDED_BY( _mutex ){ TestStep::Continue };
        bool _bPending              SW_GUARDED_BY( _mutex ){ false }; ///< NOLINT(sw-bool-flag): 조건 변수가 잠금 아래 읽는 값이다 — 비트필드는 잠금 계약 주석을 달 수 없다
        bool _bFinished             SW_GUARDED_BY( _mutex ){ false }; ///< NOLINT(sw-bool-flag): 위와 같다
        bool _bCancelled            SW_GUARDED_BY( _mutex ){ false }; ///< NOLINT(sw-bool-flag): 위와 같다
        bool _bPassed               SW_GUARDED_BY( _mutex ){ false }; ///< NOLINT(sw-bool-flag): 위와 같다
        thread                      _thread;                          ///< 마지막에 둔다 — 다른 칸이 다 선 뒤에 시작하고, 먼저 합류한다

        /** @brief 실행기 스레드의 호스트 프레임 디스패처입니다. 본문을 맡기고 호스트가 부를 때까지 기다린다. 실행을 거뒀으면 false 입니다. */
        bool handOff( TestStep wait, const TestHostCall& call )
        {
            unique_lock<mutex> lock{ _mutex };
            if ( _bCancelled )
                return false;
            _pendingCall = call;
            _pendingWait = wait;
            _bPending    = true;
            _changed.notify_all();
            _changed.wait( lock, [this]() SW_REQUIRES_LOCK( _mutex )
            { return _bPending == false || _bCancelled; } );
            const bool bCalled = _bPending == false;
            _bPending          = false;
            return bCalled;
        }

        /** @brief 실행기 스레드 본체입니다. */
        void run( TestRunParams params )
        {
            params._hostFrameDispatcher = Delegate<bool( TestStep, const TestHostCall& )>( [this]( TestStep wait, const TestHostCall& call )
            { return handOff( wait, call ); } );
            const bool        bPassed   = TestRunner::run( params );
            scoped_lock<mutex> lock{ _mutex };
            _bPassed   = bPassed;
            _bFinished = true;
            _changed.notify_all();
        }

        /** @brief 호스트 쪽에서 실행기가 본문을 맡기거나 끝날 때까지 기다립니다. */
        void waitForRunner( unique_lock<mutex>& lock ) SW_REQUIRES_LOCK( _mutex )
        {
            _changed.wait( lock, [this]() SW_REQUIRES_LOCK( _mutex )
            { return _bPending || _bFinished; } );
        }
    };

    HostFrameTestRun::HostFrameTestRun( TestRunParams params )
        : _pState{ make_unique<State>() }
    {
        State* const pState = _pState.get();
        pState->_thread     = thread( ThreadTestAccess::getKey(), "HostFrameTest", &State::run, pState, std::move( params ) );
        unique_lock<mutex> lock{ pState->_mutex };
        pState->waitForRunner( lock );
    }

    HostFrameTestRun::~HostFrameTestRun()
    {
        {
            scoped_lock<mutex> lock{ _pState->_mutex };
            _pState->_bCancelled = true;
            _pState->_changed.notify_all();
        }
        _pState->_thread.join();
    }

    optional<TestStep> HostFrameTestRun::findPendingWait() const
    {
        scoped_lock<mutex> lock{ _pState->_mutex };
        if ( _pState->_bPending == false )
            return nullopt;
        return _pState->_pendingWait;
    }

    void HostFrameTestRun::runPendingCall()
    {
        TestHostCall call{};
        {
            scoped_lock<mutex> lock{ _pState->_mutex };
            if ( _pState->_bPending == false )
                return;
            call = _pState->_pendingCall;
        }
        call.invoke(); // 잠금 밖 — 본문이 남긴 로그 · 단언은 실행기의 케이스 상태(자기 잠금)로 간다
        unique_lock<mutex> lock{ _pState->_mutex };
        _pState->_bPending = false;
        _pState->_changed.notify_all();
        _pState->waitForRunner( lock );
    }

    bool HostFrameTestRun::isFinished() const
    {
        scoped_lock<mutex> lock{ _pState->_mutex };
        return _pState->_bFinished;
    }

    bool HostFrameTestRun::hasPassed() const
    {
        scoped_lock<mutex> lock{ _pState->_mutex };
        return _pState->_bFinished && _pState->_bPassed;
    }
} // namespace sw::test
