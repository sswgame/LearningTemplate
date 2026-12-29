/**
 * @file VisualLoggerSubsystemTestAccess.h
 * @brief 테스트가 `VisualLoggerSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Path/AbsolutePath.h"

#include "Dev/Tools/DebugDraw/VisualLoggerSubsystem.h"

#if defined( SW_SHIPPING )
    #error "VisualLoggerSubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct VisualLoggerSubsystemTestAccess @brief `VisualLoggerSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct VisualLoggerSubsystemTestAccess
    {
        static bool loadFromFile( VisualLoggerSubsystem& self, const AbsolutePath& diskPath ) { return self.loadFromFile( diskPath ); }
        static void endFrame( VisualLoggerSubsystem& self ) { self.endFrame(); }
        static void logText( VisualLoggerSubsystem& self, uint64 objectID, const hashed_string& category, const AbsolutePosition& position, string_view text, const float4& color ) { self.logText( objectID, category, position, text, color ); }
        static void logSphere( VisualLoggerSubsystem& self, uint64 objectID, const hashed_string& category, const AbsolutePosition& center, float32 radius, const float4& color, string_view note = {} ) { self.logSphere( objectID, category, center, radius, color, note ); }
        static void logBox( VisualLoggerSubsystem& self, uint64 objectID, const hashed_string& category, const AbsolutePosition& center, const float3& halfExtent, const float4& color, string_view note = {} ) { self.logBox( objectID, category, center, halfExtent, color, note ); }
        static void collect( const VisualLoggerSubsystem& self, uint64 firstFrame, uint64 lastFrame, uint64 objectID, const hashed_string& category, vector<VisualLogEntry>& outListEntry ) { self.collect( firstFrame, lastFrame, objectID, category, outListEntry ); }
    };
} // namespace sw
