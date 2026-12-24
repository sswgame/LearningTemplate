/**
 * @file KillStreak.h
 * @brief 죽지 않고 이어 간 처치 수의 규칙 하나입니다(콜 오브 듀티 연속 처치 보상 · 공격로 대전 현상금). 씬을 모르는 값 셈입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    /** @struct KillStreak */
    struct KillStreak
    {
        /** @brief 처치 하나를 셉니다. 이어 간 수를 돌려줍니다. */
        static int32 addKill( int32& inoutStreak ) { return ++inoutStreak; }

        /** @brief 죽었습니다. 끊긴 수를 돌려주고 0 으로 되돌립니다. */
        static int32 endStreak( int32& inoutStreak )
        {
            const int32 ended = inoutStreak;
            inoutStreak       = 0;
            return ended;
        }

        /** @brief 끊은 상대의 연속 처치 @p ended 에 거는 현상금입니다(@p capSteps 를 넘는 몫은 없다). */
        static int32 computeBounty( int32 ended, int32 goldPerStep, int32 capSteps ) { return goldPerStep * MathUtil::min( ended, capSteps ); }
    };
} // namespace sw
