/**
 * @file PlatformInputSubsystem.cpp
 * @brief 콜백 입력 창(웹 · Android)의 입력 플랫폼 훅입니다. 창이 실은 `PlatformInputEvent` 를 엔진 원시 이벤트로 옮깁니다.
 * @details 키 번호만 플랫폼마다 다르다(웹은 DOM `KeyboardEvent.code`, Android 는 `AKEYCODE_*`). 커서 모양 · 숨김은 창이 한다(웹 캔버스 CSS cursor, Android 는 커서가 없다).
 *          포인터 잠금은 창이 묶는다(`GenericWindow::setPointerLock` — 웹은 Pointer Lock API, Android 는 묶지 않는다). 잠긴 동안의 이동은 `PointerRelative` 다.
 *          패드: 웹은 Gamepad API 를 프레임마다 읽고(standard 배치만 — `PlatformGamepadLayout`), Android 는 창이 패드 입력 장치의 키 · 축 이벤트와 연결 · 끊김을
 *          패드 칸 번호로 실어 보낸다. 둘 다 가상 입력 · 재생과 같은 원시 이벤트 길(`makeGamepad*`)로 들어온다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Platform/Input/Core/InputKeyTable.h"
#include "Engine/Platform/Input/Core/Key.h"
#include "Engine/Platform/Input/Devices/EvdevGamepadLayout.h"
#include "Engine/Platform/Input/Devices/GamepadDevice.h"
#include "Engine/Platform/Input/Devices/MouseDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/RawInputEvent.h"
#include "Engine/Platform/Input/Web/WebPadMotion.h"
#include "Engine/Platform/Window/GenericWindow.h"
#include "Engine/Platform/Window/MainWindowSubsystem.h"
#include "Engine/Platform/Window/NativeWindowEvent.h"
#include "Engine/Platform/Window/PlatformInputEvent.h"
#include "Engine/Platform/Window/WindowTextInputEvent.h"

#if defined( SW_PLATFORM_WEB ) || defined( SW_PLATFORM_ANDROID )
    #if defined( SW_PLATFORM_ANDROID )
        #include <android/input.h>
        #include <android/keycodes.h>
    #elif defined( SW_PLATFORM_WEB )
        #include <emscripten/html5.h>
    #else
        #error "Unsupported platform"
    #endif

namespace sw
{
    namespace
    {
    #if defined( SW_PLATFORM_WEB )
        /**
         * @class WebGamepadBackend
         * @brief 웹 패드 칸 하나의 백엔드입니다. 프레임마다 Gamepad API 를 읽어 패드에 넣는다(standard 배치만 — `PlatformGamepadLayout`).
         * @details Gamepad 인터페이스에는 모션 · 자이로 속성이 없어(https://www.w3.org/TR/gamepad/) 패드 자체 자이로는 칸마다 WebHID 로 읽고(`WebPadMotion` — Sony · Switch),
         *          기기 본체의 자이로는 `devicemotion` 으로 온다(`WebWindow::onDeviceMotion`).
         *          Android 패드는 백엔드가 없다. 창이 연결 · 끊김(`GamepadDevice::setHardwareConnected`)과 원시 이벤트를 밀어 준다(`processNativeEvent`).
         */
        class WebGamepadBackend final : public IGamepadBackend
        {
        public:
            explicit WebGamepadBackend( uint32 padIndex )
                : _motion{ padIndex }
                , _padIndex{ padIndex }
                , _bMappingReported{ SW_FALSE }
                , _reserved{ 0 }
            {
            }

            void poll( GamepadDevice& pad, float32 deltaTime ) override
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
                const MainWindowSubsystem* const pWindowHost = engine::findSubsystem<MainWindowSubsystem>();
                const GenericWindow* const       pWindow     = pWindowHost != nullptr ? pWindowHost->findWindow() : nullptr;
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

            // 웹 Gamepad API 의 진동(`vibrationActuator`)은 emscripten html5 API 에 없다 — 세기만 패드에 남는다.
            bool setVibration( [[maybe_unused]] float32 leftMotor, [[maybe_unused]] float32 rightMotor ) override { return true; }
            void stopVibration() override {}
            // Gamepad API 에는 적응형 방아쇠가 없다(https://w3c.github.io/gamepad/). WebHID 는 자이로를 원할 때만 여는 장치라 출력에 쓰지 않는다.
            bool setTriggerEffect( [[maybe_unused]] GamepadTrigger trigger, [[maybe_unused]] const GamepadTriggerEffect& effect ) override { return false; }
            void flushOutput( [[maybe_unused]] float32 deltaTime ) override {} // 내는 출력이 없다

        private:
            WebPadMotion           _motion; ///< 패드 자체 자이로(WebHID)
            uint32                 _padIndex;
            uint8                  _bMappingReported : 1; ///< standard 배치가 아닌 패드를 이미 알렸다
            [[maybe_unused]] uint8 _reserved         : 7;
        };
    #endif

        struct PlatformInputSubsystemInternal
        {
    #if defined( SW_PLATFORM_WEB )
            // 키 표는 모든 플랫폼에서 짓는다(InputKeyTable — 데스크톱 단위 테스트 PlatformInputTest 가 본다). 여기는 플랫폼 입력에서 code 를 꺼내 넘기기만 한다.
            static Key mapKey( const PlatformInputEvent& input ) { return InputKeyTable::mapWebKeyCode( string_view( input._arrText ) ); }
    #elif defined( SW_PLATFORM_ANDROID )
            static Key mapKey( const PlatformInputEvent& input ) { return InputKeyTable::mapAndroidKeyCode( input._keyCode ); }

            /** @brief 해트 축 하나(@p value)를 D패드 두 버튼(@p negative · @p positive)의 원시 이벤트로 냅니다 — 해트 값 하나가 두 버튼의 상태를 다 정한다. */
            static void postHatAxis( InputSubsystem& manager, float32 value, GamepadButton negative, GamepadButton positive, uint8 padIndex )
            {
                bool bNegative = false;
                bool bPositive = false;
                PlatformGamepadLayout::splitHatAxis( value, bNegative, bPositive );
                manager.postRawEvent( bNegative ? RawInputEvent::makeGamepadButtonDown( negative, padIndex ) : RawInputEvent::makeGamepadButtonUp( negative, padIndex ) );
                manager.postRawEvent( bPositive ? RawInputEvent::makeGamepadButtonDown( positive, padIndex ) : RawInputEvent::makeGamepadButtonUp( positive, padIndex ) );
            }

            /** @brief 패드 축 하나를 원시 이벤트의 축 번호(`GamepadDevice::Axis`)로 냅니다. */
            static void postEngineAxis( InputSubsystem& manager, GamepadDevice::Axis axis, float32 value, uint8 padIndex )
            {
                manager.postRawEvent( RawInputEvent::makeGamepadAxis( static_cast<uint16>( axis ), value, padIndex ) );
            }

            /** @brief 패드 축 하나를 엔진 축 · D패드로 옮겨 원시 이벤트로 냅니다. 엔진이 쓰지 않는 축은 버린다. */
            static void postGamepadAxis( InputSubsystem& manager, int32 axis, float32 value, uint8 padIndex )
            {
                switch ( axis )
                {
                    case AMOTION_EVENT_AXIS_X:
                        postEngineAxis( manager, GamepadDevice::Axis::LeftX, value, padIndex );
                        break;
                    case AMOTION_EVENT_AXIS_Y:
                        postEngineAxis( manager, GamepadDevice::Axis::LeftY, PlatformGamepadLayout::toEngineStickY( value ), padIndex );
                        break;
                    case AMOTION_EVENT_AXIS_Z:
                        postEngineAxis( manager, GamepadDevice::Axis::RightX, value, padIndex );
                        break;
                    case AMOTION_EVENT_AXIS_RZ:
                        postEngineAxis( manager, GamepadDevice::Axis::RightY, PlatformGamepadLayout::toEngineStickY( value ), padIndex );
                        break;
                    case AMOTION_EVENT_AXIS_LTRIGGER: // 창이 BRAKE 와 합쳐 보낸다(`AndroidWindow::queueGamepadMotion`)
                        postEngineAxis( manager, GamepadDevice::Axis::LeftTrigger, value, padIndex );
                        break;
                    case AMOTION_EVENT_AXIS_RTRIGGER: // GAS 와 합쳐 보낸다
                        postEngineAxis( manager, GamepadDevice::Axis::RightTrigger, value, padIndex );
                        break;
                    case AMOTION_EVENT_AXIS_HAT_X:
                        postHatAxis( manager, value, GamepadButton::DPadLeft, GamepadButton::DPadRight, padIndex );
                        break;
                    case AMOTION_EVENT_AXIS_HAT_Y:
                        postHatAxis( manager, value, GamepadButton::DPadUp, GamepadButton::DPadDown, padIndex );
                        break;
                    default:
                        break;
                }
            }
    #else
        #error "Unsupported platform"
    #endif
        };
    } // namespace

    void InputSubsystem::pollPlatform()
    {
    }

    void InputSubsystem::onNativeWindowEvent( const NativeWindowEvent& event )
    {
        processNativeEvent( event );
    }

    // 길이를 나누지 않는다: 입력 종류별로 갈라 주는 `switch` 디스패처다(X11 짝과 같다).
    void InputSubsystem::processNativeEvent( const NativeWindowEvent& event )
    {
        using Internal = PlatformInputSubsystemInternal;
        if ( event._message == NativeWindowEvent::kMessageTextInput && event._lParam != 0 )
        {
            postWindowTextInput( *reinterpret_cast<const WindowTextInputEvent*>( event._lParam ) ); // 데스크톱 창과 같은 글 길(InputManagerX11 짝)
            return;
        }
        const PlatformInputEvent* const pInput = event.findPlatformInput();
        if ( pInput == nullptr )
            return;
        const PlatformInputEvent& input = *pInput;
        switch ( input._kind )
        {
            case PlatformInputKind::FocusGained:
            case PlatformInputKind::FocusLost:
            case PlatformInputKind::PointerMove:
            case PlatformInputKind::PointerDown:
            case PlatformInputKind::PointerUp:
            case PlatformInputKind::Wheel:
            case PlatformInputKind::PointerRelative:
            case PlatformInputKind::PointerEnter:
            case PlatformInputKind::PointerLeave:
            {
                postPlatformPointerInput( input );
                break;
            }
            case PlatformInputKind::KeyDown:
            case PlatformInputKind::KeyUp:
            {
                postPlatformKey( Internal::mapKey( input ), input._kind == PlatformInputKind::KeyDown );
                break;
            }
            case PlatformInputKind::TouchDown:
            case PlatformInputKind::TouchMove:
            case PlatformInputKind::TouchUp:
            {
                const RawInputEventKind type = input._kind == PlatformInputKind::TouchDown ? RawInputEventKind::TouchDown
                                                                                           : ( input._kind == PlatformInputKind::TouchMove ? RawInputEventKind::TouchMove : RawInputEventKind::TouchUp );
                postRawEvent( RawInputEvent::makeTouch( type, input._pointerIndex, input._x, input._y ) );
                break;
            }
            case PlatformInputKind::GamepadConnected:
            case PlatformInputKind::GamepadDisconnected:
            {
                GamepadDevice* const pPad = getGamepad( input._pointerIndex );
                if ( pPad != nullptr )
                    pPad->setHardwareConnected( input._kind == PlatformInputKind::GamepadConnected );
                break;
            }
            case PlatformInputKind::DeviceGyro:
            {
                // 기기 본체의 자이로는 패드 연결과 무관한 0 번 칸의 축이다(`InputMap::evaluateGamepadGyro` 가 읽는다). 가상 입력 · 재생과 같은 원시 이벤트 길로 넣는다.
                const float3 screenRate = PlatformGamepadLayout::toScreenGyro( float3{ input._relativeX, input._relativeY, input._wheel }, input._button );
                const float3 rate       = GamepadDevice::toEngineGyro( screenRate );
                postRawEvent( RawInputEvent::makeGamepadAxis( static_cast<uint16>( GamepadDevice::Axis::DeviceGyroPitch ), rate._x, 0 ) );
                postRawEvent( RawInputEvent::makeGamepadAxis( static_cast<uint16>( GamepadDevice::Axis::DeviceGyroYaw ), rate._y, 0 ) );
                postRawEvent( RawInputEvent::makeGamepadAxis( static_cast<uint16>( GamepadDevice::Axis::DeviceGyroRoll ), rate._z, 0 ) );
                break;
            }
            case PlatformInputKind::GamepadGyro:
            {
                const float3 sensorRate = EvdevGamepadLayout::toSensorGyro( float3{ input._relativeX, input._relativeY, input._wheel }, static_cast<uint16>( input._keyCode ) );
                const float3 rate       = GamepadDevice::toEngineGyro( sensorRate );
                const uint8  padIndex   = static_cast<uint8>( input._pointerIndex );
                postRawEvent( RawInputEvent::makeGamepadAxis( static_cast<uint16>( GamepadDevice::Axis::GyroPitch ), rate._x, padIndex ) );
                postRawEvent( RawInputEvent::makeGamepadAxis( static_cast<uint16>( GamepadDevice::Axis::GyroYaw ), rate._y, padIndex ) );
                postRawEvent( RawInputEvent::makeGamepadAxis( static_cast<uint16>( GamepadDevice::Axis::GyroRoll ), rate._z, padIndex ) );
                break;
            }
            case PlatformInputKind::GamepadKeyDown:
            case PlatformInputKind::GamepadKeyUp:
            case PlatformInputKind::GamepadAxis:
            {
    #if defined( SW_PLATFORM_ANDROID )
                const uint8 padIndex = static_cast<uint8>( input._pointerIndex );
                if ( input._kind == PlatformInputKind::GamepadAxis )
                {
                    Internal::postGamepadAxis( *this, input._keyCode, input._wheel, padIndex );
                    break;
                }
                const optional<GamepadButton> button = InputKeyTable::mapAndroidGamepadKeyCode( input._keyCode );
                if ( button.has_value() )
                    postRawEvent( input._kind == PlatformInputKind::GamepadKeyDown ? RawInputEvent::makeGamepadButtonDown( *button, padIndex ) : RawInputEvent::makeGamepadButtonUp( *button, padIndex ) );
    #elif defined( SW_PLATFORM_WEB )
                    // 웹 패드는 이벤트가 아니라 `WebGamepadBackend::poll` 이 읽는다 — 창이 이 종류를 보내지 않는다.
    #else
        #error "Unsupported platform"
    #endif
                break;
            }
        }
    }

    void InputSubsystem::registerPlatformGamepads()
    {
    #if defined( SW_PLATFORM_WEB )
        registerGamepadSlots<WebGamepadBackend>();
    #elif defined( SW_PLATFORM_ANDROID )
        registerGamepadSlots(); // 창이 연결과 원시 이벤트를 밀어 준다
    #else
        #error "Unsupported platform"
    #endif
    }

    void InputSubsystem::setCursorVisiblePlatform( bool bVisible )
    {
        // 창이 스스로 숨긴다(웹 캔버스 CSS cursor). 커서가 없는 창(Android 손가락)은 할 일이 없다. 커서가 있는데 못 숨기면 한 번 오류로 알린다.
        const MainWindowSubsystem* const pWindowHost = engine::findSubsystem<MainWindowSubsystem>();
        GenericWindow* const             pWindow     = pWindowHost != nullptr ? pWindowHost->findWindow() : nullptr;
        if ( pWindow == nullptr || pWindow->supportsCursorShape() == false )
            return;
        if ( pWindow->setCursorVisible( bVisible ) == false && markUnsupportedReported( UnsupportedWindowFeature::CursorVisible ) )
            SW_LOG_ERROR_ID( "PlatformInput.WindowCannotHideCursor", "This window cannot hide or show the cursor - the cursor stays as it is" );
    }

    void InputSubsystem::applyCursorShapePlatform()
    {
        const MainWindowSubsystem* const pWindowHost = engine::findSubsystem<MainWindowSubsystem>();
        GenericWindow* const             pWindow     = pWindowHost != nullptr ? pWindowHost->findWindow() : nullptr;
        if ( pWindow == nullptr || pWindow->supportsCursorShape() == false )
            return; // 커서가 없는 창(Android 손가락)
        if ( pWindow->setCursorShape( _cursorShape ) == false && markUnsupportedReported( UnsupportedWindowFeature::CursorShape ) )
            SW_LOG_ERROR_ID( "PlatformInput.WindowCannotChangeCursor", "This window cannot change the cursor shape - the cursor keeps its current shape" );
    }

    void InputSubsystem::applyMouseLockMode()
    {
        // 창이 포인터를 묶는다 — 웹은 Pointer Lock API(가두기는 브라우저에 없다), Android 는 묶지 않는다. 못 하면 묶지 않은 채로 한 번 오류로 알린다(Wayland 갈래와 같은 규칙).
        const MainWindowSubsystem* const pWindowHost = engine::findSubsystem<MainWindowSubsystem>();
        GenericWindow* const             pWindow     = pWindowHost != nullptr ? pWindowHost->findWindow() : nullptr;
        if ( _pMouse == nullptr || pWindow == nullptr )
            return;
        if ( pWindow->setPointerLock( toWindowPointerLock( _pMouse->getLockMode() ) ) == false && markUnsupportedReported( UnsupportedWindowFeature::PointerLock ) )
            SW_LOG_ERROR_ID( "PlatformInput.WindowCannotLockPointer", "This window cannot lock the pointer this way (the browser has no confine, Android has no pointer lock) - the pointer stays free" );
    }

    void InputSubsystem::recenterLockedCursorPlatform()
    {
        // 잠긴 포인터는 서 있고 상대 이동만 온다 — 되돌릴 것이 없다(Wayland 잠금과 같다).
    }

    void InputSubsystem::releaseMouseLockMode()
    {
        const MainWindowSubsystem* const pWindowHost = engine::findSubsystem<MainWindowSubsystem>();
        GenericWindow* const             pWindow     = pWindowHost != nullptr ? pWindowHost->findWindow() : nullptr;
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
