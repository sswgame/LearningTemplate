#include "pch.h"

#include "Engine/Input/Devices/MouseDevice.h"

namespace sw
{
    TouchDevice::TouchDevice()
        : _arrPosition{}
        , _pointers{}
    {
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
        _arrPosition[pointerIndex] = int2{ x, y };
        _pointers.setDown( pointerIndex, bDown );
    }

    int2 TouchDevice::getPointerPosition( const uint16 pointerIndex ) const
    {
        return pointerIndex < kMaxPointerCount ? _arrPosition[pointerIndex] : int2{};
    }
} // namespace sw
