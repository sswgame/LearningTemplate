/**
 * @file ControlSystemTestAccess.h
 * @brief 테스트가 `ControlSystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Platform/Input/InputSubsystem.h"

#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "ControlSystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ControlSystemTestAccess @brief `ControlSystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ControlSystemTestAccess
    {
        static constexpr const utf8* kInputOverrideField = "_pInputOverride";
        static constexpr const utf8* kHistoryField = "_history";
        static constexpr const utf8* kSetRecording = "setRecording";
        static constexpr const utf8* kIsRecording = "isRecording";

        static void                        setInputSubsystem( ControlSystem& self, InputSubsystem* pInput ) { test::ReflectedFieldRead::edit<InputSubsystem*>( self, kInputOverrideField ) = pInput; }
        static const ControlIntentHistory& getHistory( const ControlSystem& self ) { return test::ReflectedFieldRead::readReference<ControlIntentHistory>( self, kHistoryField ); }
        static void                        setRecording( ControlSystem& self, bool bRecording, int32 capacityTicks = ControlIntentHistory::kDefaultCapacityTicks ) { test::ReflectedMethod<void( bool, int32 )>::call( self, kSetRecording, bRecording, capacityTicks ); }
        static bool                        isRecording( const ControlSystem& self ) { return test::ReflectedMethod<bool()>::call( self, kIsRecording ); }
    };
} // namespace sw
