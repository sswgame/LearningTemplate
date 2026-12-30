/**
 * @file MinigameNetSimulationMap.h
 * @brief 미니게임의 맵을 한 프로세스 재생(`NetSimulationHarness`)의 월드에 펼치는 도우미입니다. 미니게임을 돌리는 `<X>NetSimulationGame` 이 함께 쓴다.
 * @details 하니스는 EngineDev 에 있어 미니게임 정의(GameFramework)를 모른다.
 */
#pragma once
#include "Core/Container/string.h"

namespace sw
{
    class NetSimulationWorld;

    /** @struct MinigameNetSimulationMap @brief 미니게임 정의의 맵을 월드에 풉니다. */
    struct MinigameNetSimulationMap
    {
        /**
         * @brief 미니게임 @p minigame 의 정의 파일에 적힌 맵을 @p world 의 씬에 풀어 넣습니다(게임의 `createSession` 이 월드 내용을 만들 때).
         * @return 정의 · 맵을 읽고 풀었으면 true. 아니면 이유를 남기고 false 다(월드는 비거나 덜 찬 채로 남는다).
         */
        [[nodiscard]] static bool instantiate( NetSimulationWorld& world, string_view minigame );
    };
} // namespace sw
