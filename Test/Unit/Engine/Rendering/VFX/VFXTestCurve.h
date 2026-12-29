#pragma once

#include "Engine/Rendering/VFX/VFXEffectDef.h"

namespace sw::test
{
    /** @brief 방출기 테스트의 수명 곡선(크기 · 색 네 채널)입니다. 검증이 키를 하나 이상 요구하므로 테스트마다 채운다. */
    struct VFXTestCurve
    {
        /** @brief 시각 0 에 키 하나(@p value)만 둔 평평한 곡선입니다. */
        static FloatCurve make( float32 value )
        {
            FloatCurve curve;
            curve._listKey.push_back( makeKey( 0.0f, value ) );
            return curve;
        }

        /** @brief 시각 0 의 @p firstValue 에서 시각 1 의 @p lastValue 로 가는 키 둘의 곡선입니다. */
        static FloatCurve make( float32 firstValue, float32 lastValue )
        {
            FloatCurve curve;
            curve._listKey.push_back( makeKey( 0.0f, firstValue ) );
            curve._listKey.push_back( makeKey( 1.0f, lastValue ) );
            return curve;
        }

        /** @brief @p emitter 의 크기 · 색 네 채널 곡선을 모두 @p curve 로 둡니다. */
        static void setOverLife( VFXEmitterDef& emitter, const FloatCurve& curve )
        {
            emitter._sizeOverLife         = curve;
            emitter._colorOverLife._red   = curve;
            emitter._colorOverLife._green = curve;
            emitter._colorOverLife._blue  = curve;
            emitter._colorOverLife._alpha = curve;
        }

    private:
        static FloatCurveKey makeKey( float32 time, float32 value )
        {
            FloatCurveKey key;
            key._time  = time;
            key._value = value;
            return key;
        }
    };
} // namespace sw::test
