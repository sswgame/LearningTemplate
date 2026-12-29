/**
 * @file ReplayFileTestAccess.h
 * @brief 테스트가 `ReplayFile` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/World/Replay/ReplayFile.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "ReplayFileTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ReplayFileTestAccess @brief `ReplayFile` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ReplayFileTestAccess
    {
        static constexpr const utf8* kWrite = "write";

        static void write( const ReplayFile& self, vector<uint8>& outBytes ) { test::ReflectedMethod<void( vector<uint8>& )>::call( self, kWrite, outBytes ); }
    };
} // namespace sw
