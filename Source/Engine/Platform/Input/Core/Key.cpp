#include "pch.h"

#include "Engine/Platform/Input/Core/Key.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    Key findKeyByName( string_view name )
    {
        return tryParseEnum<Key>( name ).value_or( Key::Unknown );
    }

    MouseButton findMouseButtonByName( string_view name )
    {
        return tryParseEnum<MouseButton>( name ).value_or( MouseButton::Count );
    }
} // namespace sw
