#include "pch.h"

#include "Engine/Platform/Input/Devices/MouseDevice.h"

#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

namespace sw
{
    MouseDevice::MouseDevice()
        : _hiddenFrame{}
        , _buttons{}
        , _mouse{}
        , _previousMouse{}
        , _delta{}
        , _rawDelta{}
        , _smoothDelta{}
        , _smoothVelocity{}
        , _smoothingFactor{ 0.0f }
        , _accelerationPower{ 1.0f }
        , _mouseWheelDelta{ 0.0f }
        , _mouseWheelHorizontalDelta{ 0.0f }
        , _clipSubRectLeft{ 0 }
        , _clipSubRectTop{ 0 }
        , _clipSubRectRight{ 0 }
        , _clipSubRectBottom{ 0 }
        , _lockMode{ MouseLockMode::None }
        , _bCursorVisible{ SW_TRUE }
        , _bPointerInside{ SW_FALSE }
        , _bPointerEntered{ SW_FALSE }
        , _bPointerLeft{ SW_FALSE }
        , _bHasSubRect{ SW_FALSE }
        , _bHasPosition{ SW_FALSE }
        , _bRawMotionSource{ SW_FALSE }
        , _bRawMotionThisFrame{ SW_FALSE }
        , _bRawMotionConfirmed{ SW_FALSE }
    {
        MouseDevice::resetState();
    }

    void MouseDevice::poll( [[maybe_unused]] float32 deltaTime )
    {
        // 마우스는 폴링하지 않는다. 이번 프레임의 이동은 이벤트가 쌓고(`setPosition`, `addRawDelta`), 스무딩은 이벤트를 모두 적용한 뒤
        // `onEventsDispatched` 가 한 번 적용한다.
    }

    void MouseDevice::onEventsDispatched( float32 deltaTime )
    {
        const float2 movement = getMovementDelta();
        if ( deltaTime <= 0.0f )
        {
            // 흐른 시간이 없는 프레임(재동기화 · 시간 0 으로 부른 테스트)은 속도를 정할 수 없다 — 이동을 그대로 넘기고 스무딩 상태는 그대로 둔다.
            _smoothDelta = movement;
            return;
        }
        const float32 frameSeconds = deltaTime;
        float32       velocityX    = movement._x / frameSeconds;
        float32       velocityY    = movement._y / frameSeconds;

        if ( _accelerationPower > 1.0f )
        {
            const float32 speedPerReference = MathUtil::sqrt( velocityX * velocityX + velocityY * velocityY ) * kSmoothingReferenceSeconds;
            if ( speedPerReference > 1.0f )
            {
                const float32 factor = MathUtil::pow( speedPerReference, _accelerationPower - 1.0f );
                velocityX *= factor;
                velocityY *= factor;
            }
        }

        if ( _smoothingFactor > 0.0f )
        {
            // 1 - exp( -dt / τ ) 를 설정값으로 바로 쓴다: exp( -dt / τ ) = factor^( dt / 기준 시간 ).
            const float32 alpha = 1.0f - MathUtil::pow( _smoothingFactor, frameSeconds / kSmoothingReferenceSeconds );
            _smoothVelocity._x += ( velocityX - _smoothVelocity._x ) * alpha;
            _smoothVelocity._y += ( velocityY - _smoothVelocity._y ) * alpha;
        }
        else
        {
            _smoothVelocity._x = velocityX;
            _smoothVelocity._y = velocityY;
        }

        _smoothDelta._x = _smoothVelocity._x * frameSeconds;
        _smoothDelta._y = _smoothVelocity._y * frameSeconds;
    }

    float2 MouseDevice::getMovementDelta() const
    {
        if ( isRawMotionConfirmed() || _bRawMotionThisFrame == SW_TRUE )
            return _rawDelta;
        return float2{ static_cast<float32>( _delta._x ), static_cast<float32>( _delta._y ) };
    }

    void MouseDevice::onFrameBegin( [[maybe_unused]] float32 deltaTime )
    {
        _buttons.clearEdges();

        _delta._x                  = _mouse._x - _previousMouse._x;
        _delta._y                  = _mouse._y - _previousMouse._y;
        _previousMouse._x          = _mouse._x;
        _previousMouse._y          = _mouse._y;
        _rawDelta._x               = 0.0f;
        _rawDelta._y               = 0.0f;
        _bRawMotionThisFrame       = SW_FALSE;
        _mouseWheelDelta           = 0.0f;
        _mouseWheelHorizontalDelta = 0.0f;

        _bPointerEntered = SW_FALSE;
        _bPointerLeft    = SW_FALSE;
    }

    void MouseDevice::onFrameEnd()
    {
        _previousMouse._x          = _mouse._x;
        _previousMouse._y          = _mouse._y;
        _rawDelta._x               = 0.0f;
        _rawDelta._y               = 0.0f;
        _bRawMotionThisFrame       = SW_FALSE;
        _mouseWheelDelta           = 0.0f;
        _mouseWheelHorizontalDelta = 0.0f;
        _buttons.clearEdges();
    }

    void MouseDevice::resetState()
    {
        _buttons.reset();
        _delta._x                  = 0;
        _delta._y                  = 0;
        _rawDelta._x               = 0.0f;
        _rawDelta._y               = 0.0f;
        _bRawMotionThisFrame       = SW_FALSE;
        _smoothDelta._x            = 0.0f;
        _smoothDelta._y            = 0.0f;
        _smoothVelocity._x         = 0.0f;
        _smoothVelocity._y         = 0.0f;
        _mouseWheelDelta           = 0.0f;
        _mouseWheelHorizontalDelta = 0.0f;
    }

    void MouseDevice::hideFrameEdges()
    {
        _hiddenFrame = HiddenFrame{ _buttons, _delta, _rawDelta, _smoothDelta, _mouseWheelDelta, _mouseWheelHorizontalDelta, _bRawMotionThisFrame, _bPointerEntered, _bPointerLeft };
        _buttons.clearEdges();
        _delta                     = int2{};
        _rawDelta                  = float2{};
        _smoothDelta               = float2{};
        _mouseWheelDelta           = 0.0f;
        _mouseWheelHorizontalDelta = 0.0f;
        _bRawMotionThisFrame       = SW_FALSE;
        _bPointerEntered           = SW_FALSE;
        _bPointerLeft              = SW_FALSE;
    }

    void MouseDevice::restoreFrameEdges()
    {
        _buttons                   = _hiddenFrame._buttons;
        _delta                     = _hiddenFrame._delta;
        _rawDelta                  = _hiddenFrame._rawDelta;
        _smoothDelta               = _hiddenFrame._smoothDelta;
        _mouseWheelDelta           = _hiddenFrame._wheel;
        _mouseWheelHorizontalDelta = _hiddenFrame._wheelHorizontal;
        _bRawMotionThisFrame       = _hiddenFrame._bRawMotionThisFrame;
        _bPointerEntered           = _hiddenFrame._bPointerEntered;
        _bPointerLeft              = _hiddenFrame._bPointerLeft;
    }

    bool MouseDevice::isControlDown( uint16 controlIndex ) const
    {
        if ( controlIndex >= kButtonCount )
            return false;
        return isButtonDown( static_cast<MouseButton>( controlIndex ) );
    }

    bool MouseDevice::wasControlPressed( uint16 controlIndex ) const
    {
        if ( controlIndex >= kButtonCount )
            return false;
        return wasButtonPressed( static_cast<MouseButton>( controlIndex ) );
    }

    bool MouseDevice::wasControlReleased( uint16 controlIndex ) const
    {
        if ( controlIndex >= kButtonCount )
            return false;
        return wasButtonReleased( static_cast<MouseButton>( controlIndex ) );
    }

    void MouseDevice::setPosition( int32 x, int32 y )
    {
        // 첫 위치는 기준점이 없다. (0, 0) 에서 그 위치까지를 이동으로 내면 시작할 때 1인칭 시점이 수백 픽셀만큼 튄다.
        if ( _bHasPosition == SW_FALSE )
        {
            setPositionWithoutDelta( x, y );
            return;
        }
        _delta._x = x - _previousMouse._x;
        _delta._y = y - _previousMouse._y;
        _mouse._x = x;
        _mouse._y = y;
    }

    void MouseDevice::setPositionWithoutDelta( int32 x, int32 y )
    {
        // 이번 프레임의 `_delta` 는 이미 계산되어 있다. 기준점(`_previousMouse`)도 함께 옮겨야 다음 이동이 되돌린 위치에서부터 측정된다.
        _mouse._x         = x;
        _mouse._y         = y;
        _previousMouse._x = x;
        _previousMouse._y = y;
        _bHasPosition     = SW_TRUE;
    }

    void MouseDevice::addRawDelta( float32 dx, float32 dy )
    {
        _rawDelta._x += dx;
        _rawDelta._y += dy;
        _bRawMotionThisFrame = SW_TRUE;
        _bRawMotionConfirmed = _bRawMotionSource; // 등록 뒤 첫 보고가 원천을 확정한다 — 등록 없이 온 이동(가상 입력)은 그 프레임만 원시다
    }

    void MouseDevice::addWheelDelta( float32 delta )
    {
        _mouseWheelDelta += delta;
    }

    void MouseDevice::addHorizontalWheelDelta( float32 delta )
    {
        _mouseWheelHorizontalDelta += delta;
    }

    void MouseDevice::setPointerInsideState( bool bInside )
    {
        const bool bWasInside = _bPointerInside == SW_TRUE;
        _bPointerInside       = bInside ? SW_TRUE : SW_FALSE;

        if ( bInside && ( bWasInside == false ) )
            _bPointerEntered = SW_TRUE;
        else if ( ( bInside == false ) && bWasInside )
            _bPointerLeft = SW_TRUE;
    }

    TouchDevice::TouchDevice()
        : _positionArray{}
        , _pointers{}
        , _hiddenPointers{}
    {
    }

    void TouchDevice::hideFrameEdges()
    {
        _hiddenPointers = _pointers;
        _pointers.clearEdges();
    }

    void TouchDevice::poll( [[maybe_unused]] float32 deltaTime )
    {
    }

    void TouchDevice::onFrameBegin( [[maybe_unused]] float32 deltaTime )
    {
        _pointers.clearEdges();
    }

    void TouchDevice::onFrameEnd()
    {
        _pointers.clearEdges();
    }

    void TouchDevice::resetState()
    {
        _pointers.reset();
    }

    bool TouchDevice::isControlDown( const uint16 controlIndex ) const
    {
        return _pointers.isDown( controlIndex );
    }

    bool TouchDevice::wasControlPressed( const uint16 controlIndex ) const
    {
        return _pointers.wasPressed( controlIndex );
    }

    bool TouchDevice::wasControlReleased( const uint16 controlIndex ) const
    {
        return _pointers.wasReleased( controlIndex );
    }

    void TouchDevice::setPointerState( const uint16 pointerIndex, const int32 x, const int32 y, const bool bDown )
    {
        if ( pointerIndex >= kMaxPointerCount )
            return;
        _positionArray[pointerIndex] = int2{ x, y };
        _pointers.setDown( pointerIndex, bDown );
    }

    int2 TouchDevice::getPointerPosition( const uint16 pointerIndex ) const
    {
        return pointerIndex < kMaxPointerCount ? _positionArray[pointerIndex] : int2{};
    }
} // namespace sw
