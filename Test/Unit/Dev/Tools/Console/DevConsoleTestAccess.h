/**
 * @file DevConsoleTestAccess.h
 * @brief 테스트가 `DevConsole` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Dev/Tools/Console/DevConsole.h"

#if defined( SW_SHIPPING )
    #error "DevConsoleTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct DevConsoleTestAccess @brief `DevConsole` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct DevConsoleTestAccess
    {
        static const vector<string>& getHistory( const DevConsole& self ) { return self._listHistory; }
        static void                  collectCompletions( const DevConsole& self, string_view line, vector<string>& outListCandidate ) { self.collectCompletions( line, outListCandidate ); }
        static void                  clearOutput( DevConsole& self ) { self.clearOutput(); }
    };
} // namespace sw
