/**
 * @file BugReportTestAccess.h
 * @brief 테스트가 `BugReport` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Dev/Tools/Client/Capture/BugReport.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "BugReportTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct BugReportTestAccess @brief `BugReport` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct BugReportTestAccess
    {
        static constexpr const utf8* kWriteInfo = "writeInfo";

        static bool writeInfo( const BugReport& self, const AbsolutePath& folder ) { return test::ReflectedMethod<bool( const AbsolutePath& )>::call( self, kWriteInfo, folder ); }
    };
} // namespace sw
