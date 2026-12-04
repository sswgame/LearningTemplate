#include "pch.h"

#include "Engine/InputCore/Key.h"

#include "Engine/Base/EngineSubsystems.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    Key findKeyByName( string_view name )
    {
        return tryParseEnum<Key>( name ).value_or( Key::Unknown );
    }

    const utf8* getKeyName( Key key )
    {
        if ( engine::isEveryEngineSubsystemBound() )
            return engine::getSubsystem<TypeRegistry>().enumToString( key );
        return "Unknown";
    }

    MouseButton findMouseButtonByName( string_view name )
    {
        return tryParseEnum<MouseButton>( name ).value_or( MouseButton::Count );
    }

    const utf8* getMouseButtonName( MouseButton button )
    {
        if ( engine::isEveryEngineSubsystemBound() )
            return engine::getSubsystem<TypeRegistry>().enumToString( button );
        return "Unknown";
    }
} // namespace sw
