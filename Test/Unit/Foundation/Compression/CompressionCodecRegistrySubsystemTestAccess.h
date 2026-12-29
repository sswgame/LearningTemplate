/**
 * @file CompressionCodecRegistrySubsystemTestAccess.h
 * @brief 테스트가 `CompressionCodecRegistrySubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"

#include "Foundation/Compression/CompressionCodecRegistrySubsystem.h"
#include "Foundation/Compression/ICompressionCodec.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "CompressionCodecRegistrySubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct CompressionCodecRegistrySubsystemTestAccess @brief `CompressionCodecRegistrySubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CompressionCodecRegistrySubsystemTestAccess
    {
        static constexpr const utf8* kBindActive      = "bindActive";
        static constexpr const utf8* kGetActiveTarget = "getActiveTarget";

        static CompressionCodecRegistrySubsystem::ScopedActiveSuspension suspendActive() { return CompressionCodecRegistrySubsystem::ScopedActiveSuspension{ test::ReflectedMethod<Subscription::Target<CompressionCodecRegistrySubsystem, Subscription::Capacity::Single>&()>::callStatic<CompressionCodecRegistrySubsystem>( kGetActiveTarget ) }; }
        static Subscription                                              bindActive( CompressionCodecRegistrySubsystem* pRegistry ) { return test::ReflectedMethod<Subscription( CompressionCodecRegistrySubsystem* )>::callStatic<CompressionCodecRegistrySubsystem>( kBindActive, pRegistry ); }
    };
} // namespace sw
