/**
 * @file TurretComponentTestAccess.h
 * @brief 테스트가 `TurretComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Math/VectorMath.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/TurretComponent.h"

#if defined( SW_SHIPPING )
    #error "TurretComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct TurretComponentTestAccess @brief `TurretComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TurretComponentTestAccess
    {
        static int32 getShotCount( const TurretComponent& self ) { return self._shotCount; }
        static void  stepOnce( TurretComponent& self ) { self.stepOnce(); }
        static bool  tryComputeAim( const float3& origin, const float3& targetPosition, const float3& targetVelocity, float32 projectileSpeed, float32 gravityScale, float3& outAimPoint, float3& outDirection ) { return TurretComponent::tryComputeAim( origin, targetPosition, targetVelocity, projectileSpeed, gravityScale, outAimPoint, outDirection ); }
    };
} // namespace sw
