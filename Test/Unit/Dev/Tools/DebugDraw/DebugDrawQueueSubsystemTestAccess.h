/**
 * @file DebugDrawQueueSubsystemTestAccess.h
 * @brief 테스트가 `DebugDrawQueueSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Math/MatrixMath.h"
#include "Core/Time/TimeSeconds.h"

#include "Dev/Tools/DebugDraw/DebugDrawQueueSubsystem.h"

#if defined( SW_SHIPPING )
    #error "DebugDrawQueueSubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct DebugDrawQueueSubsystemTestAccess @brief `DebugDrawQueueSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct DebugDrawQueueSubsystemTestAccess
    {
        static const vector<DebugLine>&   getVisibleLines( const DebugDrawQueueSubsystem& self ) { return self._listVisibleLine; }
        static const vector<DebugSphere>& getVisibleSpheres( const DebugDrawQueueSubsystem& self ) { return self._listVisibleSphere; }
        static void                       endFrame( DebugDrawQueueSubsystem& self, GameSeconds deltaTime ) { self.endFrame( deltaTime ); }
        static void                       drawLine( DebugDrawQueueSubsystem& self, const float3& from, const float3& to, const float4& color, Duration durationSeconds = Duration::zero(), const hashed_string& category = {} ) { self.drawLine( from, to, color, durationSeconds, category ); }
        static void                       drawOrientedBox( DebugDrawQueueSubsystem& self, const float3& center, const float3& halfExtent, const quaternion& rotation, const float4& color, Duration durationSeconds = Duration::zero(), const hashed_string& category = {} ) { self.drawOrientedBox( center, halfExtent, rotation, color, durationSeconds, category ); }
        static void                       applyWorldOffset( DebugDrawQueueSubsystem& self, const float3& delta ) { self.applyWorldOffset( delta ); }
        static void                       clear( DebugDrawQueueSubsystem& self ) { self.clear(); }
    };
} // namespace sw
