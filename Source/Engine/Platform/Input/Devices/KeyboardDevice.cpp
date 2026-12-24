#include "pch.h"

#include "Engine/Platform/Input/Devices/KeyboardDevice.h"

namespace sw
{
    KeyboardDevice::KeyboardDevice()
        : _keys{}
        , _hiddenKeys{}
    {
    }

    void KeyboardDevice::poll( [[maybe_unused]] float32 deltaTime )
    {
    }

    void KeyboardDevice::onFrameBegin( [[maybe_unused]] float32 deltaTime )
    {
        _keys.clearEdges();
    }

    void KeyboardDevice::onFrameEnd()
    {
        _keys.clearEdges();
    }

    void KeyboardDevice::resetState()
    {
        _keys.reset();
    }

    void KeyboardDevice::hideFrameEdges()
    {
        _hiddenKeys = _keys;
        _keys.clearEdges();
    }

    bool KeyboardDevice::isControlDown( uint16 controlIndex ) const
    {
        return _keys.isDown( controlIndex );
    }

    bool KeyboardDevice::wasControlPressed( uint16 controlIndex ) const
    {
        return _keys.wasPressed( controlIndex );
    }

    bool KeyboardDevice::wasControlReleased( uint16 controlIndex ) const
    {
        return _keys.wasReleased( controlIndex );
    }

    bool KeyboardDevice::isKeyDown( Key key ) const
    {
        return _keys.isDown( static_cast<size_t>( key ) );
    }

    bool KeyboardDevice::wasKeyPressed( Key key ) const
    {
        return _keys.wasPressed( static_cast<size_t>( key ) );
    }

    bool KeyboardDevice::wasKeyReleased( Key key ) const
    {
        return _keys.wasReleased( static_cast<size_t>( key ) );
    }
} // namespace sw
