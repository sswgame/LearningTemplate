#include "pch.h"

#include "Engine/Platform/Input/InputFramePresses.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Platform/Input/RawInputEvent.h"
#include "Engine/Platform/Input/RawInputEventQueue.h"

namespace sw
{
    InputFramePresses::InputFramePresses()
        : _listPress{}
        , _listHiddenPress{}
        , _lookDelta{}
        , _hiddenLookDelta{}
        , _frameEndMicroseconds{ 0 }
    {
    }

    void InputFramePresses::markFrame( float32 deltaSeconds, vector<RawInputEvent>& inoutListEvent )
    {
        _frameEndMicroseconds = RawInputEventQueue::measureNowMicroseconds();
        // 창은 지난 프레임 길이만큼이다 — 엔진이 측정한 델타와 같은 시계(QPC)를 본다. 창 밖(그보다 먼저 들어온 이벤트)은 0, 시계 앞은 1 로 자른다.
        const int64   windowMicroseconds = MathUtil::max( int64{ 1 }, static_cast<int64>( static_cast<float64>( deltaSeconds ) * static_cast<float64>( constant::time::kMicrosecondsPerSecond ) ) );
        const int64   windowStart        = _frameEndMicroseconds - windowMicroseconds;
        const float64 inverseWindow      = 1.0 / static_cast<float64>( windowMicroseconds );
        for ( RawInputEvent& rawEvent : inoutListEvent )
        {
            const float64 place     = static_cast<float64>( rawEvent._timeMicroseconds - windowStart ) * inverseWindow;
            rawEvent._frameFraction = static_cast<float32>( MathUtil::clamp( place, 0.0, 1.0 ) );
        }
    }

    void InputFramePresses::clear()
    {
        _listPress.clear();
        _lookDelta = float2{};
    }

    void InputFramePresses::record( const RawInputEvent& rawEvent )
    {
        if ( rawEvent._type == RawInputEventType::MouseRawDelta )
        {
            _lookDelta += rawEvent._payload._mouseData._rawDelta;
            return;
        }
        InputKey   slot{};
        const bool bKeyPress     = rawEvent._type == RawInputEventType::KeyDown && rawEvent._bRepeat == SW_FALSE;
        const bool bMousePress   = rawEvent._type == RawInputEventType::MouseButtonDown || rawEvent._type == RawInputEventType::MouseDoubleClick;
        const bool bGamepadPress = rawEvent._type == RawInputEventType::GamepadButtonDown;
        if ( bKeyPress )
            slot = InputKey::fromKey( rawEvent._payload._keyData._key );
        else if ( bMousePress )
            slot = InputKey::fromMouseButton( rawEvent._payload._mouseData._button );
        else if ( bGamepadPress )
            slot = InputKey{ InputDeviceType::Gamepad, rawEvent._deviceIndex, static_cast<uint16>( rawEvent._payload._gamepadData._button ) };
        else
            return;
        if ( findInstant( slot ) != nullptr )
            return; // 첫 누름만 남긴다
        _listPress.push_back( Press{
            slot, InputPressInstant{ _lookDelta, rawEvent._frameFraction, rawEvent._timeMicroseconds }
        } );
    }

    void InputFramePresses::hide()
    {
        _listHiddenPress.clear();
        _listHiddenPress.swap( _listPress );
        _hiddenLookDelta = _lookDelta;
        _lookDelta       = float2{};
    }

    void InputFramePresses::restore()
    {
        _listPress.swap( _listHiddenPress );
        _lookDelta = _hiddenLookDelta;
    }

    const InputPressInstant* InputFramePresses::findInstant( const InputKey& slot ) const
    {
        const Press* const pPress = VectorUtil::findBy<&Press::_slot>( _listPress, slot );
        return pPress != nullptr ? &pPress->_instant : nullptr;
    }
} // namespace sw
