#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"

namespace sw
{
    struct AABB;

    /**
     * @brief 연속 충돌 감지 스윕 검사 결과입니다. 빠른 투사체가 벽을 뚫고 지나가지 않게 한다.
     */
    struct SW_API SweepHit
    {
        bool    _bHit{ false };
        float32 _hitFraction{ 1.0f };
        float3  _hitPoint{ 0.0f, 0.0f, 0.0f };
        float3  _hitNormal{ 0.0f, 0.0f, 0.0f };

        /**
         * @brief 움직이는 AABB 와 정적 대상 AABB 사이의 연속 충돌을 검사합니다.
         * @param movingBox 시작 위치의 이동 AABB
         * @param displacement 이동 변위 벡터(속도 * deltaTime)
         * @param targetBox 정적 대상 AABB
         * @param outHit 충돌 시각 t in [0, 1], 접촉 법선과 접촉점. 빗나가면 비워집니다.
         * @return 충돌하면 true 입니다.
         */
        static bool sweepAABB( const AABB& movingBox, const float3& displacement, const AABB& targetBox, SweepHit& outHit );

        /**
         * @brief 움직이는 구와 정적 대상 AABB 사이의 연속 충돌을 검사합니다.
         * @param startCenter 구의 시작 중심점
         * @param radius 구의 반지름
         * @param displacement 이동 변위 벡터
         * @param targetBox 정적 대상 AABB
         * @param outHit 충돌 시각 t in [0, 1] 과 접촉점. 빗나가면 비워집니다.
         * @return 충돌하면 true 입니다.
         */
        static bool sweepSphere( const float3& startCenter, float32 radius, const float3& displacement, const AABB& targetBox, SweepHit& outHit );
    };
} // namespace sw
