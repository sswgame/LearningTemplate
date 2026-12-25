/**
 * @file SceneLinkTransform.h
 * @brief 링크(경계)를 넘는 변환입니다. 순간 이동 · 속도 · 시선이 이 값 하나를 읽습니다(경계 너머 렌더 · 소리도 같은 값을 쓸 자리입니다).
 * @details 언리얼 포털 · 고도 `Transform3D` 곱처럼 "입구 → 출구" 강체 변환 하나다. 배율은 다루지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/Math/VectorMath.h"

namespace sw
{
    /**
     * @struct SceneLinkTransform
     * @brief 입구 쪽 월드 값을 출구 쪽 월드 값으로 옮기는 강체 변환입니다.
     */
    struct SceneLinkTransform
    {
        static constexpr float32 kUprightCosine        = 0.999f; ///< 위 방향의 y 가 이보다 작으면 기운 링크
        static constexpr float32 kMinHorizontalSquared = 0.01f;  ///< 앞 방향의 수평 성분 제곱이 이보다 작으면 수직

        quaternion _rotation{};      ///< 입구 쪽 월드 방향 → 출구 쪽 월드 방향
        float3     _entryPosition{}; ///< 입구 경계의 가운데(월드)
        float3     _exitPosition{};  ///< 출구의 가운데(월드)

        /**
         * @brief 입구 · 출구의 월드 자세로 변환을 만듭니다.
         * @param bTurnAround 사각형 문처럼 앞(+Z)으로 들어가 앞(+Z)으로 나오면 true 입니다(입구의 위 축으로 반 바퀴). 닫힌 볼륨은 안의 상대 자리를 그대로 옮기므로 false 입니다.
         */
        [[nodiscard]] static SceneLinkTransform make( const float3& entryPosition, const quaternion& entryRotation, const float3& exitPosition, const quaternion& exitRotation,
                                                      bool bTurnAround )
        {
            quaternion toEntryLocal = entryRotation.conjugate();
            if ( bTurnAround )
                toEntryLocal = quaternion::concatenate( toEntryLocal, quaternion::makeFromAxisAngle( float3::Up, MathUtil::kPi ) );
            SceneLinkTransform link;
            link._rotation      = quaternion::concatenate( toEntryLocal, exitRotation );
            link._entryPosition = entryPosition;
            link._exitPosition  = exitPosition;
            return link;
        }

        /** @brief 월드 점을 옮깁니다. */
        [[nodiscard]] float3 transformPoint( const float3& position ) const { return _exitPosition + _rotation.rotateVector( position - _entryPosition ); }
        /** @brief `transformPoint` 의 반대 — 출구 쪽 점이 입구 너머로 보이는 자리입니다. */
        [[nodiscard]] float3 inverseTransformPoint( const float3& position ) const { return _entryPosition + _rotation.conjugate().rotateVector( position - _exitPosition ); }
        /** @brief 방향 · 속도 · 힘을 옮깁니다(길이는 그대로). */
        [[nodiscard]] float3 transformDirection( const float3& direction ) const { return _rotation.rotateVector( direction ); }
        /** @brief 월드 회전을 옮깁니다. */
        [[nodiscard]] quaternion transformRotation( const quaternion& rotation ) const { return quaternion::concatenate( rotation, _rotation ); }
        /** @brief 곧게 선 것(캐릭터 · 조종 시선)의 요를 옮깁니다. */
        [[nodiscard]] float32 transformYaw( float32 yaw ) const { return computeUprightYaw( transformRotation( quaternion::makeFromYawPitchRoll( yaw, 0.0f, 0.0f ) ) ); }
        /** @brief 위 방향이 기우는 링크(바닥 · 벽 · 천장 사이)면 true 입니다. */
        [[nodiscard]] bool isTilted() const { return transformDirection( float3::Up )._y < kUprightCosine; }

        /** @brief @p rotation 을 곧게 세웠을 때의 요입니다. 앞이 수직이면 위 방향에서 고릅니다. */
        [[nodiscard]] static float32 computeUprightYaw( const quaternion& rotation )
        {
            const float3 forward = rotation.getForwardVector();
            if ( forward._x * forward._x + forward._z * forward._z > kMinHorizontalSquared )
                return OrientationUtil::computeYaw( forward );
            const float3 up = rotation.rotateVector( float3::Up );
            return OrientationUtil::computeYaw( forward._y < 0.0f ? up : up * -1.0f );
        }
    };
} // namespace sw
