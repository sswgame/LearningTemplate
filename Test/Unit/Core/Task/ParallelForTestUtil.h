/**
 * @file ParallelForTestUtil.h
 * @brief 병렬 for 를 실제 워커에 나눠 돌리는 테스트 도우미입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Task/TaskSubsystem.h"

#include "Framework/TestCaseRegistration.h"

#if defined( SW_SHIPPING )
    #error "ParallelForTestUtil.h is test-only"
#endif

namespace sw
{
    /** @struct ParallelForTestUtil @brief `ScopedParallelForWrapper` 에 거는 함수들입니다. */
    struct ParallelForTestUtil
    {
        /** @brief 병렬 for 를 워커 넷짜리 풀에서 항목마다 나눠 돌립니다. 단위 테스트에는 엔진 서브시스템이 없어 이 훅이 없으면 모두 한 스레드로 돈다. */
        static void runOnWorkers( TaskSubsystem* /*pTasks*/, uint32 count, const ParallelSchedule& /*schedule*/, const ParallelBlockDelegate& body )
        {
            TaskSubsystem pool;
            SW_EXPECT_TRUE( pool.initialize( 4u ) );
            TaskSubsystem::parallelFor( &pool, count, ParallelSchedule::serialBelow( 0 ), body );
        }
        /** @brief 병렬 for 를 부른 스레드에서 한 구간으로 돌립니다. 엔진 서브시스템이 붙은 실행에서는 훅 없는 쪽도 나뉠 수 있어, 견줄 직렬 결과는 이 훅으로 낸다. */
        static void runSerially( TaskSubsystem* /*pTasks*/, uint32 count, const ParallelSchedule& /*schedule*/, const ParallelBlockDelegate& body ) { body( 0, count ); }
    };
} // namespace sw
