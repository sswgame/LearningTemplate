/**
 * @file PhysicsSubsystemTestAccess.h
 * @brief 테스트가 `PhysicsSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/World/Physics/IPhysicsSceneFwd.h"
#include "Engine/World/Physics/PhysicsSubsystem.h"

#if defined( SW_SHIPPING )
    #error "PhysicsSubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct PhysicsSubsystemTestAccess @brief `PhysicsSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PhysicsSubsystemTestAccess
    {
        static unique_ptr<IPhysicsScene3D> createScene3D( const PhysicsSubsystem& self, const PhysicsSettings& settings ) { return self.createScene3D( settings ); }
        static unique_ptr<IPhysicsScene2D> createScene2D( const PhysicsSubsystem& self, const PhysicsSettings& settings ) { return self.createScene2D( settings ); }
    };
} // namespace sw
