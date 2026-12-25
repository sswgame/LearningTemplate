/**
 * @file RayTestInput.h
 * @brief 광선 판정 테스트가 함께 쓰는 광선입니다(Tests 폴더라 배포에 없다).
 */
#pragma once
#include "Core/Math/Ray.h"

namespace sw::test
{
    struct RayTestInput
    {
        /** @brief @p origin 에서 @p direction 으로 쏜 광선입니다. 방향은 정규화하지 않는다(케이스가 단위 방향을 넘긴다 — 판정 함수에 준 값 그대로를 본다). */
        static Ray make( const float3& origin, const float3& direction )
        {
            Ray ray{};
            ray._origin    = origin;
            ray._direction = direction;
            return ray;
        }

        /** @brief 점 @p from 에서 점 @p to 쪽으로 쏜 광선입니다(방향은 단위). */
        static Ray makeToward( const float3& from, const float3& to ) { return make( from, ( to - from ).normalized() ); }
    };
} // namespace sw::test
