#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"

namespace sw::test
{
    /** @brief 고정 걸음 테스트 진행입니다. @p seconds 를 걸음 @p step 으로 나눈 반올림 수만큼 걸음 함수를 부릅니다(대상 · 걸음마다 넣는 입력은 부르는 쪽이 정한다). */
    struct FixedStepTestRun
    {
        template <typename TStepFunction>
        static void run( float32 seconds, float32 step, TStepFunction&& stepFunction )
        {
            const int32 stepCount = MathUtil::roundToInt<int32>( seconds / step );
            for ( int32 stepIndex = 0; stepIndex < stepCount; ++stepIndex )
            {
                stepFunction();
            }
        }
    };
} // namespace sw::test
