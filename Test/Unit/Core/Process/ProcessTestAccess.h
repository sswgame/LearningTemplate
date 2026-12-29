/**
 * @file ProcessTestAccess.h
 * @brief 테스트가 `Process` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Process/Process.h"

#if defined( SW_SHIPPING )
    #error "ProcessTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ProcessTestAccess @brief `Process` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ProcessTestAccess
    {
        static bool isOpenableURL( string_view url ) { return Process::isOpenableURL( url ); }
        static void closeInput( Process& self ) { self.closeInput(); }
        static bool isValidEnvironmentName( string_view name ) { return Process::isValidEnvironmentName( name ); }
    };
} // namespace sw
