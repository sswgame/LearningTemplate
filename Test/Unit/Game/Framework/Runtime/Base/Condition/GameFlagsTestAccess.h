/**
 * @file GameFlagsTestAccess.h
 * @brief 테스트가 `GameFlags` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "GameFlagsTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct GameFlagsTestAccess @brief `GameFlags` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GameFlagsTestAccess
    {
        static constexpr const utf8* kRestoreEntries = "restoreEntries";

        static void restoreEntries( GameFlags& self, const vector<GameFlagEntry>& listEntry ) { test::ReflectedMethod<void( const vector<GameFlagEntry>& )>::call( self, kRestoreEntries, listEntry ); }
    };
} // namespace sw
