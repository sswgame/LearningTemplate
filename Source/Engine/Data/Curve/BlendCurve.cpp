#include "pch.h"

#include "Engine/Data/Curve/BlendCurve.h"

#include "Core/Container/span.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    namespace
    {
        struct BlendCurveInternal
        {
            static constexpr float32 kMinSpringFrequency = 0.01f;
            static constexpr float32 kMinExponent        = 0.01f;

            /** @brief 0 에서 출발해 1 로 다가가는 스프링의 값을 구합니다(속도 0 에서 출발하고, 감쇠비 ≥ 1 이라 넘치지 않습니다). */
            static float32 computeSpringPosition( float32 seconds, float32 angularFrequency, float32 dampingRatio )
            {
                const float32 omegaTime = angularFrequency * seconds;
                const float32 root      = MathUtil::sqrt( MathUtil::max( 0.0f, dampingRatio * dampingRatio - 1.0f ) );
                if ( root < MathUtil::kCoarseEpsilon )
                    return 1.0f - ( 1.0f + omegaTime ) * MathUtil::exp( -omegaTime );
                // 과감쇠: 두 실근 r1, r2 의 지수 합이다.
                const float32 rootSlow = -( dampingRatio - root );
                const float32 rootFast = -( dampingRatio + root );
                const float32 decay    = ( rootFast * MathUtil::exp( rootSlow * omegaTime ) - rootSlow * MathUtil::exp( rootFast * omegaTime ) ) / ( rootFast - rootSlow );
                return 1.0f - decay;
            }

            static float32 evaluateSpring( const BlendCurveDef& curveDef, float32 normalizedTime )
            {
                const float32 angularFrequency = MathUtil::max( kMinSpringFrequency, curveDef._springFrequency ) * MathUtil::kTwoPi;
                const float32 dampingRatio     = MathUtil::max( 1.0f, curveDef._springDamping );
                const float32 durationSeconds  = curveDef._duration.toSecondsFloat32();
                const float32 endPosition      = computeSpringPosition( durationSeconds, angularFrequency, dampingRatio );
                if ( endPosition < MathUtil::kEpsilon )
                    return normalizedTime;
                // 끝 값으로 나눠 1 에서 1 이 되게 한다. 스프링이 다 붙기 전에 블렌드가 끝나도 튀지 않는다.
                return computeSpringPosition( normalizedTime * durationSeconds, angularFrequency, dampingRatio ) / endPosition;
            }

            /** @brief 앞 · 뒤 절반이 각각 t^exponent 모양인 ease-in-out 입니다. */
            static float32 evaluatePowerInOut( float32 time, float32 exponent )
            {
                if ( time < 0.5f )
                    return 0.5f * MathUtil::pow( time * 2.0f, exponent );
                return 1.0f - 0.5f * MathUtil::pow( 2.0f - time * 2.0f, exponent );
            }

            // Back · Elastic · Bounce 는 Robert Penner 이징 식이다(상수는 https://easings.net 과 같다).
            static constexpr float32 kBackOvershoot      = 1.70158f;
            static constexpr float32 kBackInOutOvershoot = kBackOvershoot * 1.525f;
            static constexpr float32 kElasticPeriod      = MathUtil::kTwoPi / 3.0f;
            static constexpr float32 kElasticInOutPeriod = MathUtil::kTwoPi / 4.5f;
            static constexpr float32 kBounceGain         = 7.5625f;
            static constexpr float32 kBounceSpan         = 2.75f;
            static constexpr float32 kElasticRamp        = 10.0f; ///< 지수 감쇠의 세기(2^(±10t))
            static constexpr float32 kElasticShift       = 10.75f;
            static constexpr float32 kElasticInOutRamp   = 20.0f;
            static constexpr float32 kElasticInOutShift  = 11.125f;
            static constexpr float32 kBounceCenter1      = 1.5f; ///< 둘째 · 셋째 · 넷째 포물선의 중심(구간 수 kBounceSpan 안)
            static constexpr float32 kBounceCenter2      = 2.25f;
            static constexpr float32 kBounceCenter3      = 2.625f;
            static constexpr float32 kBounceFloor1       = 0.75f; ///< 그 포물선의 바닥 높이
            static constexpr float32 kBounceFloor2       = 0.9375f;
            static constexpr float32 kBounceFloor3       = 0.984375f;
            static constexpr float32 kBounceLimit3       = 2.5f;
            static constexpr float32 kCubicPower         = 3.0f;
            static constexpr float32 kQuartPower         = 4.0f;
            static constexpr float32 kQuintPower         = 5.0f;

            static float32 evaluateElasticIn( float32 time )
            {
                if ( time <= 0.0f || time >= 1.0f )
                    return time <= 0.0f ? 0.0f : 1.0f;
                return -MathUtil::pow( 2.0f, kElasticRamp * time - kElasticRamp ) * MathUtil::sin( ( time * kElasticRamp - kElasticShift ) * kElasticPeriod );
            }

            static float32 evaluateElasticInOut( float32 time )
            {
                if ( time <= 0.0f || time >= 1.0f )
                    return time <= 0.0f ? 0.0f : 1.0f;
                const float32 phase = MathUtil::sin( ( kElasticInOutRamp * time - kElasticInOutShift ) * kElasticInOutPeriod );
                if ( time < 0.5f )
                    return -0.5f * MathUtil::pow( 2.0f, kElasticInOutRamp * time - kElasticRamp ) * phase;
                return 0.5f * MathUtil::pow( 2.0f, kElasticRamp - kElasticInOutRamp * time ) * phase + 1.0f;
            }

            /** @brief 튀어 오르는 포물선 넷 중 @p time 이 속한 것의 값입니다. */
            static float32 evaluateBounceArc( float32 time, float32 center, float32 floorValue )
            {
                const float32 shifted = time - center / kBounceSpan;
                return kBounceGain * shifted * shifted + floorValue;
            }

            static float32 evaluateBounceOut( float32 time )
            {
                if ( time < 1.0f / kBounceSpan )
                    return evaluateBounceArc( time, 0.0f, 0.0f );
                if ( time < 2.0f / kBounceSpan )
                    return evaluateBounceArc( time, kBounceCenter1, kBounceFloor1 );
                if ( time < kBounceLimit3 / kBounceSpan )
                    return evaluateBounceArc( time, kBounceCenter2, kBounceFloor2 );
                return evaluateBounceArc( time, kBounceCenter3, kBounceFloor3 );
            }

            static float32 evaluateCustom( span<const BlendCurveKey> listKey, float32 normalizedTime )
            {
                return listKey.empty() ? normalizedTime : MathUtil::lerpKeys( listKey, normalizedTime );
            }
        };
    } // namespace

    float32 BlendCurveDef::evaluateWeight( float32 normalizedTime ) const
    {
        return MathUtil::saturate( evaluateEasing( normalizedTime ) );
    }

    float32 BlendCurveDef::evaluateEasing( float32 normalizedTime ) const
    {
        const BlendCurveDef& curveDef = *this;
        const float32        time     = MathUtil::saturate( normalizedTime );
        const float32        exponent = MathUtil::max( BlendCurveInternal::kMinExponent, curveDef._exponent );
        switch ( curveDef._curve )
        {
            case BlendCurve::Cut:
            {
                return time > 0.0f ? 1.0f : 0.0f;
            }
            case BlendCurve::Linear:
            {
                return time;
            }
            case BlendCurve::EaseIn:
            {
                return MathUtil::pow( time, exponent );
            }
            case BlendCurve::EaseOut:
            {
                return 1.0f - MathUtil::pow( 1.0f - time, exponent );
            }
            case BlendCurve::EaseInOut:
            {
                return BlendCurveInternal::evaluatePowerInOut( time, exponent );
            }
            case BlendCurve::SmoothStep:
            {
                return MathUtil::smoothstep( 0.0f, 1.0f, time );
            }
            case BlendCurve::Cubic:
            {
                const float32 doubled = time * 2.0f;
                if ( time < 0.5f )
                    return doubled * doubled * doubled * 0.5f;
                const float32 remaining = 2.0f - doubled;
                return 1.0f - remaining * remaining * remaining * 0.5f;
            }
            case BlendCurve::Exponential:
            {
                return ( 1.0f - MathUtil::exp( -exponent * time ) ) / ( 1.0f - MathUtil::exp( -exponent ) );
            }
            case BlendCurve::Spring:
            {
                return BlendCurveInternal::evaluateSpring( curveDef, time );
            }
            case BlendCurve::CubicIn:
            {
                return time * time * time;
            }
            case BlendCurve::CubicOut:
            {
                return 1.0f - MathUtil::pow( 1.0f - time, BlendCurveInternal::kCubicPower );
            }
            case BlendCurve::QuartIn:
            {
                return MathUtil::pow( time, BlendCurveInternal::kQuartPower );
            }
            case BlendCurve::QuartOut:
            {
                return 1.0f - MathUtil::pow( 1.0f - time, BlendCurveInternal::kQuartPower );
            }
            case BlendCurve::QuartInOut:
            {
                return BlendCurveInternal::evaluatePowerInOut( time, BlendCurveInternal::kQuartPower );
            }
            case BlendCurve::QuintIn:
            {
                return MathUtil::pow( time, BlendCurveInternal::kQuintPower );
            }
            case BlendCurve::QuintOut:
            {
                return 1.0f - MathUtil::pow( 1.0f - time, BlendCurveInternal::kQuintPower );
            }
            case BlendCurve::QuintInOut:
            {
                return BlendCurveInternal::evaluatePowerInOut( time, BlendCurveInternal::kQuintPower );
            }
            case BlendCurve::SineIn:
            {
                return 1.0f - MathUtil::cos( time * MathUtil::kHalfPi );
            }
            case BlendCurve::SineOut:
            {
                return MathUtil::sin( time * MathUtil::kHalfPi );
            }
            case BlendCurve::SineInOut:
            {
                return 0.5f - 0.5f * MathUtil::cos( time * MathUtil::kPi );
            }
            case BlendCurve::BackIn:
            {
                return time * time * ( ( BlendCurveInternal::kBackOvershoot + 1.0f ) * time - BlendCurveInternal::kBackOvershoot );
            }
            case BlendCurve::BackOut:
            {
                const float32 rest = time - 1.0f;
                return 1.0f + rest * rest * ( ( BlendCurveInternal::kBackOvershoot + 1.0f ) * rest + BlendCurveInternal::kBackOvershoot );
            }
            case BlendCurve::BackInOut:
            {
                constexpr float32 kOvershoot = BlendCurveInternal::kBackInOutOvershoot;
                if ( time < 0.5f )
                    return 2.0f * time * time * ( ( kOvershoot + 1.0f ) * 2.0f * time - kOvershoot );
                const float32 rest = 2.0f * time - 2.0f;
                return 0.5f * ( rest * rest * ( ( kOvershoot + 1.0f ) * rest + kOvershoot ) + 2.0f );
            }
            case BlendCurve::ElasticIn:
            {
                return BlendCurveInternal::evaluateElasticIn( time );
            }
            case BlendCurve::ElasticOut:
            {
                return 1.0f - BlendCurveInternal::evaluateElasticIn( 1.0f - time );
            }
            case BlendCurve::ElasticInOut:
            {
                return BlendCurveInternal::evaluateElasticInOut( time );
            }
            case BlendCurve::BounceIn:
            {
                return 1.0f - BlendCurveInternal::evaluateBounceOut( 1.0f - time );
            }
            case BlendCurve::BounceOut:
            {
                return BlendCurveInternal::evaluateBounceOut( time );
            }
            case BlendCurve::BounceInOut:
            {
                if ( time < 0.5f )
                    return 0.5f - 0.5f * BlendCurveInternal::evaluateBounceOut( 1.0f - 2.0f * time );
                return 0.5f + 0.5f * BlendCurveInternal::evaluateBounceOut( 2.0f * time - 1.0f );
            }
            case BlendCurve::Custom:
            {
                return BlendCurveInternal::evaluateCustom( curveDef._listCustomKey, time );
            }
            case BlendCurve::Count:
            {
                break;
            }
        }
        return time;
    }

    float32 BlendCurveDef::computeNormalizedTime( float32 elapsed ) const
    {
        if ( _duration <= Duration::zero() )
            return 1.0f;
        return MathUtil::saturate( elapsed / _duration.toSecondsFloat32() );
    }

    TweenTiming::Sample TweenTiming::sample( float32 elapsedSeconds ) const
    {
        Sample        result{};
        const float32 local = elapsedSeconds - _delay.toSecondsFloat32();
        if ( local < 0.0f )
            return result;
        result._bStarted              = true;
        const float32 durationSeconds = _duration.toSecondsFloat32();
        uint32        passIndex       = 0;
        float32       time            = 1.0f;
        const uint32  passCount       = _loopMode == LoopMode::Once ? 1 : _loopCount; // 0 은 끝없음
        if ( durationSeconds <= 0.0f )
        {
            result._bFinished = true; // 길이 0 의 끝없는 반복은 돌릴 것이 없다
            passIndex         = passCount > 0 ? passCount - 1 : 0;
        }
        else
        {
            const float32 passes = local / durationSeconds;
            if ( passCount > 0 && passes >= static_cast<float32>( passCount ) )
            {
                result._bFinished = true;
                passIndex         = passCount - 1;
            }
            else
            {
                passIndex = static_cast<uint32>( passes );
                time      = passes - static_cast<float32>( passIndex );
            }
        }
        const bool bReturning = _loopMode == LoopMode::PingPong && ( passIndex % 2 ) == 1;
        result._progress      = bReturning ? 1.0f - time : time;
        // 곡선의 길이(1초)는 `Spring` 만 읽는다 — UI 곡선(`UIAnimatedProperty::evaluateCurve`)과 같게 둔다.
        BlendCurveDef curveDef{};
        curveDef._curve    = _curve;
        curveDef._duration = Duration::fromSeconds( 1 );
        result._weight     = curveDef.evaluateEasing( result._progress );
        return result;
    }
} // namespace sw
