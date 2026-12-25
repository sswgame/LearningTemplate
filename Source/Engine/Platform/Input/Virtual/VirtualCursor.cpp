#include "pch.h"

#include "Engine/Platform/Input/Virtual/VirtualCursor.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Platform/Input/Devices/GamepadDevice.h"
#include "Engine/Platform/Input/Map/ActionBinding.h"

namespace sw
{
    VirtualCursor::VirtualCursor()
        : _settings{}
        , _position{ 0.0f, 0.0f }
        , _lastEmitted{ 0, 0 }
        , _bEnabled{ SW_FALSE }
        , _bHasEmitted{ SW_FALSE }
        , _bPrimaryDown{ SW_FALSE }
        , _bSecondaryDown{ SW_FALSE }
        , _bEmittedLastFrame{ SW_FALSE }
    {
    }

    void VirtualCursor::setEnabled( bool bEnabled )
    {
        _bEnabled          = bEnabled;
        _bEmittedLastFrame = SW_FALSE;
        // 켜고 끌 때 위치와 버튼 상태를 새로 잡는다. 꺼진 동안 누른 패드 버튼이 켜는 순간 "눌림" 으로 나오지 않게 한다.
        _bHasEmitted    = SW_FALSE;
        _bPrimaryDown   = SW_FALSE;
        _bSecondaryDown = SW_FALSE;
    }

    float2 VirtualCursor::computeVelocity( float2 stick ) const
    {
        const float2 shaped = StickDeadzone::applyRadialDeadzone( stick, _settings._deadzone, 1.0f, _settings._exponent );
        return float2{ shaped._x * _settings._speed, -shaped._y * _settings._speed };
    }

    void VirtualCursor::emitFrame( const GamepadDevice* pPad, int2 mousePosition, const InputViewRect& view, float32 deltaSeconds, vector<RawInputEvent>& outListEvent )
    {
        _bEmittedLastFrame         = SW_FALSE;
        const bool bCursorInactive = _bEnabled == false || pPad == nullptr || pPad->isConnected() == false || view.isEmpty();
        if ( bCursorInactive )
            return;
        SW_ASSERT( _settings._speed > 0.0f && "VirtualCursor: 엔진 입력 설정의 커서 속도를 받기 전에 켰다" );

        // 실제 마우스가 움직였으면(지난 프레임에 낸 위치와 다르면) 거기서 이어 움직인다.
        if ( _bHasEmitted == false || mousePosition != _lastEmitted )
            _position = mousePosition.toFloat2();
        const size_t eventCountBefore = outListEvent.size();

        const float2 stick    = _settings._bRightStick ? pPad->getRightStick() : pPad->getLeftStick();
        const float2 velocity = computeVelocity( stick );
        int2         target   = mousePosition;
        if ( velocity._x != 0.0f || velocity._y != 0.0f )
        {
            const float2 minCorner = view._origin.toFloat2();
            _position._x           = MathUtil::clamp( _position._x + velocity._x * deltaSeconds, minCorner._x, minCorner._x + static_cast<float32>( view._size._x - 1 ) );
            _position._y           = MathUtil::clamp( _position._y + velocity._y * deltaSeconds, minCorner._y, minCorner._y + static_cast<float32>( view._size._y - 1 ) );
            target                 = int2{ MathUtil::roundToInt<int32>( _position._x ), MathUtil::roundToInt<int32>( _position._y ) };
            if ( target != mousePosition )
                outListEvent.push_back( RawInputEvent::makeMouseMove( target._x, target._y ) );
        }

        const bool bPrimaryDown = pPad->isButtonDown( VirtualCursorSettings::kPrimaryButton );
        if ( bPrimaryDown != _bPrimaryDown )
        {
            outListEvent.push_back( bPrimaryDown ? RawInputEvent::makeMouseButtonDown( MouseButton::Left, target._x, target._y )
                                                 : RawInputEvent::makeMouseButtonUp( MouseButton::Left, target._x, target._y ) );
            _bPrimaryDown = bPrimaryDown;
        }
        const bool bSecondaryDown = pPad->isButtonDown( VirtualCursorSettings::kSecondaryButton );
        if ( bSecondaryDown != _bSecondaryDown )
        {
            outListEvent.push_back( bSecondaryDown ? RawInputEvent::makeMouseButtonDown( MouseButton::Right, target._x, target._y )
                                                   : RawInputEvent::makeMouseButtonUp( MouseButton::Right, target._x, target._y ) );
            _bSecondaryDown = bSecondaryDown;
        }

        _lastEmitted       = target;
        _bHasEmitted       = SW_TRUE;
        _bEmittedLastFrame = outListEvent.size() > eventCountBefore;
    }
} // namespace sw
