/**
 * @file RigidTransform.h
 * @brief 스케일 없는 자세(자리 + 회전)입니다. 랙 보정 바디 · 파괴 덩어리 보간 표본 · 바퀴 자세 · 리그 제약 · 물리 디버그 그리기가 함께 쓴다.
 * @details 유니티 `Pose` · Unity.Mathematics `RigidTransform` 자리다. 언리얼 `FTransform` 은 스케일을 들어 자세만 오가는 자리에서 칸이 남는다.
 *          바퀴 자세가 물리 서술 헤더의 칸이라 통합 헤더 `Math.h` 가 이것을 든다(pch 안). 그래서 다른 헤더를 include 하지 않는다.
 */
#pragma once
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"

namespace sw
{
    /** @brief 자리와 회전 한 세트입니다. 좌표계는 엔진과 같다(행 벡터, `float3::transform`). 광선을 옮기는 일은 `Ray::moveWithBody`. */
    struct RigidTransform
    {
        float3     _position{};
        quaternion _rotation{};

        /** @brief 행렬의 자리와 회전입니다. 배율은 버리고, 축 길이가 0 이라 회전을 풀 수 없으면 회전은 항등입니다(`float4x4::decomposeLossy`). */
        [[nodiscard]] static RigidTransform fromMatrix( const float4x4& matrix )
        {
            float3         scale{};
            RigidTransform pose{};
            static_cast<void>( matrix.decomposeLossy( scale, pose._rotation, pose._position ) ); // 실패해도 자리는 채우고 회전은 항등이다
            pose._rotation = pose._rotation.normalized();
            return pose;
        }

        /** @brief 이 자세의 로컬 점 @p local 을 바깥(부모 · 월드)으로 옮깁니다. */
        [[nodiscard]] float3 transformPosition( const float3& local ) const { return _position + float3::transform( local, _rotation ); }

        /** @brief @p child 를 이 자세 기준으로 봅니다(스케일 없이). */
        [[nodiscard]] RigidTransform makeRelative( const RigidTransform& child ) const
        {
            const quaternion inverse = _rotation.inverse();
            return RigidTransform{ float3::transform( child._position - _position, inverse ), ( inverse * child._rotation ).normalized() };
        }

        /** @brief 상대 자세 @p relative 를 이 자세 위에 얹습니다(`makeRelative` 의 짝). */
        [[nodiscard]] RigidTransform compose( const RigidTransform& relative ) const
        {
            return RigidTransform{ _position + float3::transform( relative._position, _rotation ), ( _rotation * relative._rotation ).normalized() };
        }
    };
} // namespace sw
