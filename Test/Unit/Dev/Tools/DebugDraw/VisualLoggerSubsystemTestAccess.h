/**
 * @file VisualLoggerSubsystemTestAccess.h
 * @brief 테스트가 `VisualLoggerSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Path/AbsolutePath.h"

#include "Dev/Tools/DebugDraw/VisualLoggerSubsystem.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "VisualLoggerSubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct VisualLoggerSubsystemTestAccess @brief `VisualLoggerSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct VisualLoggerSubsystemTestAccess
    {
        static constexpr const utf8* kLoadFromFile = "loadFromFile";
        static constexpr const utf8* kEndFrame = "endFrame";
        static constexpr const utf8* kLogText = "logText";
        static constexpr const utf8* kLogSphere = "logSphere";
        static constexpr const utf8* kLogBox = "logBox";
        static constexpr const utf8* kCollect = "collect";

        static bool loadFromFile( VisualLoggerSubsystem& self, const AbsolutePath& diskPath ) { return test::ReflectedMethod<bool( const AbsolutePath& )>::call( self, kLoadFromFile, diskPath ); }
        static void endFrame( VisualLoggerSubsystem& self ) { test::ReflectedMethod<void()>::call( self, kEndFrame ); }
        static void logText( VisualLoggerSubsystem& self, uint64 objectID, const hashed_string& category, const AbsolutePosition& position, string_view text, const float4& color ) { test::ReflectedMethod<void( uint64, const hashed_string&, const AbsolutePosition&, string_view, const float4& )>::call( self, kLogText, objectID, category, position, text, color ); }
        static void logSphere( VisualLoggerSubsystem& self, uint64 objectID, const hashed_string& category, const AbsolutePosition& center, float32 radius, const float4& color, string_view note = {} ) { test::ReflectedMethod<void( uint64, const hashed_string&, const AbsolutePosition&, float32, const float4&, string_view )>::call( self, kLogSphere, objectID, category, center, radius, color, note ); }
        static void logBox( VisualLoggerSubsystem& self, uint64 objectID, const hashed_string& category, const AbsolutePosition& center, const float3& halfExtent, const float4& color, string_view note = {} ) { test::ReflectedMethod<void( uint64, const hashed_string&, const AbsolutePosition&, const float3&, const float4&, string_view )>::call( self, kLogBox, objectID, category, center, halfExtent, color, note ); }
        static void collect( const VisualLoggerSubsystem& self, uint64 firstFrame, uint64 lastFrame, uint64 objectID, const hashed_string& category, vector<VisualLogEntry>& outListEntry ) { test::ReflectedMethod<void( uint64, uint64, uint64, const hashed_string&, vector<VisualLogEntry>& )>::call( self, kCollect, firstFrame, lastFrame, objectID, category, outListEntry ); }
    };
} // namespace sw
