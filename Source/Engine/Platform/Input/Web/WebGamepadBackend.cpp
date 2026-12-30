#include "pch.h"

#include "Engine/Platform/Input/Web/WebGamepadBackend.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Platform/Window/GenericWindow.h"
#include "Engine/Platform/Window/MainWindowSubsystem.h"

#include <emscripten/html5.h>

namespace sw
{
    WebGamepadBackend::WebGamepadBackend( uint32 padIndex )
        : _motion{ padIndex }
        , _padIndex{ padIndex }
        , _bMappingReported{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void WebGamepadBackend::poll( GamepadDevice& pad, float32 deltaTime )
    {
        // Gamepad API 는 끌어 읽는다 — 읽기 전에 표본을 떠야 한다(https://emscripten.org/docs/api_reference/html5.h.html#c.emscripten_sample_gamepad_data).
        // 브라우저는 사용자가 패드를 한 번 누르기 전에는 패드를 보이지 않는다(Gamepad 명세의 지문 막기) — 그때까지는 끊긴 칸이다.
        EmscriptenGamepadEvent state{};
        const bool             bSampled        = emscripten_sample_gamepad_data() == EMSCRIPTEN_RESULT_SUCCESS && emscripten_get_num_gamepads() > static_cast<int>( _padIndex );
        const bool             bPresent        = bSampled && emscripten_get_gamepad_status( static_cast<int>( _padIndex ), &state ) == EMSCRIPTEN_RESULT_SUCCESS && state.connected;
        const bool             bStandard       = bPresent && string_view( state.mapping ) == "standard";
        const bool             bUnknownMapping = bPresent && bStandard == false;
        if ( bUnknownMapping && _bMappingReported == SW_FALSE )
        {
            // 배치를 모르는 패드는 버튼 번호의 뜻이 패드마다 다르다 — 짐작해 옮기지 않고 연결하지 않는다.
            SW_LOG_ERROR_ID( "PlatformInput.GamepadNotStandard", "Gamepad %# ('%#') does not report the standard mapping ('%#') - it is not connected", _padIndex, state.id, state.mapping );
            _bMappingReported = SW_TRUE;
        }
        pad.setHardwareConnected( bStandard );
        if ( bStandard == false )
        {
            _motion.release( pad );
            return;
        }
        const GenericWindow* const pWindow = MainWindowSubsystem::findMainWindow();
        _motion.poll( pad, deltaTime, pWindow != nullptr && pWindow->isMotionSensorWanted() );
        pad.setButtonMask( PlatformGamepadLayout::makeStandardButtonMask( state.digitalButton, static_cast<uint32>( MathUtil::min( state.numButtons, static_cast<int>( PlatformGamepadLayout::kStandardButtonCount ) ) ) ) );
        if ( state.numAxes >= static_cast<int>( PlatformGamepadLayout::kStandardAxisCount ) )
        {
            pad.setAxis( GamepadDevice::Axis::LeftX, static_cast<float32>( state.axis[0] ) );
            pad.setAxis( GamepadDevice::Axis::LeftY, PlatformGamepadLayout::toEngineStickY( static_cast<float32>( state.axis[1] ) ) );
            pad.setAxis( GamepadDevice::Axis::RightX, static_cast<float32>( state.axis[2] ) );
            pad.setAxis( GamepadDevice::Axis::RightY, PlatformGamepadLayout::toEngineStickY( static_cast<float32>( state.axis[3] ) ) );
        }
        if ( state.numButtons > static_cast<int>( PlatformGamepadLayout::kStandardRightTrigger ) )
        {
            pad.setAxis( GamepadDevice::Axis::LeftTrigger, static_cast<float32>( state.analogButton[PlatformGamepadLayout::kStandardLeftTrigger] ) );
            pad.setAxis( GamepadDevice::Axis::RightTrigger, static_cast<float32>( state.analogButton[PlatformGamepadLayout::kStandardRightTrigger] ) );
        }
    }
} // namespace sw
