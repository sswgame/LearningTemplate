/**
 * @file InputSubsystemTestAccess.h
 * @brief 테스트가 `InputSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Memory/Memory.h"

#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/System/Config/InputSettings.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "InputSubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct InputSubsystemTestAccess @brief `InputSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct InputSubsystemTestAccess
    {
        static constexpr const utf8* kUnregisterDevice = "unregisterDevice";
        static constexpr const utf8* kInitialize = "initialize";
        static constexpr const utf8* kShutdown = "shutdown";
        static constexpr const utf8* kCanPollGamepad = "canPollGamepad";
        static constexpr const utf8* kPostRawEventAt = "postRawEventAt";
        static constexpr const utf8* kGetCollectingInputFrame = "getCollectingInputFrame";
        static constexpr const utf8* kRegisterDevice = "registerDevice";
        static constexpr const utf8* kPostTextComposition = "postTextComposition";

        static void   unregisterDevice( InputSubsystem& self, IInputDevice* pDevice ) { test::ReflectedMethod<void( IInputDevice* )>::call( self, kUnregisterDevice, pDevice ); }
        static bool   initialize( InputSubsystem& self, const InputSettings& settings ) { return test::ReflectedMethod<bool( const InputSettings& )>::call( self, kInitialize, settings ); }
        static void   shutdown( InputSubsystem& self ) { test::ReflectedMethod<void()>::call( self, kShutdown ); }
        static bool   canPollGamepad( bool bWindowFocused, bool bBackgroundAllowed ) { return test::ReflectedMethod<bool( bool, bool )>::callStatic<InputSubsystem>( kCanPollGamepad, bWindowFocused, bBackgroundAllowed ); }
        static bool   postRawEventAt( InputSubsystem& self, const RawInputEvent& rawEvent, uint32 inputFrame ) { return test::ReflectedMethod<bool( const RawInputEvent&, uint32 )>::call( self, kPostRawEventAt, rawEvent, inputFrame ); }
        static uint32 getCollectingInputFrame( const InputSubsystem& self ) { return test::ReflectedMethod<uint32()>::call( self, kGetCollectingInputFrame ); }
        static void   registerDevice( InputSubsystem& self, unique_ptr<IInputDevice> pDevice ) { test::ReflectedMethod<void( unique_ptr<IInputDevice> )>::call( self, kRegisterDevice, std::move( pDevice ) ); }
        static void   postTextComposition( InputSubsystem& self, string_view text ) { test::ReflectedMethod<void( string_view )>::call( self, kPostTextComposition, text ); }
    };
} // namespace sw
