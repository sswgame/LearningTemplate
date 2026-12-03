#include "pch.h"

#include "Engine/Input/Devices/GamepadDevice.h"

#include "Core/Foundation/EnumUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Input/Feedback/HapticEffectDef.h"
#include "Engine/Input/GamepadButton.h"

namespace sw
{
    namespace
    {
        struct GamepadDeviceInternal
        {
            struct GamepadNameEntry
            {
                const utf8*   _pName;
                GamepadButton _button;
            };

            static constexpr GamepadNameEntry kArrGamepadNames[] = {
                {            "A",             GamepadButton::A},
                {            "B",             GamepadButton::B},
                {            "X",             GamepadButton::X},
                {            "Y",             GamepadButton::Y},
                {       "DPadUp",        GamepadButton::DPadUp},
                {     "DPadDown",      GamepadButton::DPadDown},
                {     "DPadLeft",      GamepadButton::DPadLeft},
                {    "DPadRight",     GamepadButton::DPadRight},
                {        "Start",         GamepadButton::Start},
                {         "Back",          GamepadButton::Back},
                { "LeftShoulder",  GamepadButton::LeftShoulder},
                {"RightShoulder", GamepadButton::RightShoulder},
                {    "LeftThumb",     GamepadButton::LeftThumb},
                {   "RightThumb",    GamepadButton::RightThumb},
            };
        };
    } // namespace

    GamepadButton findGamepadButtonByName( string_view name )
    {
        if ( name.empty() )
            return GamepadButton::Count;
        for ( const GamepadDeviceInternal::GamepadNameEntry& entry : GamepadDeviceInternal::kArrGamepadNames )
        {
            if ( StringUtil::equals( name, entry._pName ) )
                return entry._button;
        }
        return GamepadButton::Count;
    }

    const utf8* getGamepadButtonName( GamepadButton button )
    {
        for ( const GamepadDeviceInternal::GamepadNameEntry& entry : GamepadDeviceInternal::kArrGamepadNames )
        {
            if ( entry._button == button )
                return entry._pName;
        }
        return nullptr;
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

    GamepadDevice::GamepadDevice( uint32 deviceIndex )
        : _onConnectionChanged{}
        , _deviceIndex{ deviceIndex }
        , _buttonMask{ 0 }
        , _previousButtonMask{ 0 }
        , _leftStick{}
        , _rightStick{}
        , _leftTrigger{ 0.0f }
        , _rightTrigger{ 0.0f }
        , _previousLeftTrigger{ 0.0f }
        , _previousRightTrigger{ 0.0f }
        , _leftMotorSpeed{ 0.0f }
        , _rightMotorSpeed{ 0.0f }
        , _triggerDeadzone{ 0.0f }
        , _triggerPressThreshold{ 0.0f }
        , _feedbackOutput{ *this }
        , _hapticPlayback{}
        , _bSuppressEdgeOnce{ SW_FALSE }
        , _bVirtualSession{ SW_FALSE }
        , _bVirtualConnected{ SW_FALSE }
        , _reserved{ 0 }
    {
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
        return playHaptic( HapticEffectDef::makeConstant( leftMotor, rightMotor, length ) );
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
        if ( controlIndex == 100 ) // 왼쪽 트리거
            return isLeftTriggerDown( getCheckedPressThreshold() );
        if ( controlIndex == 101 ) // 오른쪽 트리거
            return isRightTriggerDown( getCheckedPressThreshold() );
        if ( controlIndex >= static_cast<uint16>( GamepadButton::Count ) )
            return false;
        return isButtonDown( static_cast<GamepadButton>( controlIndex ) );
    }

    bool GamepadDevice::wasControlPressed( uint16 controlIndex ) const
    {
        if ( controlIndex == 100 )
            return ( _leftTrigger >= getCheckedPressThreshold() ) && ( _previousLeftTrigger < _triggerPressThreshold );
        if ( controlIndex == 101 )
            return ( _rightTrigger >= getCheckedPressThreshold() ) && ( _previousRightTrigger < _triggerPressThreshold );
        if ( controlIndex >= static_cast<uint16>( GamepadButton::Count ) )
            return false;
        return wasButtonPressed( static_cast<GamepadButton>( controlIndex ) );
    }

    bool GamepadDevice::wasControlReleased( uint16 controlIndex ) const
    {
        if ( controlIndex == 100 )
            return ( _leftTrigger < getCheckedPressThreshold() ) && ( _previousLeftTrigger >= _triggerPressThreshold );
        if ( controlIndex == 101 )
            return ( _rightTrigger < getCheckedPressThreshold() ) && ( _previousRightTrigger >= _triggerPressThreshold );
        if ( controlIndex >= static_cast<uint16>( GamepadButton::Count ) )
            return false;
        return wasButtonReleased( static_cast<GamepadButton>( controlIndex ) );
    }

    float32 GamepadDevice::getControlValue( uint16 controlIndex ) const
    {
        if ( controlIndex == 100 ) // 왼쪽 트리거
            return _leftTrigger;
        if ( controlIndex == 101 ) // 오른쪽 트리거
            return _rightTrigger;
        if ( controlIndex == 102 ) // 왼쪽 스틱 X
            return _leftStick._x;
        if ( controlIndex == 103 ) // 왼쪽 스틱 Y
            return _leftStick._y;
        if ( controlIndex == 104 ) // 오른쪽 스틱 X
            return _rightStick._x;
        if ( controlIndex == 105 ) // 오른쪽 스틱 Y
            return _rightStick._y;
        return isControlDown( controlIndex ) ? 1.0f : 0.0f;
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
        if ( index >= static_cast<size_t>( GamepadButton::Count ) )
            return;

        const uint32 bit = 1u << index;
        if ( bDown )
            _buttonMask |= bit;
        else
            _buttonMask &= ~bit;
    }

    void GamepadDevice::setAxis( uint16 axisIndex, float32 value )
    {
        switch ( axisIndex )
        {
            case 0:
            {
                _leftStick._x = value;
                break;
            }
            case 1:
            {
                _leftStick._y = value;
                break;
            }
            case 2:
            {
                _rightStick._x = value;
                break;
            }
            case 3:
            {
                _rightStick._y = value;
                break;
            }
            case 4:
            {
                _leftTrigger = value < _triggerDeadzone ? 0.0f : value;
                break;
            }
            case 5:
            {
                _rightTrigger = value < _triggerDeadzone ? 0.0f : value;
                break;
            }
            default:
            {
                break;
            }
        }
    }

} // namespace sw
