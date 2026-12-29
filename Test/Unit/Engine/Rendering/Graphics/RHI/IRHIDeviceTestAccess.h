/**
 * @file IRHIDeviceTestAccess.h
 * @brief 테스트가 `IRHIDevice` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Base/RHIDescriptorIndex.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"

#if defined( SW_SHIPPING )
    #error "IRHIDeviceTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct IRHIDeviceTestAccess @brief `IRHIDevice` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct IRHIDeviceTestAccess
    {
        static bool   isTimestampEnabled( const IRHIDevice& self ) { return self._bTimestampEnabled.load( std::memory_order_relaxed ) != SW_FALSE; }
        static uint32 getPendingReleaseCount( const IRHIDevice& self ) { return self.getPendingReleaseCount(); }
        static void   flushDeferredHandleReleases( IRHIDevice& self ) { self.flushDeferredHandleReleases(); }
        static bool   isValidBufferDesc( const RHIBufferDesc& desc, const utf8* pCaller ) { return IRHIDevice::isValidBufferDesc( desc, pCaller ); }
        static bool   activateReservedBindlessTexture( IRHIDevice& self, RHITextureSRVIndex index, RHITextureHandle texture ) { return self.activateReservedBindlessTexture( index, texture ); }
    };
} // namespace sw
