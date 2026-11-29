/**
 * curve_math.hlsli: 커브 구간 하나의 에르미트 식. C++ `FloatCurveKey::interpolateTo`(Engine/Curve/FloatCurve.cpp)와 GPU 입자 수명 커브(vfx_simulate.hlsl `evaluateCurve`)가
 * **같은 파일**을 컴파일한다(shading_math.hlsli 와 같은 길). 두 벌이면 CPU 방출기와 GPU 방출기의 크기 · 색이 갈린다.
 * 산술만 쓰고 내장 함수가 없어 C++ 는 다리 헤더 없이 바로 include 한다. 바깥 정의의 `static` 은 C++ 에서 `inline` 이어야 하므로 `SW_CURVE_MATH_DEFINITION` 이 고른다.
 * 비교(기억에 의존): 언리얼 FRichCurve 의 큐빅 구간 · 유니티 AnimationCurve 의 에르미트 구간과 같은 기저다.
 */

#ifndef SW_ENGINE_CURVEMATH_HLSLI
#define SW_ENGINE_CURVEMATH_HLSLI

#if defined( __cplusplus )
    #define SW_CURVE_MATH_DEFINITION inline // 헤더의 바깥 정의라 번역 단위마다 한 벌
namespace sw::shadermath
{
#else
    #define SW_CURVE_MATH_DEFINITION static // FXC 는 선언과 정의의 static 이 다르면 거절한다
#endif

    struct CurveMath
    {
        /// 에르미트 기저 h00 · p0 + h10 · dt · m0 + h01 · p1 + h11 · dt · m1. @p ratio 는 구간 안 비율(0 ~ 1), @p span 은 구간 길이(접선이 시간 단위라 곱한다).
        static float evaluateHermite( float fromValue, float leaveTangent, float toValue, float arriveTangent, float span, float ratio );
    };

    SW_CURVE_MATH_DEFINITION float CurveMath::evaluateHermite( float fromValue, float leaveTangent, float toValue, float arriveTangent, float span, float ratio )
    {
        const float ratio2 = ratio * ratio;
        const float ratio3 = ratio2 * ratio;
        const float h00    = 2.0f * ratio3 - 3.0f * ratio2 + 1.0f;
        const float h10    = ratio3 - 2.0f * ratio2 + ratio;
        const float h01    = -2.0f * ratio3 + 3.0f * ratio2;
        const float h11    = ratio3 - ratio2;
        return h00 * fromValue + h10 * span * leaveTangent + h01 * toValue + h11 * span * arriveTangent;
    }

#if defined( __cplusplus )
} // namespace sw::shadermath
#endif

#endif // SW_ENGINE_CURVEMATH_HLSLI
