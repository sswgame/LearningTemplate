/**
 * @file DebugDrawQueueSubsystemTestAccess.h
 * @brief 테스트가 `DebugDrawQueueSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Math/MatrixMath.h"
#include "Core/Time/TimeSeconds.h"

#include "Dev/Tools/DebugDraw/DebugDrawQueueSubsystem.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "DebugDrawQueueSubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct DebugDrawQueueSubsystemTestAccess @brief `DebugDrawQueueSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct DebugDrawQueueSubsystemTestAccess
    {
        static constexpr const utf8* kDrawLocalLine = "drawLocalLine";
        static constexpr const utf8* kDrawLocalOrientedBox = "drawLocalOrientedBox";

        static constexpr const utf8* kListVisibleLineField = "_listVisibleLine";
        static constexpr const utf8* kListVisibleSphereField = "_listVisibleSphere";
        static constexpr const utf8* kEndFrame = "endFrame";
        static constexpr const utf8* kApplyWorldOffset = "applyWorldOffset";
        static constexpr const utf8* kClear = "clear";

        static const vector<DebugLine>&   getVisibleLines( const DebugDrawQueueSubsystem& self ) { return test::ReflectedFieldRead::readReference<vector<DebugLine>>( self, kListVisibleLineField ); }
        static const vector<DebugSphere>& getVisibleSpheres( const DebugDrawQueueSubsystem& self ) { return test::ReflectedFieldRead::readReference<vector<DebugSphere>>( self, kListVisibleSphereField ); }
        static void                       endFrame( DebugDrawQueueSubsystem& self, GameSeconds deltaTime ) { test::ReflectedMethod<void( GameSeconds )>::call( self, kEndFrame, deltaTime ); }
        static void                       drawLine( DebugDrawQueueSubsystem& self, const float3& from, const float3& to, const float4& color, Duration durationSeconds = Duration::zero(), const hashed_string& category = {} ) { test::ReflectedMethod<void( const float3&, const float3&, const float4&, Duration, const hashed_string& )>::call( self, kDrawLocalLine, from, to, color, durationSeconds, category ); }
        static void                       drawOrientedBox( DebugDrawQueueSubsystem& self, const float3& center, const float3& halfExtent, const quaternion& rotation, const float4& color, Duration durationSeconds = Duration::zero(), const hashed_string& category = {} ) { test::ReflectedMethod<void( const float3&, const float3&, const quaternion&, const float4&, Duration, const hashed_string& )>::call( self, kDrawLocalOrientedBox, center, halfExtent, rotation, color, durationSeconds, category ); }
        static void                       applyWorldOffset( DebugDrawQueueSubsystem& self, const float3& delta ) { test::ReflectedMethod<void( const float3& )>::call( self, kApplyWorldOffset, delta ); }
        static void                       clear( DebugDrawQueueSubsystem& self ) { test::ReflectedMethod<void()>::call( self, kClear ); }
    };
} // namespace sw
