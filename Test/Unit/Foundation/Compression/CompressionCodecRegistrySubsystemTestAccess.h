/**
 * @file CompressionCodecRegistrySubsystemTestAccess.h
 * @brief 테스트가 `CompressionCodecRegistrySubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Memory/Memory.h"

#include "Foundation/Compression/CompressionCodecRegistrySubsystem.h"
#include "Foundation/Compression/CompressionCodecType.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "CompressionCodecRegistrySubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct CompressionCodecRegistrySubsystemTestAccess @brief `CompressionCodecRegistrySubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CompressionCodecRegistrySubsystemTestAccess
    {
        static constexpr const utf8* kBindActive = "bindActive";
        static constexpr const utf8* kGetCodec = "getCodec";
        static constexpr const utf8* kGetActiveSlot = "getActiveSlot";

        static CompressionCodecRegistrySubsystem::ScopedActiveSuspension suspendActive() { return CompressionCodecRegistrySubsystem::ScopedActiveSuspension{ test::ReflectedMethod<ObserverSlot<CompressionCodecRegistrySubsystem>&()>::callStatic<CompressionCodecRegistrySubsystem>( kGetActiveSlot ) }; }
        static CompressionCodecRegistrySubsystem::ActiveSubscription     bindActive( CompressionCodecRegistrySubsystem* pRegistry ) { return test::ReflectedMethod<CompressionCodecRegistrySubsystem::ActiveSubscription( CompressionCodecRegistrySubsystem* )>::callStatic<CompressionCodecRegistrySubsystem>( kBindActive, pRegistry ); }
        static shared_ptr<ICompressionCodec>                             getCodec( const CompressionCodecRegistrySubsystem& self, CompressionCodecType type ) { return test::ReflectedMethod<shared_ptr<ICompressionCodec>( CompressionCodecType )>::call( self, kGetCodec, type ); }
    };
} // namespace sw
