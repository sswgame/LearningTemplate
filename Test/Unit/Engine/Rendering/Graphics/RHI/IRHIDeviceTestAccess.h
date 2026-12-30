/**
 * @file IRHIDeviceTestAccess.h
 * @brief 테스트가 `IRHIDevice` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Base/RHIDescriptorIndex.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "IRHIDeviceTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct IRHIDeviceTestAccess @brief `IRHIDevice` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct IRHIDeviceTestAccess
    {
        static constexpr const utf8* kTimestampEnabledField = "_bTimestampEnabled";
        static constexpr const utf8* kGPUIdleWaitCountField           = "_gpuIdleWaitCount";
        static constexpr const utf8* kGetPendingReleaseCount = "getPendingReleaseCount";
        static constexpr const utf8* kFlushDeferredHandleReleases = "flushDeferredHandleReleases";
        static constexpr const utf8* kIsValidBufferDesc = "isValidBufferDesc";
        static constexpr const utf8* kActivateReservedBindlessTexture = "activateReservedBindlessTexture";

        static bool   isTimestampEnabled( const IRHIDevice& self ) { return test::ReflectedFieldRead::readReference<atomic<uint8>>( self, kTimestampEnabledField ).load( std::memory_order_relaxed ) != SW_FALSE; }
        static uint64 getGPUIdleWaitCount( const IRHIDevice& self ) { return test::ReflectedFieldRead::readReference<DevCounter>( self, kGPUIdleWaitCountField ).get(); }
        static uint32 getPendingReleaseCount( const IRHIDevice& self ) { return test::ReflectedMethod<uint32()>::call( self, kGetPendingReleaseCount ); }
        static void   flushDeferredHandleReleases( IRHIDevice& self ) { test::ReflectedMethod<void()>::call( self, kFlushDeferredHandleReleases ); }
        static bool   isValidBufferDesc( const RHIBufferDesc& desc, const utf8* pCaller ) { return test::ReflectedMethod<bool( const RHIBufferDesc&, const utf8* )>::callStatic<IRHIDevice>( kIsValidBufferDesc, desc, pCaller ); }
        static bool   activateReservedBindlessTexture( IRHIDevice& self, RHITextureSRVIndex index, RHITextureHandle texture ) { return test::ReflectedMethod<bool( RHITextureSRVIndex, RHITextureHandle )>::call( self, kActivateReservedBindlessTexture, index, texture ); }
    };
} // namespace sw
