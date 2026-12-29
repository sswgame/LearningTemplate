#include "pch.h"

#include "Engine/Data/Curve/SplinePath.h"

#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Curve/ArcLengthSpan.h"

namespace sw
{
    namespace
    {
        struct SplinePathInternal
        {
            static constexpr float32 kCatmullRomSquareP1   = 5.0f; ///< 캣멀-롬 ½(2p1 + (p2 − p0)t + (2p0 − 5p1 + 4p2 − p3)t² + (−p0 + 3p1 − 3p2 + p3)t³) 의 계수
            static constexpr float32 kCatmullRomSquareP2   = 4.0f;
            static constexpr float32 kCatmullRomCubeInner  = 3.0f;
            static constexpr float32 kCubicDerivativeScale = 3.0f; ///< 3 차 항의 도함수 계수(t³ → 3t², 베지에 도함수의 3)
            static constexpr float32 kMinTangentLengthSq   = 1.0e-12f;
            /** @brief 수평 접선을 낼 수 있는 구간의 수평 길이 하한(m)입니다. 이보다 짧으면(수직 구간) 접선은 +Z 다. */
            static constexpr float32 kMinFlatLength = MathUtil::kLooseEpsilon;

            using SegmentPoints = float3[4]; ///< 구간 식에 넣는 조절점 넷

            /**
             * @brief 곡선 종류 하나의 규칙입니다. 종류마다 한 줄이라, 종류를 더하면 열거자와 이 줄 하나를 더한다.
             * @details 구간 `n` 의 첫 점은 조절점 `n × _pointStride + _pointOffset` 이고, 식은 거기서 이어지는 넷을 받는다(꺾은선은 앞 둘만 읽는다).
             */
            struct TypeRow
            {
                int32 ( *_pComputeSegmentCount )( int32 pointCount, bool bClosed ); ///< 점 수가 종류의 규칙에 어긋나면 0
                float3 ( *_pEvaluate )( const SegmentPoints& points, float32 t );
                float3 ( *_pEvaluateDerivative )( const SegmentPoints& points, float32 t ); ///< 정규화하기 전의 미분
                int32 _pointStride;
                int32 _pointOffset;
            };

            /** @brief 점마다 구간이 하나인 종류(모든 점을 지난다)의 구간 수입니다. */
            static int32 computePointSegmentCount( int32 pointCount, bool bClosed ) { return pointCount < 2 ? 0 : ( bClosed ? pointCount : pointCount - 1 ); }

            static int32 computeBezierSegmentCount( int32 pointCount, bool bClosed )
            {
                const bool bOpenShape   = bClosed == false && pointCount >= 4 && ( pointCount - 1 ) % 3 == 0;
                const bool bClosedShape = bClosed && pointCount >= 3 && pointCount % 3 == 0;
                return bOpenShape ? ( pointCount - 1 ) / 3 : ( bClosedShape ? pointCount / 3 : 0 );
            }

            static float3 evaluateCatmullRom( const SegmentPoints& points, float32 t ) { return float3::catmullRom( points[0], points[1], points[2], points[3], t ); }
            static float3 evaluateBezier( const SegmentPoints& points, float32 t ) { return float3::cubicBezier( points[0], points[1], points[2], points[3], t ); }
            static float3 evaluateLinear( const SegmentPoints& points, float32 t ) { return float3::lerp( points[0], points[1], t ); }
            static float3 evaluateLinearDerivative( const SegmentPoints& points, float32 /*t*/ ) { return points[1] - points[0]; }

            static float3 evaluateCatmullRomDerivative( const SegmentPoints& points, float32 t )
            {
                const float3& p0 = points[0];
                const float3& p1 = points[1];
                const float3& p2 = points[2];
                const float3& p3 = points[3];
                return ( ( p2 - p0 ) + ( p0 * 2.0f - p1 * kCatmullRomSquareP1 + p2 * kCatmullRomSquareP2 - p3 ) * ( 2.0f * t ) + ( p1 * kCatmullRomCubeInner - p0 - p2 * kCatmullRomCubeInner + p3 ) * ( kCubicDerivativeScale * t * t ) ) * 0.5f;
            }

            static float3 evaluateBezierDerivative( const SegmentPoints& points, float32 t )
            {
                const float32 u = 1.0f - t;
                return ( points[1] - points[0] ) * ( kCubicDerivativeScale * u * u ) + ( points[2] - points[1] ) * ( 2.0f * kCubicDerivativeScale * u * t ) + ( points[3] - points[2] ) * ( kCubicDerivativeScale * t * t );
            }

            static const TypeRow& getTypeRow( SplineType type )
            {
                static constexpr auto kArrRow = EnumArray<SplineType, TypeRow>::makeKeyed( {
                    {SplineType::CatmullRom, { &computePointSegmentCount, &evaluateCatmullRom, &evaluateCatmullRomDerivative, 1, -1 }},
                    {    SplineType::Bezier,         { &computeBezierSegmentCount, &evaluateBezier, &evaluateBezierDerivative, 3, 0 }},
                    {    SplineType::Linear,          { &computePointSegmentCount, &evaluateLinear, &evaluateLinearDerivative, 1, 0 }},
                } );
                return kArrRow[type];
            }
        };
    } // namespace

    SplinePath::SplinePath()
        : _listControlPoint{}
        , _listTablePoint{}
        , _length{ 0.0f }
        , _segmentCount{ 0 }
        , _type{ SplineType::CatmullRom }
        , _bClosed{ SW_FALSE }
    {
    }

    void SplinePath::clear()
    {
        _listControlPoint.clear();
        _listTablePoint.clear();
        _length       = 0.0f;
        _segmentCount = 0;
    }

    bool SplinePath::initialize( const vector<float3>& listControlPoint, SplineType type, bool bClosed, int32 samplesPerSegment )
    {
        clear();
        _type                    = type;
        _bClosed                 = bClosed ? SW_TRUE : SW_FALSE;
        const int32 segmentCount = SplinePathInternal::getTypeRow( type )._pComputeSegmentCount( static_cast<int32>( listControlPoint.size() ), bClosed );
        if ( segmentCount <= 0 || samplesPerSegment < 1 ) // 표본 수 1 미만은 맞추지 않고 거절한다
            return false;
        const int64 tableCount64 = static_cast<int64>( segmentCount ) * samplesPerSegment + ( bClosed ? 0 : 1 );
        if ( tableCount64 > kMaxSampleCount )
            return false;
        for ( const float3& point : listControlPoint )
        {
            // NaN 점은 길이를 NaN 으로 만들어 거리 → 매개변수 변환이 구간 번호(int32)로 NaN 을 바꾼다
            const bool bFinitePoint = MathUtil::isFinite( point._x ) && MathUtil::isFinite( point._y ) && MathUtil::isFinite( point._z );
            if ( bFinitePoint == false )
                return false;
        }

        _listControlPoint       = listControlPoint;
        _segmentCount           = segmentCount;
        const int32 sampleCount = samplesPerSegment;
        const int32 tableCount  = static_cast<int32>( tableCount64 );
        _listTablePoint.reserve( static_cast<size_t>( tableCount ) );
        for ( int32 tableIndex = 0; tableIndex < tableCount; ++tableIndex )
        {
            TablePoint point;
            point._parameter = static_cast<float32>( tableIndex ) / static_cast<float32>( sampleCount );
            point._position  = evaluate( point._parameter );
            if ( _listTablePoint.empty() == false )
                _length += float3::getDistance( _listTablePoint.back()._position, point._position );
            point._distance = _length;
            _listTablePoint.push_back( point );
        }
        if ( bClosed )
            _length += float3::getDistance( _listTablePoint.back()._position, _listTablePoint.front()._position );
        return true;
    }

    float3 SplinePath::getControlPointWrapped( int32 index ) const
    {
        const int32 count = static_cast<int32>( _listControlPoint.size() );
        if ( _bClosed == SW_TRUE )
            return _listControlPoint[static_cast<size_t>( ( ( index % count ) + count ) % count )];
        // 열린 Catmull-Rom 의 바깥 이웃은 끝 점을 거울로 비춘 점이다(끝에서 곡선이 직선으로 빠진다).
        if ( index < 0 )
            return _listControlPoint[0] * 2.0f - _listControlPoint[1];
        if ( index >= count )
            return _listControlPoint[static_cast<size_t>( count - 1 )] * 2.0f - _listControlPoint[static_cast<size_t>( count - 2 )];
        return _listControlPoint[static_cast<size_t>( index )];
    }

    void SplinePath::splitParameter( float32 parameter, float3 ( &outArrPoint )[4], float32& outT ) const
    {
        // NaN 매개변수는 clamp 를 지나 구간 번호 변환(int32)이 정의되지 않은 동작이 된다 — 처음으로 본다
        const float32 clamped = MathUtil::isFinite( parameter ) ? MathUtil::clamp( parameter, 0.0f, static_cast<float32>( _segmentCount ) ) : 0.0f;
        const int32   segment = MathUtil::min( static_cast<int32>( clamped ), _segmentCount - 1 );
        outT                  = clamped - static_cast<float32>( segment );

        const SplinePathInternal::TypeRow& typeRow = SplinePathInternal::getTypeRow( _type );
        int32                              index   = segment * typeRow._pointStride + typeRow._pointOffset;
        for ( float3& point : outArrPoint )
        {
            point = getControlPointWrapped( index++ );
        }
    }

    float3 SplinePath::evaluate( float32 parameter ) const
    {
        if ( _segmentCount <= 0 )
            return float3{};
        float3  arrPoint[4];
        float32 t{ 0.0f };
        splitParameter( parameter, arrPoint, t );
        return SplinePathInternal::getTypeRow( _type )._pEvaluate( arrPoint, t );
    }

    float3 SplinePath::evaluateDerivative( float32 parameter ) const
    {
        if ( _segmentCount <= 0 )
            return float3{ 0.0f, 0.0f, 1.0f };
        float3  arrPoint[4];
        float32 t{ 0.0f };
        splitParameter( parameter, arrPoint, t );
        return SplinePathInternal::getTypeRow( _type )._pEvaluateDerivative( arrPoint, t );
    }

    float32 SplinePath::wrapDistance( float32 distance ) const
    {
        return ArcLengthSpan::wrapDistance( distance, _length, _bClosed == SW_TRUE );
    }

    float32 SplinePath::findParameterAtDistance( float32 wrappedDistance ) const
    {
        const ArcLengthSpan span      = ArcLengthSpan::findSpan( _listTablePoint, &TablePoint::_distance, wrappedDistance, _length, _bClosed == SW_TRUE );
        const float32       fromParam = _listTablePoint[span._index]._parameter;
        // 닫힌 곡선의 마지막 구간은 첫 점(매개변수 0)이 아니라 한 바퀴 끝(구간 수)으로 간다.
        const bool    bClosingSpan = span._nextIndex == 0 && span._index != 0;
        const float32 toParam      = bClosingSpan ? static_cast<float32>( _segmentCount ) : _listTablePoint[span._nextIndex]._parameter;
        return fromParam + ( toParam - fromParam ) * span._alpha;
    }

    SplineSample SplinePath::sampleAtDistance( float32 distance ) const
    {
        SplineSample sample;
        if ( isValid() == false )
            return sample;
        const float32 wrapped   = wrapDistance( distance );
        const float32 parameter = findParameterAtDistance( wrapped );
        sample._distance        = wrapped;
        sample._position        = evaluate( parameter );
        const float3 derivative = evaluateDerivative( parameter );
        sample._tangent         = derivative.normalizedOr( float3{ 0.0f, 0.0f, 1.0f }, MathUtil::kEpsilon );
        return sample;
    }

    SplineSample SplinePath::findClosest( const float3& point ) const
    {
        SplineSample best;
        if ( isValid() == false )
            return best;
        const uint32 spanCount  = getTableSpanCount();
        float32      bestDistSq = -1.0f;
        float32      bestParam  = 0.0f;
        for ( uint32 span = 0; span < spanCount; ++span )
        {
            float32                parameter = 0.0f;
            const SplineProjection candidate = projectOnSpan( point, span, false, &parameter );
            if ( bestDistSq >= 0.0f && candidate._distanceSq >= bestDistSq )
                continue;
            bestDistSq     = candidate._distanceSq;
            bestParam      = parameter;
            best._distance = candidate._distance;
        }
        best._position          = evaluate( bestParam );
        const float3 derivative = evaluateDerivative( bestParam );
        best._tangent           = derivative.normalizedOr( float3{ 0.0f, 0.0f, 1.0f }, MathUtil::kEpsilon );
        return best;
    }

    uint32 SplinePath::getTableSpanCount() const
    {
        if ( isValid() == false )
            return 0;
        const uint32 tableCount = static_cast<uint32>( _listTablePoint.size() );
        return _bClosed == SW_TRUE ? tableCount : tableCount - 1;
    }

    SplineProjection SplinePath::projectOnSpan( const float3& point, uint32 span, bool bFlat, float32* pOutParameter ) const
    {
        SplineProjection result;
        if ( span >= getTableSpanCount() )
            return result;
        const size_t      index    = static_cast<size_t>( span );
        const bool        bClosing = index + 1 == _listTablePoint.size(); // 닫힌 곡선의 마지막 구간은 첫 점으로 가고 끝 거리는 한 바퀴, 끝 매개변수는 구간 수다
        const TablePoint& from     = _listTablePoint[index];
        const TablePoint& to       = _listTablePoint[bClosing ? 0 : index + 1];
        const float32     toDist   = bClosing ? _length : to._distance;
        const float32     toParam  = bClosing ? static_cast<float32>( _segmentCount ) : to._parameter;
        // 수평으로 재면 y 를 0 으로 둔 것과 같다. 자리는 늘 3 차원 현 위의 점이다.
        const float3  chord       = to._position - from._position;
        const float3  queryChord  = bFlat ? float3{ chord._x, 0.0f, chord._z } : chord;
        const float3  queryOffset = bFlat ? float3{ point._x - from._position._x, 0.0f, point._z - from._position._z } : point - from._position;
        const float32 chordSq     = queryChord.getLengthSquared();
        result._spanAlpha         = chordSq > SplinePathInternal::kMinTangentLengthSq ? queryOffset.dot( queryChord ) / chordSq : 0.0f;
        const float32 alpha       = MathUtil::saturate( result._spanAlpha );
        result._span              = span;
        result._position          = from._position + chord * alpha;
        const float3 gap          = queryOffset - queryChord * alpha;
        result._distanceSq        = gap.getLengthSquared();
        result._distance          = wrapDistance( from._distance + ( toDist - from._distance ) * alpha );
        result._flatTangent       = chord.getHorizontal().normalizedOr( result._flatTangent, SplinePathInternal::kMinFlatLength );
        if ( pOutParameter != nullptr )
            *pOutParameter = from._parameter + ( toParam - from._parameter ) * alpha;
        return result;
    }

    SplineProjection SplinePath::projectFlatOnTable( const float3& point ) const
    {
        SplineProjection best;
        const uint32     spanCount = getTableSpanCount();
        for ( uint32 span = 0; span < spanCount; ++span )
        {
            const SplineProjection candidate = projectOnSpan( point, span, true );
            if ( span == 0 || candidate._distanceSq < best._distanceSq )
                best = candidate;
        }
        return best;
    }

    SplineProjection SplinePath::projectFlatOnTable( const float3& point, float32 hintDistance, float32 searchRange ) const
    {
        const bool bWholeTable = isValid() == false || searchRange <= 0.0f || searchRange * 2.0f >= _length;
        if ( bWholeTable )
            return projectFlatOnTable( point );
        // 힌트 거리의 구간에서 앞뒤로 범위만큼 본다. 표본 간격이 고르지 않아도 거리로 센다.
        const int32      spanCount = static_cast<int32>( getTableSpanCount() );
        const float32    hint      = wrapDistance( hintDistance );
        const int32      center    = static_cast<int32>( ArcLengthSpan::findSpan( _listTablePoint, &TablePoint::_distance, hint, _length, isClosed() )._index );
        SplineProjection best      = projectOnSpan( point, static_cast<uint32>( MathUtil::min( center, spanCount - 1 ) ), true );
        bool             bFound    = false;
        // 구간 시작 거리는 단조라 힌트와의 간격도 단조다 — 범위 안의 걸음은 이어진 한 토막이다. 전체 표를 훑지 않고 그 토막의 끝만 찾는다.
        const auto findSpanAtStep = [&]( int32 step ) -> optional<int32>
        {
            const int32 span = isClosed() ? MathUtil::wrapIndex( center + step, spanCount ) : center + step;
            return span < 0 || span >= spanCount ? nullopt : optional<int32>( span );
        };
        const auto computeGap = [&]( int32 span )
        {
            float32 gap = _listTablePoint[static_cast<size_t>( span )]._distance - hint;
            if ( isClosed() )
            {
                gap = wrapDistance( gap );
                if ( gap > _length * 0.5f )
                    gap -= _length;
            }
            return gap;
        };
        int32 firstStep = 0;
        for ( optional<int32> below = findSpanAtStep( firstStep - 1 ); firstStep > 1 - spanCount && below.has_value() && computeGap( *below ) >= -searchRange; below = findSpanAtStep( firstStep - 1 ) )
        {
            --firstStep;
        }
        int32 lastStep = 0;
        for ( optional<int32> above = findSpanAtStep( 1 ); lastStep < spanCount - 1 && above.has_value() && computeGap( *above ) <= searchRange; above = findSpanAtStep( lastStep + 1 ) )
        {
            ++lastStep;
        }
        for ( int32 step = firstStep; step <= lastStep; ++step )
        {
            const optional<int32> foundSpan = findSpanAtStep( step );
            if ( foundSpan.has_value() == false || MathUtil::abs( computeGap( *foundSpan ) ) > searchRange )
                continue;
            const int32            span      = *foundSpan;
            const SplineProjection candidate = projectOnSpan( point, static_cast<uint32>( span ), true );
            if ( bFound == false || candidate._distanceSq < best._distanceSq )
            {
                best   = candidate;
                bFound = true;
            }
        }
        return best;
    }

    SplineProjection SplinePath::sampleOnTable( float32 distance ) const
    {
        SplineProjection result;
        if ( isValid() == false )
            return result;
        const float32       wrapped = wrapDistance( distance );
        const ArcLengthSpan span    = ArcLengthSpan::findSpan( _listTablePoint, &TablePoint::_distance, wrapped, _length, isClosed() );
        const TablePoint&   from    = _listTablePoint[span._index];
        const TablePoint&   to      = _listTablePoint[span._nextIndex];
        result._span                = static_cast<uint32>( span._index );
        result._spanAlpha           = span._alpha;
        result._distance            = wrapped;
        result._position            = float3::lerp( from._position, to._position, span._alpha );
        result._flatTangent         = ( to._position - from._position ).getHorizontal().normalizedOr( result._flatTangent, SplinePathInternal::kMinFlatLength );
        return result;
    }

    void SplinePath::sampleUniform( float32 spacing, vector<SplineSample>& outListSample ) const
    {
        outListSample.clear();
        const bool bCannotSample = isValid() == false || MathUtil::isFinite( spacing ) == false || spacing <= 0.0f || _length <= 0.0f;
        if ( bCannotSample )
            return;
        const float64 stepCount64 = MathUtil::floor( static_cast<float64>( _length ) / spacing );
        if ( stepCount64 >= kMaxSampleCount )
            return;
        const int32 stepCount = static_cast<int32>( stepCount64 );
        outListSample.reserve( static_cast<size_t>( stepCount ) + 2 );
        for ( int32 stepIndex = 0; stepIndex <= stepCount; ++stepIndex )
        {
            const float32 distance = static_cast<float32>( stepIndex ) * spacing;
            if ( _bClosed == SW_TRUE && distance >= _length )
                break;
            outListSample.push_back( sampleAtDistance( distance ) );
        }
        const bool bNeedsEnd = _bClosed == SW_FALSE && ( outListSample.empty() || _length - outListSample.back()._distance > spacing * MathUtil::kCoarseEpsilon );
        if ( bNeedsEnd )
            outListSample.push_back( sampleAtDistance( _length ) );
    }
} // namespace sw
