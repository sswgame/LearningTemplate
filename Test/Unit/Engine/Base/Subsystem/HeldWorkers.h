/**
 * @file HeldWorkers.h
 * @brief 엔진 작업 풀의 워커를 모두 붙들어, 요청한 백그라운드 로드가 시작하지 못하게 하는 테스트 도우미입니다.
 */
#pragma once
#include "Core/Base/atomic.h"
#include "Core/Concurrency/thread.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"

namespace sw::test
{
    /** @struct HeldWorkers @brief 사는 동안 엔진 워커를 모두 붙들어, 그사이 요청한 읽기가 끝나지 않게 합니다. 사라질 때 놓고 남은 태스크를 끝냅니다. */
    struct HeldWorkers
    {
        TaskSubsystem& _taskSubsystem;
        atomic<uint32> _heldCount{ 0 };
        atomic<bool>   _bRelease{ false };

        HeldWorkers()
            : _taskSubsystem{ engine::EngineScopeUtil::getSubsystem<TaskSubsystem>() }
        {
            const uint32 workerCount = _taskSubsystem.getWorkerCount();
            SW_EXPECT_TRUE( workerCount > 0 );
            for ( uint32 index = 0; index < workerCount; ++index )
            {
                TaskHandle holder = _taskSubsystem.emplaceTask( "HoldWorker", SW_DELEGATE_LAMBDA( TaskDelegate, [this]()
                {
                    _heldCount.fetch_add( 1, std::memory_order_acq_rel );
                    while ( _bRelease.load( std::memory_order_acquire ) == false )
                    {
                        ThreadUtil::yield();
                    }
                } ) );
                holder.submit();
            }
            SW_EXPECT_TRUE( TestRunner::waitUntil( [this, workerCount]()
            { return _heldCount.load( std::memory_order_acquire ) == workerCount; } ) );
        }
        ~HeldWorkers()
        {
            release();
            _taskSubsystem.waitAll( "HeldWorkers" );
        }
        HeldWorkers( const HeldWorkers& )            = delete;
        HeldWorkers& operator=( const HeldWorkers& ) = delete;

        /** @brief 워커를 놓습니다. 밀린 일을 부른 스레드가 돕지 않게 기다리지 않는다 — 소멸자가 기다린다. */
        void release() { _bRelease.store( true, std::memory_order_release ); }
    };
} // namespace sw::test
