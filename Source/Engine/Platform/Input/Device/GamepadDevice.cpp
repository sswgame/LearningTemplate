#include "pch.h"

#include "Engine/Platform/Input/Device/GamepadDevice.h"

#include "Core/Base/EnumUtil.h"
#include "Core/Container/EnumArray.h"

#include "Engine/Platform/Input/Core/GamepadButton.h"
#include "Engine/Platform/Input/Feedback/HapticEffectDef.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    optional<GamepadButton> findGamepadButtonByName( string_view name )
    {
        return tryParseEnum<GamepadButton>( name );
    }

    GamepadFeedbackOutput::GamepadFeedbackOutput( GamepadDevice& owner )
        : _owner{ owner }
    {
    }

    bool GamepadFeedbackOutput::setVibration( float32 lowFrequency, float32 highFrequency )
    {
        return _owner.setVibration( lowFrequency, highFrequency );
    }

    void GamepadFeedbackOutput::stopVibration()
    {
        _owner.stopVibration();
    }

    GamepadDevice::GamepadDevice( uint32 deviceIndex, unique_ptr<IGamepadBackend> pBackend )
        : _pBackend{ std::move( pBackend ) }
        , _onConnectionChanged{}
        , _deviceIndex{ deviceIndex }
        , _buttonMask{ 0 }
        , _previousButtonMask{ 0 }
        , _leftStick{}
        , _rightStick{}
        , _leftTrigger{ 0.0f }
        , _rightTrigger{ 0.0f }
        , _gyro{}
        , _deviceGyro{}
        , _previousLeftTrigger{ 0.0f }
        , _previousRightTrigger{ 0.0f }
        , _hiddenButtonMask{ 0 }
        , _hiddenLeftTrigger{ 0.0f }
        , _hiddenRightTrigger{ 0.0f }
        , _leftMotorSpeed{ 0.0f }
        , _rightMotorSpeed{ 0.0f }
        , _triggerEffects{}
        , _triggerDeadzone{ 0.0f }
        , _triggerPressThreshold{ 0.0f }
        , _feedbackOutput{ *this }
        , _hapticPlayback{}
        , _bSuppressEdgeOnce{ SW_FALSE }
        , _bVirtualSession{ SW_FALSE }
        , _bVirtualConnected{ SW_FALSE }
        , _bHardwareConnected{ SW_FALSE }
        , _bOutputPaused{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    optional<GamepadDevice::Axis> GamepadDevice::findTriggerAxis( uint16 controlIndex )
    {
        if ( controlIndex == kLeftTriggerControl )
            return Axis::LeftTrigger;
        if ( controlIndex == kRightTriggerControl )
            return Axis::RightTrigger;
        return nullopt;
    }

    optional<uint16> GamepadDevice::findTriggerControl( Axis axis )
    {
        if ( axis == Axis::LeftTrigger )
            return kLeftTriggerControl;
        if ( axis == Axis::RightTrigger )
            return kRightTriggerControl;
        return nullopt;
    }

    void GamepadDevice::poll( float32 deltaTime )
    {
        if ( _pBackend == nullptr )
            return;
        const bool bResume = _bOutputPaused == SW_TRUE;
        _bOutputPaused     = SW_FALSE;
        if ( bResume )
            sendHeldOutput( false );
        _pBackend->poll( *this, deltaTime );
    }

    void GamepadDevice::pauseOutput( float32 deltaTime )
    {
        if ( _pBackend == nullptr )
            return;
        if ( _bOutputPaused == SW_FALSE )
            sendHeldOutput( true );
        _bOutputPaused = SW_TRUE;
        _pBackend->flushOutput( deltaTime ); // 앞 쓰기가 끝나지 않아 밀린 끄기도 다음 프레임에 나간다
    }

    bool GamepadDevice::canSendOutput() const
    {
        const bool bConnected = _bHardwareConnected == SW_TRUE && _pBackend != nullptr;
        return bConnected && _bOutputPaused == SW_FALSE;
    }

    void GamepadDevice::sendHeldOutput( bool bSilent )
    {
        if ( canSendOutput() == false )
            return;
        // 적응형 방아쇠 · 진동이 없는 패드면 낼 것이 없어 결과를 버린다
        if ( _leftMotorSpeed != 0.0f || _rightMotorSpeed != 0.0f )
            (void)_pBackend->setVibration( bSilent ? 0.0f : _leftMotorSpeed, bSilent ? 0.0f : _rightMotorSpeed );
        for ( uint32 index = 0; index < SW_COUNT_OF( _triggerEffects ); ++index )
        {
            if ( _triggerEffects[index]._mode != GamepadTriggerEffectMode::Off )
                (void)_pBackend->setTriggerEffect( static_cast<GamepadTrigger>( index ), bSilent ? GamepadTriggerEffect{} : _triggerEffects[index] );
        }
    }

    GamepadBatteryInfo GamepadDevice::getBatteryInfo() const
    {
        return _bHardwareConnected == SW_TRUE && _pBackend != nullptr ? _pBackend->getBatteryInfo() : GamepadBatteryInfo{};
    }

    bool GamepadDevice::setVibration( float32 leftMotor, float32 rightMotor )
    {
        _leftMotorSpeed  = leftMotor;
        _rightMotorSpeed = rightMotor;
        return canSendOutput() == false || _pBackend->setVibration( leftMotor, rightMotor );
    }

    void GamepadDevice::stopVibration()
    {
        _hapticPlayback.clear();
        setVibration( 0.0f, 0.0f );
        if ( canSendOutput() )
            _pBackend->stopVibration();
    }

    bool GamepadDevice::setTriggerEffect( GamepadTrigger trigger, const GamepadTriggerEffect& effect )
    {
        _triggerEffects[static_cast<uint32>( trigger )] = effect;
        return canSendOutput() == false || _pBackend->setTriggerEffect( trigger, effect );
    }

    void GamepadDevice::setHardwareConnected( bool bConnected )
    {
        const bool bWasConnected = _bHardwareConnected == SW_TRUE;
        _bHardwareConnected      = bConnected ? SW_TRUE : SW_FALSE;
        if ( bConnected == false )
        {
            _buttonMask   = 0;
            _leftStick    = float2{};
            _rightStick   = float2{};
            _leftTrigger  = 0.0f;
            _rightTrigger = 0.0f;
            _gyro         = float3{};
        }
        const bool bNewlyConnected = bConnected && bWasConnected == false;
        if ( bNewlyConnected )
            sendHeldOutput( false ); // 패드는 꺼졌다 켜지면 진동 · 방아쇠 효과를 잊는다
        if ( bWasConnected != bConnected && _onConnectionChanged.isBound() )
            _onConnectionChanged( _deviceIndex, bConnected );
    }

    void GamepadDevice::setVirtualSession( bool bVirtual )
    {
        _bVirtualSession   = bVirtual ? SW_TRUE : SW_FALSE;
        _bVirtualConnected = SW_FALSE;
        resetState();
    }

    void GamepadDevice::onFrameBegin( float32 deltaTime )
    {
        _previousButtonMask   = _buttonMask;
        _previousLeftTrigger  = _leftTrigger;
        _previousRightTrigger = _rightTrigger;

        _hapticPlayback.advance( deltaTime, _feedbackOutput );
    }

    bool GamepadDevice::playVibration( float32 leftMotor, float32 rightMotor, Duration length )
    {
        if ( length <= Duration::zero() )
        {
            stopVibration();
            return true;
        }
        return playHaptic( HapticEffectDef::createConstant( leftMotor, rightMotor, length ) );
    }

    bool GamepadDevice::playHaptic( shared_ptr<const HapticEffectDef> pEffect, float32 scale )
    {
        return _hapticPlayback.start( std::move( pEffect ), scale, _feedbackOutput );
    }

    void GamepadDevice::onPolled()
    {
        // 리셋(포커스 잃음, 리플레이 재동기화)은 눌림 상태를 0 으로 만든다. 그 뒤 첫 폴링이 계속 누르고 있던 버튼을 읽으면
        // 직전 값 0 과 비교해 "이번 프레임에 눌렸다" 가 된다. 창을 오가기만 해도 점프가 나간다. 첫 폴링 값을 직전 값으로 삼는다.
        if ( _bSuppressEdgeOnce == SW_FALSE )
            return;
        _previousButtonMask   = _buttonMask;
        _previousLeftTrigger  = _leftTrigger;
        _previousRightTrigger = _rightTrigger;
        _bSuppressEdgeOnce    = SW_FALSE;
    }

    void GamepadDevice::onFrameEnd()
    {
    }

    void GamepadDevice::hideFrameEdges()
    {
        _hiddenButtonMask     = _previousButtonMask;
        _hiddenLeftTrigger    = _previousLeftTrigger;
        _hiddenRightTrigger   = _previousRightTrigger;
        _previousButtonMask   = _buttonMask;
        _previousLeftTrigger  = _leftTrigger;
        _previousRightTrigger = _rightTrigger;
    }

    void GamepadDevice::restoreFrameEdges()
    {
        _previousButtonMask   = _hiddenButtonMask;
        _previousLeftTrigger  = _hiddenLeftTrigger;
        _previousRightTrigger = _hiddenRightTrigger;
    }

    void GamepadDevice::resetState()
    {
        _buttonMask           = 0;
        _previousButtonMask   = 0;
        _leftStick._x         = 0.0f;
        _leftStick._y         = 0.0f;
        _rightStick._x        = 0.0f;
        _rightStick._y        = 0.0f;
        _leftTrigger          = 0.0f;
        _rightTrigger         = 0.0f;
        _gyro                 = float3{};
        _deviceGyro           = float3{};
        _previousLeftTrigger  = 0.0f;
        _previousRightTrigger = 0.0f;
        _bSuppressEdgeOnce    = SW_TRUE;
        stopVibration();
    }

    void GamepadDevice::setTriggerSettings( float32 deadzone, float32 pressThreshold )
    {
        SW_ASSERT( pressThreshold > 0.0f && "GamepadDevice: 트리거 눌림 문턱은 0 보다 커야 한다(엔진 입력 설정 _triggerPressThreshold)" );
        _triggerDeadzone       = deadzone;
        _triggerPressThreshold = pressThreshold;
    }

    float32 GamepadDevice::getCheckedPressThreshold() const
    {
        SW_ASSERT( _triggerPressThreshold > 0.0f && "GamepadDevice: InputSubsystem 가 트리거 문턱을 넣기 전에 트리거를 판정했다" );
        return _triggerPressThreshold;
    }

    bool GamepadDevice::isControlDown( uint16 controlIndex ) const
    {
        if ( controlIndex == kLeftTriggerControl )
            return isLeftTriggerDown( getCheckedPressThreshold() );
        if ( controlIndex == kRightTriggerControl )
            return isRightTriggerDown( getCheckedPressThreshold() );
        if ( controlIndex >= static_cast<uint16>( GamepadButton::Count ) )
            return false;
        return isButtonDown( static_cast<GamepadButton>( controlIndex ) );
    }

    bool GamepadDevice::wasControlPressed( uint16 controlIndex ) const
    {
        if ( controlIndex == kLeftTriggerControl )
            return ( _leftTrigger >= getCheckedPressThreshold() ) && ( _previousLeftTrigger < _triggerPressThreshold );
        if ( controlIndex == kRightTriggerControl )
            return ( _rightTrigger >= getCheckedPressThreshold() ) && ( _previousRightTrigger < _triggerPressThreshold );
        if ( controlIndex >= static_cast<uint16>( GamepadButton::Count ) )
            return false;
        return wasButtonPressed( static_cast<GamepadButton>( controlIndex ) );
    }

    bool GamepadDevice::wasControlReleased( uint16 controlIndex ) const
    {
        if ( controlIndex == kLeftTriggerControl )
            return ( _leftTrigger < getCheckedPressThreshold() ) && ( _previousLeftTrigger >= _triggerPressThreshold );
        if ( controlIndex == kRightTriggerControl )
            return ( _rightTrigger < getCheckedPressThreshold() ) && ( _previousRightTrigger >= _triggerPressThreshold );
        if ( controlIndex >= static_cast<uint16>( GamepadButton::Count ) )
            return false;
        return wasButtonReleased( static_cast<GamepadButton>( controlIndex ) );
    }

    bool GamepadDevice::isButtonDown( GamepadButton button ) const
    {
        const uint32 bit = EnumUtil::bit<uint32>( button );
        return ( _buttonMask & bit ) != 0;
    }

    bool GamepadDevice::wasButtonPressed( GamepadButton button ) const
    {
        const uint32 bit = EnumUtil::bit<uint32>( button );
        return ( ( _buttonMask & bit ) != 0 ) && ( ( _previousButtonMask & bit ) == 0 );
    }

    bool GamepadDevice::wasButtonReleased( GamepadButton button ) const
    {
        const uint32 bit = EnumUtil::bit<uint32>( button );
        return ( ( _buttonMask & bit ) == 0 ) && ( ( _previousButtonMask & bit ) != 0 );
    }

    void GamepadDevice::setButtonDown( GamepadButton button, bool bDown )
    {
        const size_t index = static_cast<size_t>( button );
        if ( index >= kEnumCount<GamepadButton> )
            return;

        const uint32 bit = EnumUtil::bit<uint32>( button );
        if ( bDown )
            _buttonMask |= bit;
        else
            _buttonMask &= ~bit;
    }

    void GamepadDevice::setAxis( Axis axis, float32 value )
    {
        switch ( axis )
        {
            case Axis::LeftX:
            {
                _leftStick._x = value;
                break;
            }
            case Axis::LeftY:
            {
                _leftStick._y = value;
                break;
            }
            case Axis::RightX:
            {
                _rightStick._x = value;
                break;
            }
            case Axis::RightY:
            {
                _rightStick._y = value;
                break;
            }
            case Axis::LeftTrigger:
            {
                _leftTrigger = value < _triggerDeadzone ? 0.0f : value;
                break;
            }
            case Axis::RightTrigger:
            {
                _rightTrigger = value < _triggerDeadzone ? 0.0f : value;
                break;
            }
            case Axis::GyroPitch:
            {
                _gyro._x = value;
                break;
            }
            case Axis::GyroYaw:
            {
                _gyro._y = value;
                break;
            }
            case Axis::GyroRoll:
            {
                _gyro._z = value;
                break;
            }
            case Axis::DeviceGyroPitch:
            {
                _deviceGyro._x = value;
                break;
            }
            case Axis::DeviceGyroYaw:
            {
                _deviceGyro._y = value;
                break;
            }
            case Axis::DeviceGyroRoll:
            {
                _deviceGyro._z = value;
                break;
            }
            case Axis::Count:
            {
                break;
            }
        }
    }

    void GamepadDevice::setSensorGyro( const float3& sensorRate )
    {
        const float3 rate = toEngineGyro( sensorRate );
        setAxis( Axis::GyroPitch, rate._x );
        setAxis( Axis::GyroYaw, rate._y );
        setAxis( Axis::GyroRoll, rate._z );
    }

    float3 PlatformGamepadLayout::toScreenGyro( const float3& deviceRate, uint32 quarterTurns )
    {
        // ROTATION_90 은 기기를 반시계로 눕혀 위가 왼쪽이다 — 화면 오른쪽은 기기 -Y, 화면 위는 기기 +X.
        switch ( quarterTurns % 4 )
        {
            case 1:
                return float3{ -deviceRate._y, deviceRate._x, deviceRate._z };
            case 2:
                return float3{ -deviceRate._x, -deviceRate._y, deviceRate._z };
            case 3:
                return float3{ deviceRate._y, -deviceRate._x, deviceRate._z };
            default:
                return deviceRate;
        }
    }

    optional<GamepadButton> PlatformGamepadLayout::mapStandardButton( uint32 index )
    {
        struct IndexButton
        {
            uint32        _index;
            GamepadButton _button;
        };
        // https://w3c.github.io/gamepad/#remapping — 0 아래 · 1 오른쪽 · 2 왼쪽 · 3 위 얼굴 버튼, 4 · 5 어깨, 8 · 9 가운데 왼쪽 · 오른쪽, 10 · 11 스틱 누름, 12 ~ 15 D패드 위 · 아래 · 왼쪽 · 오른쪽.
        // 엔진 버튼이 없는 번호(6 · 7 방아쇠, 16 홈)는 줄이 없다 — 번호로 바로 짚는 표에 "없음" 칸을 두면 끝 표식이 값으로 샌다.
        static constexpr IndexButton kButtons[] = {
            { 0,             GamepadButton::A},
            { 1,             GamepadButton::B},
            { 2,             GamepadButton::X},
            { 3,             GamepadButton::Y},
            { 4,  GamepadButton::LeftShoulder},
            { 5, GamepadButton::RightShoulder},
            { 8,          GamepadButton::Back},
            { 9,         GamepadButton::Start},
            {10,     GamepadButton::LeftThumb},
            {11,    GamepadButton::RightThumb},
            {12,        GamepadButton::DPadUp},
            {13,      GamepadButton::DPadDown},
            {14,      GamepadButton::DPadLeft},
            {15,     GamepadButton::DPadRight},
        };
        for ( const IndexButton& entry : kButtons )
        {
            if ( entry._index == index )
                return entry._button;
        }
        return nullopt;
    }

    uint32 PlatformGamepadLayout::makeStandardButtonMask( const bool* pDigital, uint32 count )
    {
        uint32 mask = 0;
        for ( uint32 index = 0; pDigital != nullptr && index < count; ++index )
        {
            const optional<GamepadButton> button = mapStandardButton( index );
            if ( pDigital[index] && button.has_value() )
                mask |= EnumUtil::bit<uint32>( *button );
        }
        return mask;
    }

    void PlatformGamepadLayout::splitHatAxis( float32 value, bool& bOutNegative, bool& bOutPositive )
    {
        bOutNegative = value <= -kHatThreshold;
        bOutPositive = value >= kHatThreshold;
    }
} // namespace sw
