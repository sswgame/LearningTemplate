#include "pch.h"

#include "Engine/Platform/Input/Windows/XInputGamepadBackend.h"

#include "Core/Base/EnumUtil.h"
#include "Core/Base/PlatformOSHeaders.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedValues.h"
#include "Core/Module/DynamicLibrary.h"

#include "Engine/Platform/Input/Core/GamepadButton.h"

namespace sw
{
    namespace
    {
        struct XInputGamepadBackendInternal
        {
            static constexpr float32 kThumbAxisMax  = 32767.0f; ///< XInput 스틱 값의 끝(int16)
            static constexpr float32 kMotorSpeedMax = 65535.0f;

            using PFN_XInputGetState = DWORD( WINAPI* )( DWORD, XINPUT_STATE* );
            using PFN_XInputSetState = DWORD( WINAPI* )( DWORD, XINPUT_VIBRATION* );

            /** @brief XInput 라이브러리를 불러옵니다. 못 찾으면 빈 뷰입니다(함수 정적이 함수 주소를 쥐므로 라이브러리는 프로세스 끝까지 둔다). */
            static DynamicLibraryView loadXInputModule()
            {
                // 판은 OS 마다 다르다(1_4 는 Windows 8+, 1_3 은 재배포 런타임, 9_1_0 은 Vista 의 기본) - 새것부터 묻는다.
                for ( const utf8* pName : { "xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll" } )
                {
                    DynamicLibrary library = DynamicLibrary::loadSystem( pName );
                    if ( library.isValid() )
                        return library.leakForProcessLifetime();
                }
                return {};
            }

            /** @brief 처음 부를 때 한 번만 불러온 XInput 라이브러리입니다. 함수 안 정적 변수의 초기화는 스레드 안전합니다. */
            static DynamicLibraryView getXInputModule()
            {
                static const DynamicLibraryView s_module = loadXInputModule();
                return s_module;
            }

            /** @brief 라이브러리에서 함수를 찾습니다. 라이브러리나 함수가 없으면 nullptr 입니다. */
            static void* findXInputProc( const utf8* pName )
            {
                return getXInputModule().findSymbol( pName ); // 모듈이 없으면 nullptr
            }

            static PFN_XInputGetState resolveXInputGetState()
            {
                static const PFN_XInputGetState s_pfn = reinterpret_cast<PFN_XInputGetState>( findXInputProc( "XInputGetState" ) );
                return s_pfn;
            }

            static PFN_XInputSetState resolveXInputSetState()
            {
                static const PFN_XInputSetState s_pfn = reinterpret_cast<PFN_XInputSetState>( findXInputProc( "XInputSetState" ) );
                return s_pfn;
            }

            /** @brief 지금 패드가 꽂혀 있는 XInput 사용자 번호의 비트입니다. XInput 라이브러리가 없으면 0 입니다. */
            static uint32 readConnectedUserMask()
            {
                static_assert( kMaxGamepadSlot <= XUSER_MAX_COUNT, "패드 칸마다 XInput 사용자 하나를 쥘 수 있어야 한다" );
                const PFN_XInputGetState pfnGetState = resolveXInputGetState();
                uint32                   mask        = 0;
                for ( uint32 userIndex = 0; pfnGetState != nullptr && userIndex < kMaxGamepadSlot; ++userIndex )
                {
                    XINPUT_STATE state{};
                    if ( pfnGetState( userIndex, &state ) == ERROR_SUCCESS )
                        mask |= 1u << userIndex;
                }
                return mask;
            }

            using PFN_XInputGetBatteryInformation = DWORD( WINAPI* )( DWORD, BYTE, XINPUT_BATTERY_INFORMATION* );

            static PFN_XInputGetBatteryInformation resolveXInputGetBatteryInformation()
            {
                static const PFN_XInputGetBatteryInformation s_pfn = reinterpret_cast<PFN_XInputGetBatteryInformation>( findXInputProc( "XInputGetBatteryInformation" ) );
                return s_pfn;
            }

            /** @brief XInput 스틱 값(int16)을 [-1, 1] 축 값으로 옮깁니다. */
            static float32 toStick( SHORT value ) { return MathUtil::clamp( static_cast<float32>( value ) / kThumbAxisMax, -1.0f, 1.0f ); }

            static GamepadBatteryType toBatteryType( BYTE type )
            {
                switch ( type )
                {
                    case BATTERY_TYPE_WIRED:
                        return GamepadBatteryType::Wired;
                    case BATTERY_TYPE_ALKALINE:
                        return GamepadBatteryType::Alkaline;
                    case BATTERY_TYPE_NIMH:
                        return GamepadBatteryType::Nimh;
                    case BATTERY_TYPE_DISCONNECTED:
                        return GamepadBatteryType::Disconnected;
                    default:
                        return GamepadBatteryType::Unknown;
                }
            }

            static GamepadBatteryLevel toBatteryLevel( BYTE level )
            {
                switch ( level )
                {
                    case BATTERY_LEVEL_LOW:
                        return GamepadBatteryLevel::Low;
                    case BATTERY_LEVEL_MEDIUM:
                        return GamepadBatteryLevel::Medium;
                    case BATTERY_LEVEL_FULL:
                        return GamepadBatteryLevel::Full;
                    default:
                        return GamepadBatteryLevel::Empty;
                }
            }

            /** @brief XInput 버튼 비트와 엔진 버튼의 짝입니다. */
            struct ButtonBit
            {
                WORD          _platformBit;
                GamepadButton _button;
            };

            static constexpr ButtonBit kArrButtonBit[] = {
                {             XINPUT_GAMEPAD_A,             GamepadButton::A},
                {             XINPUT_GAMEPAD_B,             GamepadButton::B},
                {             XINPUT_GAMEPAD_X,             GamepadButton::X},
                {             XINPUT_GAMEPAD_Y,             GamepadButton::Y},
                {       XINPUT_GAMEPAD_DPAD_UP,        GamepadButton::DPadUp},
                {     XINPUT_GAMEPAD_DPAD_DOWN,      GamepadButton::DPadDown},
                {     XINPUT_GAMEPAD_DPAD_LEFT,      GamepadButton::DPadLeft},
                {    XINPUT_GAMEPAD_DPAD_RIGHT,     GamepadButton::DPadRight},
                {         XINPUT_GAMEPAD_START,         GamepadButton::Start},
                {          XINPUT_GAMEPAD_BACK,          GamepadButton::Back},
                { XINPUT_GAMEPAD_LEFT_SHOULDER,  GamepadButton::LeftShoulder},
                {XINPUT_GAMEPAD_RIGHT_SHOULDER, GamepadButton::RightShoulder},
                {    XINPUT_GAMEPAD_LEFT_THUMB,     GamepadButton::LeftThumb},
                {   XINPUT_GAMEPAD_RIGHT_THUMB,    GamepadButton::RightThumb},
            };
        };
    } // namespace

    XInputGamepadBackend::XInputGamepadBackend( uint32 slotIndex, shared_ptr<PadClaimTracker> pClaimTracker )
        : _slotIndex{ slotIndex }
        , _xInputUser{}
        , _reconnectTimer{}
        , _pClaimTracker{ std::move( pClaimTracker ) }
        , _hidPad{ slotIndex, _pClaimTracker }
    {
    }

    void XInputGamepadBackend::poll( GamepadDevice& pad, float32 deltaTime )
    {
        // 직전 버튼 값은 GamepadDevice::onFrameBegin() 이 poll() 을 부르기 직전에 이미 갱신한다.
        // 패드를 쥔 칸은 매 프레임 그 패드만 읽는다. 다른 패드가 꽂혔는지는 묻지 않는다 — 쥔 패드는 뽑힐 때까지 이 칸의 것이다.
        if ( _xInputUser.has_value() )
        {
            pollXInput( pad );
            return;
        }
        if ( _hidPad.isOpen() )
        {
            pollHidPad( pad, deltaTime );
            return;
        }
        // 빈 칸은 간격마다 패드를 찾는다(없는 패드를 매 프레임 물으면 느리다). 가장 낮은 빈 칸 하나만 찾는다
        const bool bIntervalOver = _reconnectTimer.updateRepeat( RealSeconds{ deltaTime }, Duration::fromSeconds( kReconnectIntervalSeconds ), true );
        if ( bIntervalOver == false || _pClaimTracker->startScan( _slotIndex ) == false )
            return;
        _xInputUser = _pClaimTracker->claimXInputUser( XInputGamepadBackendInternal::readConnectedUserMask() );
        if ( _xInputUser.has_value() )
        {
            _pClaimTracker->stopSeeking( _slotIndex );
            pollXInput( pad );
            return;
        }
        // XInput 패드가 없으면 HID 패드를 찾는다. 연결은 읽을 수 있게 된 폴링(`pollHidPad`)이 알린다
        if ( _hidPad.open() )
            _pClaimTracker->stopSeeking( _slotIndex );
    }

    void XInputGamepadBackend::pollXInput( GamepadDevice& pad )
    {
        const XInputGamepadBackendInternal::PFN_XInputGetState pfnGetState = XInputGamepadBackendInternal::resolveXInputGetState();
        XINPUT_STATE                                           state{};
        if ( pfnGetState == nullptr || pfnGetState( *_xInputUser, &state ) != ERROR_SUCCESS )
        {
            // 뽑혔다. 번호를 놓아야 다시 꽂힌 패드를 쥘 수 있다. 이 칸이 다시 찾는 칸이 되어 잠깐 끊긴 패드가 제 칸으로 돌아온다
            _pClaimTracker->releaseXInputUser( _slotIndex, *_xInputUser );
            _xInputUser.reset();
            pad.setHardwareConnected( false );                                           // 패드가 버튼 · 스틱 · 트리거를 비우고 끊김을 알린다
            _reconnectTimer.start( Duration::fromSeconds( kReconnectIntervalSeconds ) ); // 한 간격 뒤에 다시 찾는다
            return;
        }
        pad.setHardwareConnected( true );

        const WORD buttons = state.Gamepad.wButtons;
        uint32     mask    = 0;
        for ( const XInputGamepadBackendInternal::ButtonBit& entry : XInputGamepadBackendInternal::kArrButtonBit )
        {
            if ( ( buttons & entry._platformBit ) != 0 )
                mask |= EnumUtil::bit<uint32>( entry._button );
        }
        pad.setButtonMask( mask );

        // 스틱 축(0 ~ 3)은 데드존 없이 그대로 둔다. 트리거는 `setAxis`(4, 5)를 거쳐 데드존을 적용한다 — 리눅스 조이스틱, 원시 이벤트, 에디터 시뮬레이터와 같은 경로다.
        using Axis = GamepadDevice::Axis;
        pad.setAxis( Axis::LeftX, XInputGamepadBackendInternal::toStick( state.Gamepad.sThumbLX ) );
        pad.setAxis( Axis::LeftY, XInputGamepadBackendInternal::toStick( state.Gamepad.sThumbLY ) );
        pad.setAxis( Axis::RightX, XInputGamepadBackendInternal::toStick( state.Gamepad.sThumbRX ) );
        pad.setAxis( Axis::RightY, XInputGamepadBackendInternal::toStick( state.Gamepad.sThumbRY ) );
        pad.setAxis( Axis::LeftTrigger, unorm8::fromRaw( static_cast<uint8>( state.Gamepad.bLeftTrigger ) ).toFloat() );
        pad.setAxis( Axis::RightTrigger, unorm8::fromRaw( static_cast<uint8>( state.Gamepad.bRightTrigger ) ).toFloat() );
    }

    void XInputGamepadBackend::pollHidPad( GamepadDevice& pad, float32 deltaTime )
    {
        HidPadState state{};
        if ( _hidPad.read( deltaTime, state ) == false )
        {
            _hidPad.close();
            pad.setHardwareConnected( false );
            _reconnectTimer.start( Duration::fromSeconds( kReconnectIntervalSeconds ) ); // 한 간격 뒤에 다시 찾는다
            return;
        }
        if ( _hidPad.isReady() == false )
            return; // Switch 는 초기화가, Sony 는 첫 입력 보고가 있어야 연결이다
        pad.setHardwareConnected( true );
        pad.setButtonMask( state._buttonMask );

        using Axis = GamepadDevice::Axis;
        pad.setAxis( Axis::LeftX, state._leftStick._x );
        pad.setAxis( Axis::LeftY, state._leftStick._y );
        pad.setAxis( Axis::RightX, state._rightStick._x );
        pad.setAxis( Axis::RightY, state._rightStick._y );
        pad.setAxis( Axis::LeftTrigger, state._leftTrigger );
        pad.setAxis( Axis::RightTrigger, state._rightTrigger );
        pad.setSensorGyro( state._sensorGyro );
    }

    bool XInputGamepadBackend::setVibration( float32 leftMotor, float32 rightMotor )
    {
        const float32 clampedLeft  = MathUtil::clamp( leftMotor, 0.0f, 1.0f );
        const float32 clampedRight = MathUtil::clamp( rightMotor, 0.0f, 1.0f );
        if ( _hidPad.isOpen() )
            return _hidPad.setVibration( clampedLeft, clampedRight );

        XInputGamepadBackendInternal::PFN_XInputSetState pfnSetState = XInputGamepadBackendInternal::resolveXInputSetState();
        if ( pfnSetState == nullptr || _xInputUser.has_value() == false )
            return true;

        XINPUT_VIBRATION vibration{};
        vibration.wLeftMotorSpeed  = static_cast<WORD>( clampedLeft * XInputGamepadBackendInternal::kMotorSpeedMax );
        vibration.wRightMotorSpeed = static_cast<WORD>( clampedRight * XInputGamepadBackendInternal::kMotorSpeedMax );
        pfnSetState( *_xInputUser, &vibration );
        return true;
    }

    void XInputGamepadBackend::stopVibration()
    {
        setVibration( 0.0f, 0.0f );
    }

    bool XInputGamepadBackend::setTriggerEffect( GamepadTrigger trigger, const GamepadTriggerEffect& effect )
    {
        return _hidPad.isOpen() && _hidPad.setTriggerEffect( trigger, effect );
    }

    void XInputGamepadBackend::flushOutput( float32 deltaTime )
    {
        _hidPad.flushOutput( deltaTime );
    }

    GamepadBatteryInfo XInputGamepadBackend::getBatteryInfo() const
    {
        GamepadBatteryInfo                                            info{};
        XInputGamepadBackendInternal::PFN_XInputGetBatteryInformation pfnGetBatteryInformation = XInputGamepadBackendInternal::resolveXInputGetBatteryInformation();
        // HID 로 연 패드의 배터리는 읽지 않는다(모르면 기본값)
        if ( pfnGetBatteryInformation == nullptr || _xInputUser.has_value() == false )
            return info;

        XINPUT_BATTERY_INFORMATION batteryInfo{};
        if ( pfnGetBatteryInformation( *_xInputUser, BATTERY_DEVTYPE_GAMEPAD, &batteryInfo ) == ERROR_SUCCESS )
        {
            info._type  = XInputGamepadBackendInternal::toBatteryType( batteryInfo.BatteryType );
            info._level = XInputGamepadBackendInternal::toBatteryLevel( batteryInfo.BatteryLevel );
        }
        return info;
    }
} // namespace sw
