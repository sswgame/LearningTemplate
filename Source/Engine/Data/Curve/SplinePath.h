/**
 * @file SplinePath.h
 * @brief 스플라인 곡선을 정의합니다.
 * @details 조절점(Catmull-Rom, 3차 베지어, 꺾은선), 호 길이 매개변수, 가장 가까운 점, 고른 간격 샘플을 지원한다.
 *          움직이는 발판, 카메라 레일, 길, 레일 그라인드처럼 "곡선 위 거리 s 의 위치"를 묻는 곳이 함께 쓴다.
 *          거리는 조밀한 샘플 점의 누적 현 길이 표(`ArcLengthSpan`)로 곡선 매개변수(구간과 t)로 바뀐다.
 *          위치와 접선은 그 매개변수에서 곡선 식으로 다시 구하므로 샘플 사이의 직선 보간이 아니라 곡선 위의 값이다.
 *          같은 입력이면 같은 결과가 나오는 결정적 계산이라서 고정 스텝 무버가 기댈 수 있다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 조절점을 곡선으로 연결하는 방식입니다. */
    ENUM()
    enum class SplineType : uint8
    {
        CatmullRom = 0, ///< 모든 조절점을 지난다(이웃 점으로 접선을 정한다)
        Bezier,         ///< 3차 베지어. 점 열은 [끝점, 손잡이, 손잡이, 끝점, 손잡이, 손잡이, 끝점 …]. 열린 곡선은 3n+1 개, 닫힌 곡선은 3n 개
        Linear,         ///< 꺾은선
        Count,
    };

    /**
     * @class SplinePath
     * @brief 조절점 목록으로 만든 곡선과 그 호 길이 표입니다. 좌표계는 넣은 점의 것 그대로이며 로컬이든 월드든 상관없습니다.
     */
    REFLECT( DevReflect )
    class SW_API SplinePath
    {
    public:
        /** @brief 곡선 위 한 위치입니다. */
        struct Sample
        {
            static constexpr float32 kMinFlatLength = MathUtil::kLooseEpsilon; ///< 이보다 짧은 수평 접선은 수직으로 본다

            float3  _position{};
            float3  _tangent{ 0.0f, 0.0f, 1.0f }; ///< 단위 접선(진행 방향)
            float32 _distance{ 0.0f };            ///< 시작부터의 호 길이(감긴 값)

            /** @brief 진행 방향 오른쪽 수평 단위 벡터 (tz, 0, -tx) 를 수평 길이로 나눈 값입니다(`Projection::getFlatRight` 와 같은 축). 접선이 수직이면 +X 입니다. */
            float3 getFlatRight() const
            {
                return float3{ _tangent._z, 0.0f, -_tangent._x }.normalizedOr( float3{ 1.0f, 0.0f, 0.0f }, kMinFlatLength );
            }
        };

        /**
         * @brief 호 길이 표의 꺾은선 구간 하나로 내린 투영입니다. 위치는 곡선 위가 아니라 현(꺾은선) 위의 점입니다.
         * @details 표본(`sampleOnTable`)도 같은 꺾은선 위라, 표본 자리를 다시 투영하면 옆 비킴이 0 이다(곡선 위 점이면 현의 처짐만큼 어긋난다).
         */
        struct Projection
        {
            float3  _position{};                      ///< 꺾은선 위 가장 가까운 점
            float3  _flatTangent{ 0.0f, 0.0f, 1.0f }; ///< 그 구간의 수평 단위 접선(수평 길이가 0 이면 +Z)
            float32 _distance{ 0.0f };                ///< 시작부터의 호 길이(감긴 값)
            float32 _distanceSq{ 0.0f };              ///< 질의 점까지의 거리 제곱(수평 투영이면 수평 거리)
            float32 _spanAlpha{ 0.0f };               ///< 구간 안의 비율. 자르기 전 값이라 0 미만 · 1 초과면 구간 끝 너머다
            uint32  _span{ 0 };                       ///< 표 구간 번호(표 점 `_span` 에서 다음 점까지)

            /** @brief 진행 방향 오른쪽 수평 단위 벡터 (tz, 0, -tx) 입니다. */
            float3 getFlatRight() const { return float3{ _flatTangent._z, 0.0f, -_flatTangent._x }; }
            /** @brief @p point 의 옆 비킴(오른쪽 +, 수평)입니다. */
            float32 computeOffset( const float3& point ) const
            {
                const float3 right = getFlatRight();
                return ( point._x - _position._x ) * right._x + ( point._z - _position._z ) * right._z;
            }
        };

        REFLECT_BODY( DevReflect );
        static constexpr int32 kDefaultSamplesPerSegment = 16;

        /** @brief 호 길이 표의 점 하나입니다. 곡선 매개변수(`_parameter`, 구간 번호에 t 를 더한 값)와 시작부터의 누적 거리를 담습니다. */
        struct TablePoint
        {
            float3  _position{};
            float32 _parameter{ 0.0f };
            float32 _distance{ 0.0f };
        };

        /**
         * @brief 호 길이 표 점 수와 `sampleUniform` 표본 수의 상한입니다. 넘으면 만들지 않습니다.
         * @details 구간 수 × 구간마다 표본 수(int32 곱)와 길이 ÷ 간격은 데이터 · 호출자 값이라, 상한이 없으면 int32 를 넘기거나(정의되지 않은 동작) 수억 개를 할당했다. 카트 트랙 한 바퀴가 수천이다.
         */
        static constexpr int32 kMaxSampleCount = 1 << 20;

        SplinePath();

        /**
         * @brief 곡선을 만듭니다. 점이 모자라거나 NaN · 무한대 점이 있거나 표 점 수가 `kMaxSampleCount` 를 넘으면 false 를 반환하고 곡선은 비어 있습니다.
         * @details 필요한 점 수는 Catmull-Rom 과 꺾은선이 둘, 베지어가 열린 곡선 4 개와 닫힌 곡선 3 개이다. 베지어는 개수 규칙이 어긋나도 실패한다.
         * @param samplesPerSegment 구간마다 호 길이 표에 넣는 샘플 수(1 이상)이다. 많을수록 길이가 정확하다.
         */
        [[nodiscard]] bool initialize( const vector<float3>& listControlPoint, SplineType type, bool bClosed, int32 samplesPerSegment = kDefaultSamplesPerSegment );
        /** @brief 비웁니다. */
        void clear();

        /** @brief 거리 @p distance 의 위치와 접선입니다. 닫힌 곡선은 감기고, 열린 곡선은 잘립니다. */
        Sample sampleAtDistance( float32 distance ) const;
        /** @brief 정규화 거리(0 이 처음, 1 이 끝)의 위치입니다. */
        Sample sampleAtFraction( float32 fraction ) const { return sampleAtDistance( fraction * _length ); }
        /**
         * @brief @p point 에 가장 가까운 곡선 위 위치를 구합니다. 표의 구간마다 투영해 가장 가까운 것을 고른 뒤, 그 매개변수에서 곡선 위 점으로 다시 구합니다.
         * @return 그 위치이다. `_distance` 가 곡선 위 거리이다. 곡선이 비었으면 기본값이다.
         */
        Sample findClosest( const float3& point ) const;
        /** @brief 표 구간 수입니다. 닫힌 곡선은 표 점 수, 열린 곡선은 하나 적습니다. */
        uint32 getTableSpanCount() const;
        /** @brief 표 구간 @p span 의 꺾은선 위로 @p point 를 수평(x, z)으로 투영합니다. 구간 번호가 범위 밖이면 기본값입니다. */
        Projection projectFlatOnSpan( const float3& point, uint32 span ) const { return projectOnSpan( point, span, true ); }
        /** @brief 모든 표 구간 가운데 수평으로 가장 가까운 꺾은선 투영입니다. 곡선이 비었으면 기본값입니다. */
        Projection projectFlatOnTable( const float3& point ) const;
        /**
         * @brief @p hintDistance 앞뒤 @p searchRange(m) 안에서 시작하는 구간만 봅니다(겹쳐 지나는 곡선 · 질의가 많을 때).
         * @details 범위가 0 이하이거나 반 바퀴 이상이면 모든 구간을 본다. 범위 안에 구간이 없으면 힌트 거리가 든 구간의 투영이다.
         */
        Projection projectFlatOnTable( const float3& point, float32 hintDistance, float32 searchRange ) const;
        /** @brief 거리 @p distance 의 꺾은선 위 자리와 그 구간의 수평 접선입니다(`projectFlatOnTable` 과 같은 선이다). */
        Projection sampleOnTable( float32 distance ) const;
        /** @brief 처음부터 끝까지 @p spacing(m) 간격의 위치를 @p outListSample 에 채웁니다. 끝점을 포함하며, 길이나 간격이 0 이하이거나 표본 수가 `kMaxSampleCount` 를 넘으면 비웁니다. */
        void sampleUniform( float32 spacing, vector<Sample>& outListSample ) const;
        /** @brief 거리를 곡선 위로 감거나 자릅니다. */
        float32 wrapDistance( float32 distance ) const;

        bool                      isValid() const { return _listTablePoint.size() >= 2; }
        bool                      isClosed() const { return _bClosed == SW_TRUE; }
        float32                   getLength() const { return _length; }
        SplineType                getType() const { return _type; }
        const vector<float3>&     getControlPoints() const { return _listControlPoint; }
        const vector<TablePoint>& getTablePoints() const { return _listTablePoint; }

    private:
        /** @brief 매개변수를 그 구간의 식에 넣을 조절점 넷과 그 안의 t 로 나눕니다. 구간의 첫 점은 종류가 정합니다. */
        void    splitParameter( float32 parameter, float3 ( &outArrPoint )[4], float32& outT ) const;
        float3  getControlPointWrapped( int32 index ) const;
        float32 findParameterAtDistance( float32 wrappedDistance ) const;
        /**
         * @brief 표 구간 @p span 위로의 투영입니다. @p bFlat 이면 y 를 빼고 잰다. `findClosest`(3 차원)와 수평 투영이 이 하나를 쓴다.
         * @param pOutParameter 투영 자리의 곡선 매개변수를 받습니다(선택).
         */
        Projection projectOnSpan( const float3& point, uint32 span, bool bFlat, float32* pOutParameter = nullptr ) const;
        /** @brief 곡선 매개변수(구간과 t)의 위치입니다. */
        FUNCTION( TestCallable )
        float3 evaluate( float32 parameter ) const;
        /** @brief 곡선 매개변수의 접선입니다. 정규화하기 전의 미분입니다. */
        FUNCTION( TestCallable )
        float3 evaluateDerivative( float32 parameter ) const;

    private:
        vector<float3>     _listControlPoint;
        vector<TablePoint> _listTablePoint;
        float32            _length;
        PROPERTY( NoSave )
        int32      _segmentCount;
        SplineType _type;
        uint8      _bClosed;
    };
} // namespace sw
