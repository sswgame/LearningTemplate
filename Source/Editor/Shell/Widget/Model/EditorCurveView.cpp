#include "pch.h"

#include "Editor/Shell/Widget/Model/EditorCurveView.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Data/Curve/FloatCurve.h"

#include <cmath>

namespace sw::editor
{
    namespace
    {
        struct EditorCurveViewInternal
        {
            static constexpr float32 kGridBase            = 10.0f;                       ///< 눈금 간격은 십진 자릿수를 따른다
            static constexpr float32 kArrGridMultiplier[] = { 1.0f, 2.0f, 5.0f, 10.0f }; ///< 한 자릿수 안의 눈금 간격 1 · 2 · 5 · 10
            static constexpr float32 kMinSpan             = EditorCurveView::kMinSpan;
            /** @brief 값 범위 계산이 키 사이 곡선의 넘침을 잡는 표본 수입니다. */
            static constexpr uint32 kRangeSampleCount = 64;

            static float32 getSpan( float32 minValue, float32 maxValue ) { return MathUtil::max( maxValue - minValue, kMinSpan ); }

            /** @brief 축 하나를 @p pivot 을 고정한 채 @p factor 배로 확대하되, 폭은 `[kMinSpan, kMaxSpan]` 안에 묶습니다. */
            static void zoomAxis( float32& inoutMin, float32& inoutMax, float32 pivot, float32 factor )
            {
                const float32 span        = getSpan( inoutMin, inoutMax );
                const float32 clampedSpan = MathUtil::clamp( span / factor, EditorCurveView::kMinSpan, EditorCurveView::kMaxSpan );
                const float32 pivotRatio  = ( pivot - inoutMin ) / span; // 고정점이 폭 안에서 차지하는 비율은 그대로 둔다
                inoutMin                  = pivot - pivotRatio * clampedSpan;
                inoutMax                  = inoutMin + clampedSpan;
            }
        };
    } // namespace

    float2 EditorCurveView::toScreen( float32 time, float32 value ) const
    {
        const float32 timeSpan  = EditorCurveViewInternal::getSpan( _timeMin, _timeMax );
        const float32 valueSpan = EditorCurveViewInternal::getSpan( _valueMin, _valueMax );
        const float32 x         = _frameMin._x + ( time - _timeMin ) / timeSpan * _frameSize._x;
        const float32 y         = _frameMin._y + ( 1.0f - ( value - _valueMin ) / valueSpan ) * _frameSize._y;
        return float2{ x, y };
    }

    void EditorCurveView::toCurve( const float2& screen, float32& outTime, float32& outValue ) const
    {
        const float32 width  = MathUtil::max( _frameSize._x, 1.0f );
        const float32 height = MathUtil::max( _frameSize._y, 1.0f );
        outTime              = _timeMin + ( screen._x - _frameMin._x ) / width * EditorCurveViewInternal::getSpan( _timeMin, _timeMax );
        outValue             = _valueMin + ( 1.0f - ( screen._y - _frameMin._y ) / height ) * EditorCurveViewInternal::getSpan( _valueMin, _valueMax );
    }

    void EditorCurveView::fitToCurve( const FloatCurve& curve, float32 paddingRatio )
    {
        float32 valueMin{ 0.0f };
        float32 valueMax{ 1.0f };
        if ( tryComputeValueRange( curve, valueMin, valueMax ) == false )
        {
            _timeMin  = 0.0f;
            _timeMax  = 1.0f;
            _valueMin = 0.0f;
            _valueMax = 1.0f;
            return;
        }
        float32 timeMin = curve._listKey.front()._time;
        float32 timeMax = curve._listKey.back()._time;
        // 키 하나 · 평평한 커브는 폭이 0 이다 — 단위 폭을 둘러 둔다.
        if ( timeMax - timeMin < EditorCurveViewInternal::kMinSpan )
        {
            timeMin -= 0.5f;
            timeMax += 0.5f;
        }
        if ( valueMax - valueMin < EditorCurveViewInternal::kMinSpan )
        {
            valueMin -= 0.5f;
            valueMax += 0.5f;
        }
        const float32 timePadding  = ( timeMax - timeMin ) * paddingRatio;
        const float32 valuePadding = ( valueMax - valueMin ) * paddingRatio;
        _timeMin                   = timeMin - timePadding;
        _timeMax                   = timeMax + timePadding;
        _valueMin                  = valueMin - valuePadding;
        _valueMax                  = valueMax + valuePadding;
    }

    uint32 EditorCurveView::findKeyAt( const FloatCurve& curve, const float2& screen, float32 radius ) const
    {
        uint32  bestIndex    = constant::invalid_index::kUint32;
        float32 bestDistance = radius * radius;
        for ( size_t index = 0; index < curve._listKey.size(); ++index )
        {
            const FloatCurveKey& key      = curve._listKey[index];
            const float32        distance = float2::getDistanceSquared( toScreen( key._time, key._value ), screen );
            if ( distance > bestDistance )
                continue;
            bestDistance = distance;
            bestIndex    = static_cast<uint32>( index );
        }
        return bestIndex;
    }

    float2 EditorCurveView::computeTangentHandle( const FloatCurveKey& key, bool bLeave, float32 lengthPixels ) const
    {
        // 화면에서 접선 방향: 시간 한 단위 → (픽셀/시간, -기울기 × 픽셀/값). 그 방향으로 lengthPixels 만큼.
        const float32 pixelsPerTime  = _frameSize._x / EditorCurveViewInternal::getSpan( _timeMin, _timeMax );
        const float32 pixelsPerValue = _frameSize._y / EditorCurveViewInternal::getSpan( _valueMin, _valueMax );
        const float32 slope          = bLeave ? key._leaveTangent : key._arriveTangent;
        float32       directionX     = pixelsPerTime;
        float32       directionY     = -slope * pixelsPerValue;
        const float32 length         = MathUtil::sqrt( directionX * directionX + directionY * directionY );
        if ( length <= 0.0f )
            return toScreen( key._time, key._value );
        const float32 sign  = bLeave ? 1.0f : -1.0f;
        directionX          = directionX / length * lengthPixels * sign;
        directionY          = directionY / length * lengthPixels * sign;
        const float2 center = toScreen( key._time, key._value );
        return float2{ center._x + directionX, center._y + directionY };
    }

    float32 EditorCurveView::computeTangentFromHandle( const FloatCurveKey& key, const float2& handle ) const
    {
        float32 handleTime{ 0.0f };
        float32 handleValue{ 0.0f };
        toCurve( handle, handleTime, handleValue );
        const float32 deltaTime  = handleTime - key._time;
        const float32 deltaValue = handleValue - key._value;
        // 손잡이가 키와 같은 세로줄이면 기울기가 끝없다 — 큰 값으로 묶는다(언리얼 커브 편집기도 수직 접선을 막는다).
        constexpr float32 kMaxSlope = 1e4f;
        if ( MathUtil::abs( deltaTime ) < EditorCurveViewInternal::kMinSpan )
            return deltaValue >= 0.0f ? kMaxSlope : -kMaxSlope;
        return MathUtil::clamp( deltaValue / deltaTime, -kMaxSlope, kMaxSlope );
    }

    void EditorCurveView::zoomAt( const float2& screen, float32 factor )
    {
        if ( factor <= 0.0f )
            return;
        float32 pivotTime{ 0.0f };
        float32 pivotValue{ 0.0f };
        toCurve( screen, pivotTime, pivotValue );
        EditorCurveViewInternal::zoomAxis( _timeMin, _timeMax, pivotTime, factor );
        EditorCurveViewInternal::zoomAxis( _valueMin, _valueMax, pivotValue, factor );
    }

    void EditorCurveView::pan( const float2& delta )
    {
        const float32 timeShift  = -delta._x / MathUtil::max( _frameSize._x, 1.0f ) * EditorCurveViewInternal::getSpan( _timeMin, _timeMax );
        const float32 valueShift = delta._y / MathUtil::max( _frameSize._y, 1.0f ) * EditorCurveViewInternal::getSpan( _valueMin, _valueMax );
        _timeMin += timeShift;
        _timeMax += timeShift;
        _valueMin += valueShift;
        _valueMax += valueShift;
    }

    float32 EditorCurveView::clampKeyTime( const FloatCurve& curve, uint32 index, float32 time )
    {
        constexpr float32 kGap = 1e-3f;
        if ( index > 0 )
            time = MathUtil::max( time, curve._listKey[index - 1]._time + kGap );
        if ( index + 1 < curve._listKey.size() )
            time = MathUtil::min( time, curve._listKey[index + 1]._time - kGap );
        return time;
    }

    float32 EditorCurveView::computeGridStep( float32 span, float32 pixels, float32 minPixels )
    {
        const bool bInvalidGridInputs = span <= 0.0f || pixels <= 0.0f || minPixels <= 0.0f;
        if ( bInvalidGridInputs )
            return 1.0f;
        const float32 rawStep = span * minPixels / pixels;
        const float32 power   = MathUtil::pow( EditorCurveViewInternal::kGridBase, MathUtil::floor( std::log10( rawStep ) ) );
        for ( const float32 multiplier : EditorCurveViewInternal::kArrGridMultiplier )
        {
            if ( power * multiplier >= rawStep )
                return power * multiplier;
        }
        return power * EditorCurveViewInternal::kGridBase;
    }

    void EditorCurveView::collectGridTicks( float32 rangeMin, float32 rangeMax, float32 step, vector<float32>& outListTick )
    {
        outListTick.clear();
        if ( ( step > 0.0f ) == false || rangeMax < rangeMin )
            return;
        // float64 가 정수를 정확히 담는 2^53 을 넘는 번호(와 NaN)는 눈금 사이가 무너진 범위라 그리지 않는다.
        constexpr float64 kMaxExactTick = 9007199254740992.0;
        const float64     stepWide      = static_cast<float64>( step );
        const float64     firstTick     = MathUtil::ceil( static_cast<float64>( rangeMin ) / stepWide );
        const bool        bTickExact    = MathUtil::abs( firstTick ) <= kMaxExactTick && MathUtil::abs( static_cast<float64>( rangeMax ) / stepWide ) <= kMaxExactTick;
        if ( bTickExact == false )
            return;
        for ( int64 tick = static_cast<int64>( firstTick ); static_cast<float64>( tick ) * stepWide <= static_cast<float64>( rangeMax ) && outListTick.size() < kMaxGridTickCount; ++tick )
        {
            outListTick.push_back( static_cast<float32>( static_cast<float64>( tick ) * stepWide ) );
        }
    }

    bool EditorCurveView::tryComputeValueRange( const FloatCurve& curve, float32& outMin, float32& outMax )
    {
        const vector<FloatCurveKey>& listKey = curve._listKey;
        if ( listKey.empty() )
            return false;
        outMin = listKey.front()._value;
        outMax = outMin;
        for ( const FloatCurveKey& key : listKey )
        {
            outMin = MathUtil::min( outMin, key._value );
            outMax = MathUtil::max( outMax, key._value );
        }
        const float32 startTime = listKey.front()._time;
        const float32 span      = listKey.back()._time - startTime;
        if ( span <= 0.0f )
            return true;
        for ( uint32 sampleIndex = 0; sampleIndex <= EditorCurveViewInternal::kRangeSampleCount; ++sampleIndex )
        {
            const float32 time  = startTime + span * static_cast<float32>( sampleIndex ) / static_cast<float32>( EditorCurveViewInternal::kRangeSampleCount );
            const float32 value = *curve.evaluate( time ); // 위에서 키가 있음을 확인했다
            outMin              = MathUtil::min( outMin, value );
            outMax              = MathUtil::max( outMax, value );
        }
        return true;
    }

    FloatCurve EditorCurveView::makeEasingPreview( BlendCurve easing )
    {
        FloatCurve curve;
        (void)curve.addKey( 0.0f, 0.0f, CurveInterpolation::Eased );
        (void)curve.addKey( 1.0f, 1.0f, CurveInterpolation::Eased );
        curve._listKey.front()._easing = easing;
        return curve;
    }
} // namespace sw::editor
