#include "pch.h"

#include "Engine/UI/Input/UIActionGlyphSource.h"

#include "Core/String/Name/hashed_string.h"

#include "Engine/Platform/Input/IInputDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"

namespace sw
{
    const InputMap* UIActionGlyphSource::findActionMap( const hashed_string& action ) const
    {
        if ( _pInput != nullptr && _pInput->getInputMap().getDef().hasAction( action ) )
            return &_pInput->getInputMap();
        if ( _pUIInputMap != nullptr && _pUIInputMap->getDef().hasAction( action ) )
            return _pUIInputMap;
        return nullptr;
    }

    string UIActionGlyphSource::findGlyph( string_view action ) const
    {
        const hashed_string   name( action );
        const InputMap* const pMap = findActionMap( name );
        if ( pMap == nullptr )
            return "[ ? ]";
        return InputGlyphResolver::findActionGlyph( *pMap, name, getStyle() );
    }

    InputGlyphStyle UIActionGlyphSource::getStyle() const
    {
        return _pInput != nullptr ? _pInput->getActiveGlyphStyle() : InputGlyphStyle::KeyboardMouse;
    }
} // namespace sw
