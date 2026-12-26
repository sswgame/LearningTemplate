/**
 * @file GameFrameworkOverlapAccess.h
 * @brief GameFramework 런타임의 트리거 볼륨이 엔진의 겹침 사건 칸(`GameObjectEvents::_overlapBegin` · `_overlapEnd`)을 받는 곳입니다.
 * @details 엔진의 사건 묶음은 이 형식을 모르고 `PassKeyAccess<GameObjectEvents::OverlapListenKey>` 만 친구로 받는다. 어느 볼륨이 겹침을 듣는지는 아래 친구 목록이 정한다
 *          (`GameFrameworkSceneIterationAccess` 와 같은 꼴). 볼륨 이름을 엔진 헤더에 두면 엔진이 위 층 형식을 알게 된다.
 */
#pragma once
#include "Engine/World/Object/GameObject/GameObjectEvents.h"

namespace sw
{
    class TriggerComponent;
    class GimmickTriggerComponent;

    /** @struct GameFrameworkOverlapAccess @brief 아래 볼륨에게만 겹침 사건 칸을 냅니다. */
    struct GameFrameworkOverlapAccess : private PassKeyAccess<GameObjectEvents::OverlapListenKey>
    {
    private:
        friend class TriggerComponent;        // 활성자 볼륨의 바탕(진입 · 이탈 거름 한 벌)
        friend class GimmickTriggerComponent; // 꼴이 다르다: 안에 든 수 · 무게를 세는 점유 카운터라 진입 · 이탈을 둘 다 세고, 한 번 · 판정 자리가 없다

        static GameObjectEvents::OverlapEvent getOverlapBeginEvent() { return GameObjectEvents::getOverlapEvent( makeKey(), true ); }
        static GameObjectEvents::OverlapEvent overlapEnd() { return GameObjectEvents::getOverlapEvent( makeKey(), false ); }
    };
} // namespace sw
