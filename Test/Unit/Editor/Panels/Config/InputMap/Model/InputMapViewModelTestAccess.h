/**
 * @file InputMapViewModelTestAccess.h
 * @brief 테스트가 `InputMapViewModel` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Editor/Panels/Config/InputMap/Model/InputMapViewModel.h"

#include "Engine/Platform/Input/InputSubsystem.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "InputMapViewModelTestAccess.h is test-only"
#endif

namespace sw::editor
{
    /** @struct InputMapViewModelTestAccess @brief `InputMapViewModel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct InputMapViewModelTestAccess
    {
        static constexpr const utf8* kGatherDeviceStateFrom = "gatherDeviceStateFrom";

        static constexpr const utf8* kParseSourceListText = "parseSourceListText";
        static constexpr const utf8* kFinishSlotCapture = "finishSlotCapture";

        static bool parseSourceListText( string_view text, vector<InputMapSourceText>& outListSource ) { return test::ReflectedMethod<bool( string_view, vector<InputMapSourceText>& )>::callStatic<InputMapViewModel>( kParseSourceListText, text, outListSource ); }
        static void gatherDeviceState( const InputSubsystem& input, InputMapDeviceState& outState ) { test::ReflectedMethod<void( const InputSubsystem&, InputMapDeviceState& )>::callStatic<InputMapViewModel>( kGatherDeviceStateFrom, input, outState ); }
        static bool finishSlotCapture( InputMapViewModel& self, const InputKey& slot ) { return test::ReflectedMethod<bool( const InputKey& )>::call( self, kFinishSlotCapture, slot ); }
    };
} // namespace sw::editor
