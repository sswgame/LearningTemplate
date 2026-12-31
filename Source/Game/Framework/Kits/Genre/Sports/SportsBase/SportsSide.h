/**
 * @file SportsSide.h
 * @brief 두 팀 경기의 팀 번호입니다. 점수판(`MatchState`)의 팀 번호와 같습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

namespace sw
{
    /** @struct SportsSide @brief 안방 0, 원정 1 입니다. */
    struct SportsSide
    {
        static constexpr int32 kHome  = 0; ///< 이 화면의 사람이 모는 팀이다
        static constexpr int32 kAway  = 1;
        static constexpr int32 kCount = 2;

        static constexpr int32 getOther( int32 side ) { return kAway - side; }
    };
} // namespace sw
