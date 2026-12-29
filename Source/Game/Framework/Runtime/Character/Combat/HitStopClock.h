/**
 * @file HitStopClock.h
 * @brief 히트스톱(타격 순간의 멈춤)을 걸음 수로 세는 시계입니다. 전투 시뮬레이션이 상태 칸으로 듭니다.
 * @details 고정 걸음 시뮬레이션은 남은 걸음을 세고 리플레이 · 롤백이 그 수를 싣습니다. 씬 시계(`SceneTimeClocks`)는 프레임 시간이라 걸음 결정성에 쓰지 않습니다
 *          (언리얼 격투 게임의 hitstop 프레임, 유니티 `Time.timeScale` 히트스톱은 결정적이지 않다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"
#include "Core/Time/Duration.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct HitStopClock
     * @brief 남은 멈춤 걸음 하나를 셉니다. 겹치면 더 긴 것이 남습니다.
     */
    REFLECT()
    struct SW_GAME_API HitStopClock
    {
        REFLECT_BODY();

        PROPERTY( Min = 0 )
        int32 _remaining{ 0 };

        /** @brief @p length 가 걸음 길이 @p stepSeconds 로 몇 걸음인지입니다(모자란 걸음은 올립니다). */
        static int32 computeFrames( Duration length, float32 stepSeconds )
        {
            return MathUtil::roundToIntClamped<int32>( MathUtil::ceil( length.toSecondsFloat32() / stepSeconds - MathUtil::kCoarseEpsilon ) );
        }

        /** @brief 멈춤을 겁니다. 남은 것보다 길 때만 늘리고 true 입니다. */
        bool request( int32 frames )
        {
            if ( frames <= _remaining )
                return false;
            _remaining = frames;
            return true;
        }
        /** @brief 걸음 하나를 씁니다. 그 걸음이 멈춘 걸음이면 true 입니다. */
        bool consumeFrame()
        {
            if ( _remaining <= 0 )
                return false;
            --_remaining;
            return true;
        }
        bool  isActive() const { return _remaining > 0; }
        int32 getRemaining() const { return _remaining; }
        void  clear() { _remaining = 0; }
    };
} // namespace sw
