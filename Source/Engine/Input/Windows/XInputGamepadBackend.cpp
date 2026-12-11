#include "pch.h"

#include "Engine/Input/Windows/XInputGamepadBackend.h"

#include "Core/Base/PlatformOSHeaders.h"
#include "Core/Container/map.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedValues.h"
#include "Core/Module/DynamicLibrary.h"

#include "Engine/InputCore/GamepadButton.h"

namespace sw
{
    namespace
    {
        struct XInputGamepadBackendInternal
        {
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

            using PFN_XInputGetBatteryInformation = DWORD( WINAPI* )( DWORD, BYTE, XINPUT_BATTERY_INFORMATION* );

            static PFN_XInputGetBatteryInformation resolveXInputGetBatteryInformation()
            {
                static const PFN_XInputGetBatteryInformation s_pfn = reinterpret_cast<PFN_XInputGetBatteryInformation>( findXInputProc( "XInputGetBatteryInformation" ) );
                return s_pfn;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    XInputGamepadBackend::XInputGamepadBackend( uint32 userIndex )
        : _userIndex{ userIndex }
        , _reconnectTimer{}
    {
    }

    void XInputGamepadBackend::poll( GamepadDevice& pad, float32 deltaTime )
    {
        // 직전 버튼 값은 GamepadDevice::onFrameBegin() 이 poll() 을 부르기 직전에 이미 갱신한다.
        if ( pad.isHardwareConnected() == false && _reconnectTimer.updateRepeat( RealSeconds{ deltaTime }, kReconnectInterval, true ) == false )
            return;

        // 함수를 찾지 못했거나 호출이 실패하면 끊긴 패드다(패드가 버튼 · 스틱 · 트리거를 비우고, 이번에 끊겼으면 알린다).
        XInputGamepadBackendInternal::PFN_XInputGetState pfnGetState = XInputGamepadBackendInternal::resolveXInputGetState();
        XINPUT_STATE                                     state{};
        if ( pfnGetState == nullptr || pfnGetState( _userIndex, &state ) != ERROR_SUCCESS )
        {
            pad.setHardwareConnected( false );
            return;
        }

        pad.setHardwareConnected( true );
        _reconnectTimer.start( kReconnectInterval ); // 끊기면 한 간격 뒤에 다시 묻는다

        const WORD buttons = state.Gamepad.wButtons;
        uint32     mask    = 0;
        if ( ( buttons & XINPUT_GAMEPAD_A ) != 0 )
            mask |= ( 1u << static_cast<uint32>( GamepadButton::A ) );
        if ( ( buttons & XINPUT_GAMEPAD_B ) != 0 )
            mask |= ( 1u << static_cast<uint32>( GamepadButton::B ) );
        if ( ( buttons & XINPUT_GAMEPAD_X ) != 0 )
            mask |= ( 1u << static_cast<uint32>( GamepadButton::X ) );
        if ( ( buttons & XINPUT_GAMEPAD_Y ) != 0 )
            mask |= ( 1u << static_cast<uint32>( GamepadButton::Y ) );
        if ( ( buttons & XINPUT_GAMEPAD_DPAD_UP ) != 0 )
            mask |= ( 1u << static_cast<uint32>( GamepadButton::DPadUp ) );
        if ( ( buttons & XINPUT_GAMEPAD_DPAD_DOWN ) != 0 )
            mask |= ( 1u << static_cast<uint32>( GamepadButton::DPadDown ) );
        if ( ( buttons & XINPUT_GAMEPAD_DPAD_LEFT ) != 0 )
            mask |= ( 1u << static_cast<uint32>( GamepadButton::DPadLeft ) );
        if ( ( buttons & XINPUT_GAMEPAD_DPAD_RIGHT ) != 0 )
            mask |= ( 1u << static_cast<uint32>( GamepadButton::DPadRight ) );
        if ( ( buttons & XINPUT_GAMEPAD_START ) != 0 )
            mask |= ( 1u << static_cast<uint32>( GamepadButton::Start ) );
        if ( ( buttons & XINPUT_GAMEPAD_BACK ) != 0 )
            mask |= ( 1u << static_cast<uint32>( GamepadButton::Back ) );
        if ( ( buttons & XINPUT_GAMEPAD_LEFT_SHOULDER ) != 0 )
            mask |= ( 1u << static_cast<uint32>( GamepadButton::LeftShoulder ) );
        if ( ( buttons & XINPUT_GAMEPAD_RIGHT_SHOULDER ) != 0 )
            mask |= ( 1u << static_cast<uint32>( GamepadButton::RightShoulder ) );
        if ( ( buttons & XINPUT_GAMEPAD_LEFT_THUMB ) != 0 )
            mask |= ( 1u << static_cast<uint32>( GamepadButton::LeftThumb ) );
        if ( ( buttons & XINPUT_GAMEPAD_RIGHT_THUMB ) != 0 )
            mask |= ( 1u << static_cast<uint32>( GamepadButton::RightThumb ) );
        pad.setButtonMask( mask );

        // 스틱 축(0 ~ 3)은 데드존 없이 그대로 둔다. 트리거는 `setAxis`(4, 5)를 거쳐 데드존을 적용한다 — 리눅스 조이스틱, 원시 이벤트, 에디터 시뮬레이터와 같은 경로다.
        pad.setAxis( 0, MathUtil::clamp( static_cast<float32>( state.Gamepad.sThumbLX ) / 32767.0f, -1.0f, 1.0f ) );
        pad.setAxis( 1, MathUtil::clamp( static_cast<float32>( state.Gamepad.sThumbLY ) / 32767.0f, -1.0f, 1.0f ) );
        pad.setAxis( 2, MathUtil::clamp( static_cast<float32>( state.Gamepad.sThumbRX ) / 32767.0f, -1.0f, 1.0f ) );
        pad.setAxis( 3, MathUtil::clamp( static_cast<float32>( state.Gamepad.sThumbRY ) / 32767.0f, -1.0f, 1.0f ) );
        pad.setAxis( 4, unorm8::fromRaw( static_cast<uint8>( state.Gamepad.bLeftTrigger ) ).toFloat() );
        pad.setAxis( 5, unorm8::fromRaw( static_cast<uint8>( state.Gamepad.bRightTrigger ) ).toFloat() );
    }

    bool XInputGamepadBackend::setVibration( float32 leftMotor, float32 rightMotor )
    {
        XInputGamepadBackendInternal::PFN_XInputSetState pfnSetState = XInputGamepadBackendInternal::resolveXInputSetState();
        if ( pfnSetState == nullptr )
            return true;

        XINPUT_VIBRATION vibration{};
        const float32    clampedLeft  = MathUtil::clamp( leftMotor, 0.0f, 1.0f );
        const float32    clampedRight = MathUtil::clamp( rightMotor, 0.0f, 1.0f );
        vibration.wLeftMotorSpeed     = static_cast<WORD>( clampedLeft * 65535.0f );
        vibration.wRightMotorSpeed    = static_cast<WORD>( clampedRight * 65535.0f );
        pfnSetState( _userIndex, &vibration );
        return true;
    }

    void XInputGamepadBackend::stopVibration()
    {
        setVibration( 0.0f, 0.0f );
    }

    GamepadBatteryInfo XInputGamepadBackend::getBatteryInfo() const
    {
        GamepadBatteryInfo                                            info{};
        XInputGamepadBackendInternal::PFN_XInputGetBatteryInformation pfnGetBatteryInformation = XInputGamepadBackendInternal::resolveXInputGetBatteryInformation();
        if ( pfnGetBatteryInformation == nullptr )
            return info;

        XINPUT_BATTERY_INFORMATION batteryInfo{};
        if ( pfnGetBatteryInformation( _userIndex, BATTERY_DEVTYPE_GAMEPAD, &batteryInfo ) == ERROR_SUCCESS )
        {
            static const map<BYTE, GamepadBatteryType> s_mapBatteryType{
                {       BATTERY_TYPE_WIRED,        GamepadBatteryType::Wired},
                {    BATTERY_TYPE_ALKALINE,     GamepadBatteryType::Alkaline},
                {        BATTERY_TYPE_NIMH,         GamepadBatteryType::Nimh},
                {BATTERY_TYPE_DISCONNECTED, GamepadBatteryType::Disconnected},
            };
            static const map<BYTE, GamepadBatteryLevel> s_mapBatteryLevel{
                { BATTERY_LEVEL_EMPTY,  GamepadBatteryLevel::Empty},
                {   BATTERY_LEVEL_LOW,    GamepadBatteryLevel::Low},
                {BATTERY_LEVEL_MEDIUM, GamepadBatteryLevel::Medium},
                {  BATTERY_LEVEL_FULL,   GamepadBatteryLevel::Full},
            };
            const auto iterType  = s_mapBatteryType.find( batteryInfo.BatteryType );
            const auto iterLevel = s_mapBatteryLevel.find( batteryInfo.BatteryLevel );
            info._type           = iterType != s_mapBatteryType.end() ? iterType->second : GamepadBatteryType::Unknown;
            info._level          = iterLevel != s_mapBatteryLevel.end() ? iterLevel->second : GamepadBatteryLevel::Empty;
        }
        return info;
    }
} // namespace sw
