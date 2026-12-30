/**
 * @file PlatformInputSubsystem.cpp
 * @brief 콜백 입력 창(웹 · Android)의 입력 플랫폼 훅입니다. 창이 실은 `PlatformInputEvent` 를 엔진 원시 이벤트로 옮깁니다.
 * @details 키 번호와 패드는 OS 폴더가 옮긴다(`PlatformInputConverter` — 웹은 DOM `KeyboardEvent.code`, Android 는 `AKEYCODE_*`). 커서 모양 · 숨김은 창이 한다(웹 캔버스 CSS cursor, Android 는 커서가 없다).
 *          포인터 잠금은 창이 묶는다(`GenericWindow::setPointerLock` — 웹은 Pointer Lock API, Android 는 묶지 않는다). 잠긴 동안의 이동은 `PointerRelative` 다.
 *          패드: 웹은 Gamepad API 를 프레임마다 읽고(standard 배치만 — `PlatformGamepadLayout`), Android 는 창이 패드 입력 장치의 키 · 축 이벤트와 연결 · 끊김을
 *          패드 칸 번호로 실어 보낸다. 둘 다 가상 입력 · 재생과 같은 원시 이벤트 길(`makeGamepad*`)로 들어온다.
 */
#include "pch.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Platform/Input/Core/Key.h"
#include "Engine/Platform/Input/Device/EvdevGamepadLayout.h"
#include "Engine/Platform/Input/Device/GamepadDevice.h"
#include "Engine/Platform/Input/Device/MouseDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/PlatformInputConverter.h"
#include "Engine/Platform/Input/RawInputEvent.h"
#include "Engine/Platform/Window/GenericWindow.h"
#include "Engine/Platform/Window/MainWindowSubsystem.h"
#include "Engine/Platform/Window/NativeWindowEvent.h"
#include "Engine/Platform/Window/PlatformInputEvent.h"
#include "Engine/Platform/Window/WindowTextInputEvent.h"

#if defined( SW_PLATFORM_WEB ) || defined( SW_PLATFORM_ANDROID )
namespace sw
{
    // 길이를 나누지 않는다: 입력 종류별로 갈라 주는 `switch` 디스패처다(X11 짝과 같다).
    void InputSubsystem::processNativeEvent( const NativeWindowEvent& event )
    {
        if ( event._message == NativeWindowEvent::kMessageTextInput && event._lParam != 0 )
        {
            postWindowTextInput( *reinterpret_cast<const WindowTextInputEvent*>( event._lParam ) ); // 데스크톱 창과 같은 글 길(InputManagerX11 짝)
            return;
        }
        const PlatformInputEvent* const pInput = event.findPlatformInput();
        if ( pInput == nullptr )
            return;
        const PlatformInputEvent& input = *pInput;
        switch ( input._type )
        {
            case PlatformInputType::FocusGained:
            case PlatformInputType::FocusLost:
            case PlatformInputType::PointerMove:
            case PlatformInputType::PointerDown:
            case PlatformInputType::PointerUp:
            case PlatformInputType::Wheel:
            case PlatformInputType::PointerRelative:
            case PlatformInputType::PointerEnter:
            case PlatformInputType::PointerLeave:
            {
                postPlatformPointerInput( input );
                break;
            }
            case PlatformInputType::KeyDown:
            case PlatformInputType::KeyUp:
            {
                postPlatformKey( PlatformInputConverter::toKey( input ), input._type == PlatformInputType::KeyDown );
                break;
            }
            case PlatformInputType::TouchDown:
            case PlatformInputType::TouchMove:
            case PlatformInputType::TouchUp:
            {
                const RawInputEventType type = input._type == PlatformInputType::TouchDown ? RawInputEventType::TouchDown
                                                                                           : ( input._type == PlatformInputType::TouchMove ? RawInputEventType::TouchMove : RawInputEventType::TouchUp );
                postRawEvent( RawInputEvent::makeTouch( type, input._pointerIndex, input._x, input._y ) );
                break;
            }
            case PlatformInputType::GamepadConnected:
            case PlatformInputType::GamepadDisconnected:
            {
                GamepadDevice* const pPad = getGamepad( input._pointerIndex );
                if ( pPad != nullptr )
                    pPad->setHardwareConnected( input._type == PlatformInputType::GamepadConnected );
                break;
            }
            case PlatformInputType::DeviceGyro:
            {
                // 기기 본체의 자이로는 패드 연결과 무관한 0 번 칸의 축이다(`InputMap::evaluateGamepadGyro` 가 읽는다). 가상 입력 · 재생과 같은 원시 이벤트 길로 넣는다.
                const float3 screenRate = PlatformGamepadLayout::toScreenGyro( float3{ input._relativeX, input._relativeY, input._wheel }, input._button );
                const float3 rate       = GamepadDevice::toEngineGyro( screenRate );
                postRawEvent( RawInputEvent::makeGamepadAxis( static_cast<uint16>( GamepadDevice::Axis::DeviceGyroPitch ), rate._x, 0 ) );
                postRawEvent( RawInputEvent::makeGamepadAxis( static_cast<uint16>( GamepadDevice::Axis::DeviceGyroYaw ), rate._y, 0 ) );
                postRawEvent( RawInputEvent::makeGamepadAxis( static_cast<uint16>( GamepadDevice::Axis::DeviceGyroRoll ), rate._z, 0 ) );
                break;
            }
            case PlatformInputType::GamepadGyro:
            {
                const float3 sensorRate = EvdevGamepadLayout::toSensorGyro( float3{ input._relativeX, input._relativeY, input._wheel }, static_cast<uint16>( input._keyCode ) );
                const float3 rate       = GamepadDevice::toEngineGyro( sensorRate );
                const uint8  padIndex   = static_cast<uint8>( input._pointerIndex );
                postRawEvent( RawInputEvent::makeGamepadAxis( static_cast<uint16>( GamepadDevice::Axis::GyroPitch ), rate._x, padIndex ) );
                postRawEvent( RawInputEvent::makeGamepadAxis( static_cast<uint16>( GamepadDevice::Axis::GyroYaw ), rate._y, padIndex ) );
                postRawEvent( RawInputEvent::makeGamepadAxis( static_cast<uint16>( GamepadDevice::Axis::GyroRoll ), rate._z, padIndex ) );
                break;
            }
            case PlatformInputType::GamepadKeyDown:
            case PlatformInputType::GamepadKeyUp:
            case PlatformInputType::GamepadAxis:
            {
                PlatformInputConverter::postGamepadEvent( *this, input );
                break;
            }
        }
    }

    void InputSubsystem::setCursorVisiblePlatform( bool bVisible )
    {
        // 창이 스스로 숨긴다(웹 캔버스 CSS cursor). 커서가 없는 창(Android 손가락)은 할 일이 없다. 커서가 있는데 못 숨기면 한 번 오류로 알린다.
        GenericWindow* const pWindow = MainWindowSubsystem::findMainWindow();
        if ( pWindow == nullptr || pWindow->supportsCursorShape() == false )
            return;
        if ( pWindow->setCursorVisible( bVisible ) == false && markUnsupportedReported( UnsupportedWindowFeature::CursorVisible ) )
            SW_LOG_ERROR_ID( "PlatformInput.WindowCannotHideCursor", "This window cannot hide or show the cursor - the cursor stays as it is" );
    }

    void InputSubsystem::applyCursorShapePlatform()
    {
        GenericWindow* const pWindow = MainWindowSubsystem::findMainWindow();
        if ( pWindow == nullptr || pWindow->supportsCursorShape() == false )
            return; // 커서가 없는 창(Android 손가락)
        if ( pWindow->setCursorShape( getCursorShape() ) == false && markUnsupportedReported( UnsupportedWindowFeature::CursorShape ) )
            SW_LOG_ERROR_ID( "PlatformInput.WindowCannotChangeCursor", "This window cannot change the cursor shape - the cursor keeps its current shape" );
    }

    void InputSubsystem::applyMouseLockMode()
    {
        // 창이 포인터를 묶는다 — 웹은 Pointer Lock API(가두기는 브라우저에 없다), Android 는 묶지 않는다. 못 하면 묶지 않은 채로 한 번 오류로 알린다(Wayland 갈래와 같은 규칙).
        GenericWindow* const pWindow = MainWindowSubsystem::findMainWindow();
        if ( _pMouse == nullptr || pWindow == nullptr )
            return;
        if ( pWindow->setPointerLock( _pMouse->getLockMode() ) == false && markUnsupportedReported( UnsupportedWindowFeature::PointerLock ) )
            SW_LOG_ERROR_ID( "PlatformInput.WindowCannotLockPointer", "This window cannot lock the pointer this way (the browser has no confine, Android has no pointer lock) - the pointer stays free" );
    }

    void InputSubsystem::recenterLockedCursorPlatform()
    {
        // 잠긴 포인터는 서 있고 상대 이동만 온다 — 되돌릴 것이 없다(Wayland 잠금과 같다).
    }

    void InputSubsystem::releaseMouseLockMode()
    {
        GenericWindow* const pWindow = MainWindowSubsystem::findMainWindow();
        if ( pWindow != nullptr )
            (void)pWindow->setPointerLock( WindowPointerLock::Released ); // 풀기는 항상 된다
    }

    bool InputSubsystem::isWindowFocusedPlatform() const
    {
        return _bWindowFocused == SW_TRUE;
    }

    void InputSubsystem::disableWindowsAccessibilityShortcuts()
    {
    }

    void InputSubsystem::restoreWindowsAccessibilityShortcuts()
    {
    }
} // namespace sw

#endif
