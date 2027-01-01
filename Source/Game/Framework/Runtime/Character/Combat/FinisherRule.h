/**
 * @file FinisherRule.h
 * @brief 처형 연출을 걸 수 있는지와 분노 중의 회복(갓 오브 워 스파르탄 분노의 회복형)을 정하는 조절 값입니다. 분노 게이지 자체는 `AwakeningGauge` 입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 처형 규칙입니다. 비틀거리거나 체력이 문턱 아래인 적을 가까이에서만 처형합니다. */
    REFLECT()
    struct SW_GAME_API FinisherRule
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "An enemy at or below this health ratio can be finished" )
        float32 _healthRatio{ 0.25f };
        PROPERTY( Min = 0.0, Units = m, Meta = "Shape=None" )
        float32 _range{ 2.0f };
        PROPERTY( Min = 0.0, Tooltip = "Health restored by a finisher performed while enraged" )
        float32 _enragedHeal{ 25.0f };

        /** @brief 거리 @p distance 의 적(체력 비율 @p healthRatio, 비틀거림 @p bStaggered)을 처형할 수 있으면 true 입니다. 죽은 적(0 이하)은 아닙니다. */
        bool canFinish( float32 healthRatio, bool bStaggered, float32 distance ) const
        {
            const bool bOpen = bStaggered || healthRatio <= _healthRatio;
            return healthRatio > 0.0f && distance <= _range && bOpen;
        }
    };
} // namespace sw
