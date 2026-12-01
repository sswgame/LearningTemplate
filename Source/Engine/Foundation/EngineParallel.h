/**
 * @file EngineParallel.h
 * @brief 엔진 코드가 쓰는 포크-조인 병렬 도우미입니다. 서비스가 연결돼 있으면 잡으로, 아니면 현재 스레드에서 돌립니다.
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Foundation/EngineSubsystems.h"

namespace sw
{
    namespace engine
    {
        /**
         * @brief 엔진 코드의 병렬 for 입구입니다. 엔진의 작업 풀을 넣어 `TaskSubsystem::parallelFor` 를 부릅니다(본문 모양 · 나누는 방식은 그쪽 그대로).
         * @details 병렬 시스템 하나의 모양은 "상태를 가진 시스템 타입 + 이 호출 + 매니저 단계 한 줄" 입니다(트랜스폼 플러시 · 씬 수집 · 제자리 갱신).
         *          스테이지를 만들고 기다리는 코드를 시스템마다 다시 쓰지 마십시오. 서비스가 아직 연결되지 않은 곳(테스트 초기 · 도구)에서는 풀 없이 불러
         *          현재 스레드가 한 번에 돈다. 항목 비용을 모르면 `ParallelSchedule::byCost()`, 알면 `serialBelow( n )` 입니다. 디스패치 최소 비용(잠든 풀 ~34 us,
         *          워커가 깨어 있으면 ~7 us)보다 작은 일은 나누면 오히려 느려집니다. 워커는 컨테이너를 만지지 말고 포인터 · 출력 칸만 받으십시오.
         */
        template <typename... Args>
        void parallelFor( Args&&... args )
        {
            TaskSubsystem::parallelFor( isEveryEngineSubsystemBound() ? &getSubsystem<TaskSubsystem>() : nullptr, std::forward<Args>( args )... );
        }

        /**
         * @brief 병렬 본문이 스레드마다 하나씩 쓰는 스크래치 슬롯의 수입니다. 워커마다 하나, 기다리면서 돕는 워커 아닌 스레드
         *        몫 몇 개입니다.
         * @details 잡마다 스크래치를 만들면 프레임당 청크 수만큼 할당합니다. 슬롯 배열을 이 크기로 한 번 잡아 두고, 본문이
         *          `getParallelScratchSlot()` 으로 자기 칸을 찾습니다. 돕는 스레드가 메인 하나만이 아니라는 것(렌더 · 로더도
         *          기다리며 돕습니다)은 `TaskSubsystem::getScratchSlotCount` 주석에 있습니다.
         */
        inline uint32 getParallelScratchSlotCount()
        {
            return isEveryEngineSubsystemBound() ? getSubsystem<TaskSubsystem>().getScratchSlotCount() : 1;
        }

        /**
         * @brief 지금 스레드가 작업 풀의 워커이면 true 입니다(서비스가 없으면 false).
         * @details "메인 스레드 전용" 정적 칸(창 · 입력 · 에디터 UI 초기화)이 `SW_ASSERT( engine::isOnPoolWorker() == false )` 로 근거를 코드에 둔다.
         *          창 메시지는 OS 가 창을 만든 스레드에서만 주고, 엔진이 다른 스레드를 만드는 길은 작업 풀뿐이라 이 한 검사가 "동시 첫 호출 없음" 을 지킨다.
         */
        inline bool isOnPoolWorker()
        {
            return isEveryEngineSubsystemBound() && getSubsystem<TaskSubsystem>().isWorkerThread();
        }

        /** @brief 지금 스레드의 스크래치 슬롯입니다. 워커면 그 번호, 아니면 그 스레드가 처음 물을 때 받은 고유한 도우미 칸입니다. */
        inline uint32 getParallelScratchSlot()
        {
            if ( isEveryEngineSubsystemBound() == false )
                return 0;
            return getSubsystem<TaskSubsystem>().getCurrentThreadScratchSlot();
        }
    } // namespace engine
} // namespace sw
