/**
 * @file PersuasionPick.h
 * @brief 대화 속 설득 미니게임의 규칙과 동작(`persuade.pick`)의 칸입니다.
 * @details 접근 넷을 한 판에 한 번씩 고릅니다. 고를 때마다 몫(4 · 3 · 2 · 1)이 한 칸 돌고, 호감 변화는 상대의 반응(-2..2) x 그 접근의 몫입니다.
 *          상태는 월드 플래그 둘(호감 · 판)이라 대화 그래프의 Branch 가 바로 읽고 플래그와 함께 저장됩니다. 상대의 취향은 그래프의 Action 노드가 적습니다
 *          (엘더스크롤의 설득 바퀴에서 따온 규칙. 시간에 쫓기는 호감 감소와 뇌물은 넣지 않았다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/optional.h"

#include "Engine/Gameplay/Behavior/FlagName.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 설득 접근입니다. */
    ENUM()
    enum class PersuasionApproach : uint8
    {
        Admire = 0,
        Joke,
        Boast,
        Coerce
    };

    /** @brief 접근 한 번의 결과입니다. */
    struct SW_GAME_API PersuasionPick
    {
        static constexpr int32 kApproachCount   = 4;
        static constexpr int32 kDispositionSpan = 100; ///< 호감은 [-span, span]

        /** @brief 판 상태 @p round 에서 @p approach 를 고릅니다. 이번 판에 이미 쓴 접근이면 없음입니다. 넷을 다 쓰면 다음 판이 열립니다. */
        [[nodiscard]] static optional<PersuasionPick> make( int32 round, PersuasionApproach approach );

        int32 _round{ 0 }; ///< 다음 판 상태(아래 4 비트는 이번 판에 쓴 접근, 그 위는 지금까지 고른 수)
        int32 _share{ 0 }; ///< 이번 접근의 몫
    };

    /** @brief `persuade.pick` 의 칸입니다. */
    REFLECT()
    struct SW_GAME_API PersuadePickParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Flag that holds the listener's disposition" )
        FlagName _disposition{};
        PROPERTY( Required, Tooltip = "Flag that holds the persuasion round" )
        FlagName _round{};
        PROPERTY( Required, Tooltip = "Approach the player takes" )
        PersuasionApproach _approach{ PersuasionApproach::Admire };
        PROPERTY( Min = -2, Max = 2, Tooltip = "How the listener takes this approach" )
        int32 _reaction{ 1 };
    };
} // namespace sw
