#include "pch.h"

#include "Engine/Platform/Input/InputPointerLock.h"

#include "Core/Base/EnumUtil.h"

#include "Engine/Platform/Window/GenericWindow.h"

namespace sw
{
    InputPointerLock::InputPointerLock( Delegate<void()> onReleased )
        : _cursorShape{ CursorShape::Arrow }
        , _consumedButtonMask{ 0 }
        , _bEngaged{ SW_FALSE }
        , _bAltHeld{ SW_FALSE }
        , _bCursorHidden{ SW_FALSE }
        , _reserved{ 0 }
        , _claims{ std::move( onReleased ) }
    {
    }

    void InputPointerLock::clear()
    {
        _claims.clear();
        _consumedButtonMask = 0;
    }

    void InputPointerLock::onFocusLost()
    {
        _bEngaged = SW_FALSE;
        _bAltHeld = SW_FALSE;
    }

    WindowPointerLock InputPointerLock::getWantedMode() const
    {
        const WindowPointerLock* const pLast = _claims.findLast();
        return pLast != nullptr ? *pLast : WindowPointerLock::Released;
    }

    bool InputPointerLock::setAltHeld( bool bHeld )
    {
        if ( isAltHeld() == bHeld )
            return false;
        _bAltHeld = bHeld ? SW_TRUE : SW_FALSE;
        return true;
    }

    void InputPointerLock::consumeButton( MouseButton button )
    {
        _consumedButtonMask = static_cast<uint8>( _consumedButtonMask | EnumUtil::bit<uint32>( button ) );
    }

    bool InputPointerLock::tryReleaseButton( MouseButton button )
    {
        if ( isButtonConsumed( button ) == false )
            return false;
        _consumedButtonMask = static_cast<uint8>( _consumedButtonMask & ~EnumUtil::bit<uint32>( button ) );
        return true;
    }

    bool InputPointerLock::isButtonConsumed( MouseButton button ) const
    {
        return button < MouseButton::Count && ( _consumedButtonMask & EnumUtil::bit<uint32>( button ) ) != 0;
    }

    bool InputPointerLock::setCursorHidden( bool bHidden )
    {
        if ( ( _bCursorHidden == SW_TRUE ) == bHidden )
            return false;
        _bCursorHidden = bHidden ? SW_TRUE : SW_FALSE;
        return true;
    }

    bool InputPointerLock::setCursorShape( CursorShape shape )
    {
        if ( _cursorShape == shape )
            return false;
        _cursorShape = shape;
        return _bCursorHidden == SW_FALSE;
    }
} // namespace sw
