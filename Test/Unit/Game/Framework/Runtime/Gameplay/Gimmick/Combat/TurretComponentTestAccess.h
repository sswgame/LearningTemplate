/**
 * @file TurretComponentTestAccess.h
 * @brief 테스트가 `TurretComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Math/VectorMath.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/TurretComponent.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "TurretComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct TurretComponentTestAccess @brief `TurretComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TurretComponentTestAccess
    {
        static constexpr const utf8* kShotCountField = "_shotCount";
        static constexpr const utf8* kStepOnce = "stepOnce";
        static constexpr const utf8* kTryComputeAim = "tryComputeAim";

        static int32 getShotCount( const TurretComponent& self ) { return test::ReflectedFieldRead::read<int32>( self, kShotCountField ); }
        static void  stepOnce( TurretComponent& self ) { test::ReflectedMethod<void()>::call( self, kStepOnce ); }
        static bool  tryComputeAim( const float3& origin, const float3& targetPosition, const float3& targetVelocity, float32 projectileSpeed, float32 gravityScale, float3& outAimPoint, float3& outDirection ) { return test::ReflectedMethod<bool( const float3&, const float3&, const float3&, float32, float32, float3&, float3& )>::callStatic<TurretComponent>( kTryComputeAim, origin, targetPosition, targetVelocity, projectileSpeed, gravityScale, outAimPoint, outDirection ); }
    };
} // namespace sw
