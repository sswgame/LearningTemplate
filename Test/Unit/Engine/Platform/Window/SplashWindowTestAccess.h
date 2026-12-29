/**
 * @file SplashWindowTestAccess.h
 * @brief 테스트가 `SplashWindow` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Platform/Window/SplashWindow.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "SplashWindowTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct SplashWindowTestAccess @brief `SplashWindow` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SplashWindowTestAccess
    {
        static constexpr const utf8* kOpenField = "_bOpen";
        static constexpr const utf8* kScaleBgraImage = "scaleBgraImage";
        static constexpr const utf8* kInitialize = "initialize";

        static bool isOpen( const SplashWindow& self ) { return test::ReflectedFieldRead::read<bool>( self, kOpenField ); }
        static void scaleBgraImage( const uint8* pSource, uint32 sourceWidth, uint32 sourceHeight, uint8* pOutPixel, uint32 destinationWidth, uint32 destinationHeight ) { test::ReflectedMethod<void( const uint8*, uint32, uint32, uint8*, uint32, uint32 )>::callStatic<SplashWindow>( kScaleBgraImage, pSource, sourceWidth, sourceHeight, pOutPixel, destinationWidth, destinationHeight ); }
        static bool initialize( SplashWindow& self, const utf8* pTitle, const utf8* pInitialStatus, uint32 width, uint32 height ) { return test::ReflectedMethod<bool( const utf8*, const utf8*, uint32, uint32 )>::call( self, kInitialize, pTitle, pInitialStatus, width, height ); }
    };
} // namespace sw
