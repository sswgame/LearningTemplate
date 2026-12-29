/**
 * @file ScenePhysicsSubsystemTestAccess.h
 * @brief 테스트가 `ScenePhysicsSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Base/PassKey.h"
#include "Core/Concurrency/DevCounter.h"

#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "ScenePhysicsSubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ScenePhysicsSubsystemTestAccess @brief `ScenePhysicsSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ScenePhysicsSubsystemTestAccess
    {
        static constexpr const utf8* kOpenReadScope = "openReadScope";
        static constexpr const utf8* kGetFloorCheckCount = "getFloorCheckCount";
        static constexpr const utf8* kStep = "step";

        static ScopedPhysicsRead                    openReadScope( ScenePhysicsSubsystem& self ) { return test::ReflectedMethod<ScopedPhysicsRead()>::call( self, kOpenReadScope ); }
        static WorkerIdleKey<ScenePhysicsSubsystem> closeReadScope( ScenePhysicsSubsystem& self, ScopedPhysicsRead scope ) { return self.closeReadScope( std::move( scope ) ); }
        static const DevCounter&                    getFloorCheckCount( const ScenePhysicsSubsystem& self ) { return test::ReflectedMethod<const DevCounter&()>::call( self, kGetFloorCheckCount ); }
        static void                                 step( ScenePhysicsSubsystem& self, GameSeconds frameTime ) { test::ReflectedMethod<void( GameSeconds )>::call( self, kStep, frameTime ); }
    };
} // namespace sw
