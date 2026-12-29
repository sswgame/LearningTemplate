/**
 * @file TaskSubsystemTestAccess.h
 * @brief 테스트가 `TaskSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Task/TaskSubsystem.h"

#if defined( SW_SHIPPING )
    #error "TaskSubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @brief 태스크 서브시스템의 비공개 워커 상태를 테스트만 읽는 접근 형식입니다(`TaskSubsystem` 의 friend). */
    struct TaskSubsystemTestAccess
    {
        /** @brief 태스크 안에서 완료 브로드캐스트를 기다리며 잠든(또는 잠들려는) 워커 수입니다 — 대기 테스트가 워커가 잠든 때를 사건으로 기다린다. */
        static uint32 getBroadcastParkedWorkerCount( const TaskSubsystem& tasks ) { return tasks._broadcastParkedWorkerCount.load( std::memory_order_seq_cst ); }
        /** @brief 할 일이 없어 유휴 비트를 올린 워커 수입니다 — 모든 워커가 큐를 보고 쉬는 때를 사건으로 기다린다. */
        static uint32 getIdleWorkerCount( const TaskSubsystem& tasks )
        {
            uint32 count = 0;
            for ( uint64 mask = tasks._idleWorkerMask.load( std::memory_order_seq_cst ); mask != 0; mask &= mask - 1 )
            {
                ++count;
            }
            return count;
        }
        static TaskHandle emplaceParallel( TaskSubsystem& self, string_view name, uint32 count, const ParallelTaskDelegate& delegate, TaskThreadAffinity affinity = TaskThreadAffinity::Any )
        {
            return self.emplaceParallelGroup( name, 0, count, nullptr, &delegate, affinity );
        }
        static void       waitTaskGroup( TaskSubsystem& self, const TaskGroupHandle& taskGroup ) { self.waitTaskGroup( taskGroup ); }
        static TaskHandle whenAll( TaskSubsystem& self, vector_reference<const TaskHandle> listTask, const TaskDelegate& continuation, TaskThreadAffinity affinity = TaskThreadAffinity::Any ) { return self.whenAll( listTask, continuation, affinity ); }
        static TaskHandle whenAny( TaskSubsystem& self, vector_reference<const TaskHandle> listTask, const TaskDelegate& continuation, TaskThreadAffinity affinity = TaskThreadAffinity::Any ) { return self.whenAny( listTask, continuation, affinity ); }
        static void       wakeSleepingWorkers( TaskSubsystem& self ) { self.wakeSleepingWorkers(); }
        static void       clear( TaskSubsystem& self ) { self.clear(); }
    };
} // namespace sw
