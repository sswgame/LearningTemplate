/**
 * @file InputSubsystemTestAccess.h
 * @brief 테스트가 `InputSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Memory/Memory.h"

#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/System/Config/InputSettings.h"

#if defined( SW_SHIPPING )
    #error "InputSubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct InputSubsystemTestAccess @brief `InputSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct InputSubsystemTestAccess
    {
        static void   unregisterDevice( InputSubsystem& self, IInputDevice* pDevice ) { self.unregisterDevice( pDevice ); }
        static bool   initialize( InputSubsystem& self, const InputSettings& settings ) { return self.initialize( settings ); }
        static void   shutdown( InputSubsystem& self ) { self.shutdown(); }
        static bool   canPollGamepad( bool bWindowFocused, bool bBackgroundAllowed ) { return InputSubsystem::canPollGamepad( bWindowFocused, bBackgroundAllowed ); }
        static bool   postRawEventAt( InputSubsystem& self, const RawInputEvent& rawEvent, uint32 inputFrame ) { return self.postRawEventAt( rawEvent, inputFrame ); }
        static uint32 getCollectingInputFrame( const InputSubsystem& self ) { return self.getCollectingInputFrame(); }
        static void   registerDevice( InputSubsystem& self, unique_ptr<IInputDevice> pDevice ) { self.registerDevice( std::move( pDevice ) ); }
        static void   postTextComposition( InputSubsystem& self, string_view text ) { self.postTextComposition( text ); }
    };
} // namespace sw
