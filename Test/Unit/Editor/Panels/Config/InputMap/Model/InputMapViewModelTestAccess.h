/**
 * @file InputMapViewModelTestAccess.h
 * @brief 테스트가 `InputMapViewModel` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Editor/Panels/Config/InputMap/Model/InputMapViewModel.h"

#include "Engine/Platform/Input/InputSubsystem.h"

#if defined( SW_SHIPPING )
    #error "InputMapViewModelTestAccess.h is test-only"
#endif

namespace sw::editor
{
    /** @struct InputMapViewModelTestAccess @brief `InputMapViewModel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct InputMapViewModelTestAccess
    {
        static bool parseSourceListText( string_view text, vector<InputMapSourceText>& outListSource ) { return InputMapViewModel::parseSourceListText( text, outListSource ); }
        static void gatherDeviceState( const InputSubsystem& input, InputMapDeviceState& outState ) { InputMapViewModel::gatherDeviceState( input, outState ); }
        static bool finishSlotCapture( InputMapViewModel& self, const InputKey& slot ) { return self.finishSlotCapture( slot ); }
    };
} // namespace sw::editor
