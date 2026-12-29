/**
 * @file UISubsystemTestAccess.h
 * @brief 테스트가 `UISubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Text/FontSubsystem.h"
#include "Engine/UI/UISubsystem.h"

#if defined( SW_SHIPPING )
    #error "UISubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct UISubsystemTestAccess @brief `UISubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct UISubsystemTestAccess
    {
        static bool       initialize( UISubsystem& self, InputSubsystem& inputManager, FontSubsystem* pFontSubsystem, const AssetID& assetID = {} ) { return self.initialize( inputManager, pFontSubsystem, assetID ); }
        static void       shutdown( UISubsystem& self ) { self.shutdown(); }
        static void       beginUpdate( UISubsystem& self, RealSeconds unscaledDeltaTime, const UIViewport& viewport ) { self.beginUpdate( unscaledDeltaTime, viewport ); }
        static void       setOnScreenSuppressed( UISubsystem& self, bool bSuppressed ) { self.setOnScreenSuppressed( bSuppressed ); }
        static UIViewport computeViewport( const UISubsystem& self, const float2& physicalSize, float32 contentScale, const float4& platformSafeInsets ) { return self.computeViewport( physicalSize, contentScale, platformSafeInsets ); }
    };
} // namespace sw
