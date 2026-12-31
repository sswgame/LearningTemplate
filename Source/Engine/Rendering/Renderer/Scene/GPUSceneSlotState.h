/**
 * @file GPUSceneSlotState.h
 * @brief GPUScene 칸 순 사본(`GPUSceneSlotBuffer`)과 움직임 기록(`GPUInstanceMotionHistory`)을 스냅샷에 맞추는 워커 일입니다.
 * @details 기록이 비교를 끝낸 사본을 읽으므로 둘은 한 일로 차례대로 돈다(언리얼 GPUScene 갱신 태스크 · 유니티 잡). 두 형식은 스레드를 모른다.
 *          렌더 스레드는 넘기고 돌아와 라이트 · 첨부를 준비하고, 결과를 읽거나 버리는 함수가 스스로 기다린다.
 */
#pragma once
#include "Core/Container/vector.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Rendering/Renderer/Scene/GPUInstanceMotionHistory.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneSlotBuffer.h"
#include "Engine/World/Object/GameObject/Tick/FrameJob.h"

namespace sw
{
    /** @class GPUSceneSlotState @brief 파일 머리말 참고. 넘기기 · 읽기는 렌더 스레드 하나만 합니다. */
    class SW_API GPUSceneSlotState
    {
    public:
        /**
         * @brief 칸 순 사본을 @p snapshot 에 맞추고 움직임 기록을 한 걸음 나아가게 하는 일을 워커에 넘깁니다. 그리는 스냅샷마다 한 번 부른다. 앞 일이 돌고 있으면 먼저 기다린다.
         * @param snapshot 인스턴스 배열과 바뀐 칸 구간을 `wait` 까지 빌립니다. 그 전에 옮기거나 놓지 않는다.
         * @param bContentChanged 거짓이면 사본은 그대로 두고 기록만 나아간다(멈춘 물체의 지난 행렬이 이번 것이 된다).
         */
        void launchUpdate( const GPUSceneSnapshot& snapshot, bool bContentChanged );
        /** @brief 넘긴 일을 기다립니다. 빌려준 스냅샷을 옮기거나 놓기 전에 부릅니다. */
        void wait() const { _job.wait(); }
        /** @brief 칸 순 사본입니다(`GPUSceneSlotBuffer::getSlots`). */
        const vector<GPUInstance>& getSlots() const;
        /** @brief 칸 순 사본의 올리지 않은 바뀐 칸입니다(`GPUSceneSlotBuffer::getDirtySlots`). */
        GPUSceneDirtySlots& getDirtySlots();
        /** @brief 지난번 그린 월드 행렬의 기록입니다. 다음 `launchUpdate` 뒤에는 다시 이 함수로 얻는다. */
        GPUInstanceMotionHistory&       getMotionHistory();
        const GPUInstanceMotionHistory& getMotionHistory() const;
        /** @brief 기다린 뒤 사본과 기록을 모두 버립니다(씬을 비울 때). */
        void reset();

    private:
        /** @brief 넘긴 일의 몸통입니다(워커). 읽는 것은 빌린 스냅샷, 쓰는 것은 아래 멤버뿐이다. */
        void runUpdate();

    private:
        GPUSceneSlotBuffer       _slotBuffer;
        GPUInstanceMotionHistory _motionHistory;
        vector<uint32>           _listChangedSlot; ///< 사본이 이번에 바꾼 칸(스크래치 — `GPUSceneSlotBuffer::takeChangedSlots`)
        const GPUSceneSnapshot*  _pSnapshot{ nullptr };
        uint8                    _bContentChanged{ SW_FALSE };
        mutable FrameJob         _job{ "GPUSceneSlotState" }; ///< 위 멤버를 읽고 쓴다 — 마지막에 선언해 먼저 소멸(대기)한다
    };
} // namespace sw
