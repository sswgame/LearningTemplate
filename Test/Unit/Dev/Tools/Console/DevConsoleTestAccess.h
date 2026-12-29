/**
 * @file DevConsoleTestAccess.h
 * @brief 테스트가 `DevConsole` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Dev/Tools/Console/DevConsole.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "DevConsoleTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct DevConsoleTestAccess @brief `DevConsole` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct DevConsoleTestAccess
    {
        static constexpr const utf8* kListHistoryField = "_listHistory";
        static constexpr const utf8* kCollectCompletions = "collectCompletions";
        static constexpr const utf8* kClearOutput = "clearOutput";

        static const vector<string>& getHistory( const DevConsole& self ) { return test::ReflectedFieldRead::readReference<vector<string>>( self, kListHistoryField ); }
        static void                  collectCompletions( const DevConsole& self, string_view line, vector<string>& outListCandidate ) { test::ReflectedMethod<void( string_view, vector<string>& )>::call( self, kCollectCompletions, line, outListCandidate ); }
        static void                  clearOutput( DevConsole& self ) { test::ReflectedMethod<void()>::call( self, kClearOutput ); }
    };
} // namespace sw
