/**
 * @file DevCommandRegistrySubsystemTestAccess.h
 * @brief 테스트가 `DevCommandRegistrySubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#if defined( SW_SHIPPING )
    #error "DevCommandRegistrySubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct DevCommandRegistrySubsystemTestAccess @brief `DevCommandRegistrySubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct DevCommandRegistrySubsystemTestAccess
    {
        static DevCommandResult run( const DevCommandRegistration& command, const vector<string>& listArgument ) { return DevCommandRegistrySubsystem::run( command, listArgument ); }
    };
} // namespace sw
