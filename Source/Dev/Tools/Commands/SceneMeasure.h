/**
 * @file SceneMeasure.h
 * @brief 디버그 측정(`debug.measure` · `debug.pick`)이 쓰는 거리 · 각 계산입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"

namespace sw
{
    /** @struct SceneMeasure @brief 두 점 사이의 거리와 방향입니다. +Z 가 방위 0 도이고 +X 쪽으로 늘어납니다. */
    struct SW_DEV_TOOLS_API SceneMeasure
    {
        static constexpr float32 kOppositeDegrees = 180.0f; ///< 잴 수 없는 점의 시야각(정반대)

        float32 _distance{ 0.0f };
        float32 _horizontalDistance{ 0.0f }; ///< XZ 평면 거리
        float32 _headingDegrees{ 0.0f };     ///< -180 ~ 180
        float32 _pitchDegrees{ 0.0f };       ///< 위가 양수

        static SceneMeasure between( const float3& from, const float3& to );
        /** @brief 눈 @p eye 에서 보는 방향 @p forward 와 @p point 방향 사이의 각(도)입니다. 두 점이 겹치거나 방향이 0 이면 180 입니다. */
        static float32 computeViewAngleDegrees( const float3& eye, const float3& forward, const float3& point );
        /** @brief 디버그 카메라의 이동량입니다. @p axis 는 (오른쪽, 위, 앞) 성분이고 오른쪽은 월드 위와 @p forward 에서 나옵니다. 곧장 위 · 아래를 보면 좌우 이동이 없습니다. */
        static float3 computeFreeMove( const float3& forward, const float3& axis, float32 distance );
    };
} // namespace sw
