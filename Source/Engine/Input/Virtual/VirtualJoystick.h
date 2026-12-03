/**
 * @file VirtualJoystick.h
 * @brief 마우스 드래그나 터치 스크린 기반 가상 조이스틱의 2D 축 계산 유틸리티입니다.
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"

namespace sw
{
    /**
     * @struct VirtualJoystick
     * @brief 앵커 중심점, 현재 터치나 마우스 위치, 반경, 데드존으로 정규화된 2D 벡터를 구합니다.
     * @details 반경 · 데드존은 바인딩(`<virtualJoystick>`)이 정한다. 여기에 기본값을 두면 바인딩이 적지 않은 값을 코드가 채운다.
     */
    struct VirtualJoystick final
    {
        /** @brief 현재 위치를 [-1.0, 1.0] 범위의 2D 축 벡터로 바꿉니다. */
        static float2 computeVector( const float2 anchor, const float2 currentPosition, const float32 radius, const float32 deadzone, const float32 outerDeadzone ) noexcept
        {
            const float32 dx     = currentPosition._x - anchor._x;
            const float32 dy     = currentPosition._y - anchor._y;
            const float32 distSq = dx * dx + dy * dy;
            const float32 dist   = MathUtil::sqrt( distSq );

            if ( dist < MathUtil::kLooseEpsilon )
                return float2{ 0.0f, 0.0f };

            const float32 effectiveRadius = radius > MathUtil::kLooseEpsilon ? radius : 64.0f;
            const float32 normalizedDist  = dist / effectiveRadius;
            if ( normalizedDist <= deadzone )
                return float2{ 0.0f, 0.0f };

            const float32 maxRadius   = ( outerDeadzone > deadzone ) ? outerDeadzone : 1.0f;
            const float32 safeSpan    = ( maxRadius - deadzone ) > MathUtil::kLooseEpsilon ? ( maxRadius - deadzone ) : 1.0f;
            const float32 clampedDist = MathUtil::clamp( ( normalizedDist - deadzone ) / safeSpan, 0.0f, 1.0f );

            const float32 dirX = dx / dist;
            const float32 dirY = dy / dist;
            return float2{ dirX * clampedDist, dirY * clampedDist };
        }
    };
} // namespace sw
