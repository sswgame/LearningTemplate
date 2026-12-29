/**
 * @file ControlSystemTestAccess.h
 * @brief 테스트가 `ControlSystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Platform/Input/InputSubsystem.h"

#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"

#if defined( SW_SHIPPING )
    #error "ControlSystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ControlSystemTestAccess @brief `ControlSystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ControlSystemTestAccess
    {
        static void                        setInputSubsystem( ControlSystem& self, InputSubsystem* pInput ) { self._pInputOverride = pInput; }
        static const ControlIntentHistory& getHistory( const ControlSystem& self ) { return self._history; }
        static void                        setRecording( ControlSystem& self, bool bRecording, int32 capacityTicks = ControlIntentHistory::kDefaultCapacityTicks ) { self.setRecording( bRecording, capacityTicks ); }
        static bool                        isRecording( const ControlSystem& self ) { return self.isRecording(); }
    };
} // namespace sw
