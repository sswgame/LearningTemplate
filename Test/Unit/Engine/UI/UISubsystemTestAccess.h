/**
 * @file UISubsystemTestAccess.h
 * @brief 테스트가 `UISubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Text/FontSubsystem.h"
#include "Engine/UI/UISubsystem.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "UISubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct UISubsystemTestAccess @brief `UISubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct UISubsystemTestAccess
    {
        static constexpr const utf8* kInitialize = "initialize";
        static constexpr const utf8* kShutdown = "shutdown";
        static constexpr const utf8* kBeginUpdate = "beginUpdate";
        static constexpr const utf8* kSetOnScreenSuppressed = "setOnScreenSuppressed";
        static constexpr const utf8* kComputeViewport = "computeViewport";

        static bool       initialize( UISubsystem& self, InputSubsystem& inputManager, FontSubsystem* pFontSubsystem, const AssetID& assetID = {} ) { return test::ReflectedMethod<bool( InputSubsystem&, FontSubsystem*, const AssetID& )>::call( self, kInitialize, inputManager, pFontSubsystem, assetID ); }
        static void       shutdown( UISubsystem& self ) { test::ReflectedMethod<void()>::call( self, kShutdown ); }
        static void       beginUpdate( UISubsystem& self, RealSeconds unscaledDeltaTime, const UIViewport& viewport ) { test::ReflectedMethod<void( RealSeconds, const UIViewport& )>::call( self, kBeginUpdate, unscaledDeltaTime, viewport ); }
        static void       setOnScreenSuppressed( UISubsystem& self, bool bSuppressed ) { test::ReflectedMethod<void( bool )>::call( self, kSetOnScreenSuppressed, bSuppressed ); }
        static UIViewport computeViewport( const UISubsystem& self, const float2& physicalSize, float32 contentScale, const float4& platformSafeInsets ) { return test::ReflectedMethod<UIViewport( const float2&, float32, const float4& )>::call( self, kComputeViewport, physicalSize, contentScale, platformSafeInsets ); }
    };
} // namespace sw
