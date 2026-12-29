/**
 * @file SplashWindowTestAccess.h
 * @brief 테스트가 `SplashWindow` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Platform/Window/SplashWindow.h"

#if defined( SW_SHIPPING )
    #error "SplashWindowTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct SplashWindowTestAccess @brief `SplashWindow` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SplashWindowTestAccess
    {
        static bool isOpen( const SplashWindow& self ) { return self._bOpen == SW_TRUE; }
        static void scaleBgraImage( const uint8* pSource, uint32 sourceWidth, uint32 sourceHeight, uint8* pOutPixel, uint32 destinationWidth, uint32 destinationHeight ) { SplashWindow::scaleBgraImage( pSource, sourceWidth, sourceHeight, pOutPixel, destinationWidth, destinationHeight ); }
        static bool initialize( SplashWindow& self, const utf8* pTitle, const utf8* pInitialStatus, uint32 width, uint32 height ) { return self.initialize( pTitle, pInitialStatus, width, height ); }
    };
} // namespace sw
