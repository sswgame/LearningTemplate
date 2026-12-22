#include "pch.h"

#include "Engine/UI/Input/UIActionGlyphSource.h"

#include "Core/String/Name/hashed_string.h"

#include "Engine/Platform/Input/IInputDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"

namespace sw
{
    string UIActionGlyphSource::findGlyph( string_view action ) const
    {
        const hashed_string   name( action );
        const InputGlyphStyle style = getStyle();
        if ( _pInput != nullptr && _pInput->getInputMap().getActionHandle( name ).isValid() )
            return InputGlyphResolver::findActionGlyph( _pInput->getInputMap(), name, style );
        if ( _pUIInputMap != nullptr && _pUIInputMap->getActionHandle( name ).isValid() )
            return InputGlyphResolver::findActionGlyph( *_pUIInputMap, name, style );
        return "[ ? ]";
    }

    InputGlyphStyle UIActionGlyphSource::getStyle() const
    {
        return _pInput != nullptr ? _pInput->getActiveGlyphStyle() : InputGlyphStyle::KeyboardMouse;
    }
} // namespace sw
