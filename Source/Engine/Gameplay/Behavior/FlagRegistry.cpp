#include "pch.h"

#include "Engine/Gameplay/Behavior/FlagRegistry.h"

#include "Core/Base/StdHeaders.h"
#include "Core/Log/Logger.h"
#include "Core/String/Name/DeclaredNameRegistry.h"

namespace sw
{
    namespace
    {
        using FlagNameTable = DeclaredNameRegistry<FlagName, hashed_string::computeHash( "Flag" )>;
    } // namespace

    expected<DeclaredNameResult<FlagName>> FlagRegistry::declare( const hashed_string& name, FlagLifetime lifetime )
    {
        if ( name.empty() )
            return unexpected( Error{ Error::Type::InvalidArgument, "a flag name is empty" } );
        return FlagNameTable::declare( name.view(), 0, static_cast<uint32>( lifetime ) ); // 플래그는 계층이 없어 늘 뿌리다
    }

    optional<FlagLifetime> FlagRegistry::findLifetime( FlagName flag )
    {
        const optional<uint32> payload = FlagNameTable::findPayload( flag );
        if ( payload.has_value() == false )
            return nullopt;
        return static_cast<FlagLifetime>( *payload );
    }

    optional<FlagName> FlagRegistry::find( string_view name )
    {
        return FlagNameTable::find( name );
    }

    expected<FlagName> FlagRegistry::resolve( string_view name, string_view sourceName )
    {
        const optional<FlagName> flag = find( name );
        if ( flag.has_value() )
            return *flag;
        SW_LOG_ERROR_ID( "FlagRegistry.Undeclared", "%#: flag '%#' is not declared in the flag tables (*.flags.xml) - declare it there or fix the spelling", sourceName, name );
        return unexpected( Error{ Error::Type::NotFound, "the flag is not declared", name } );
    }

    void FlagRegistry::collectAll( vector<FlagName>& outListFlag )
    {
        FlagNameTable::collectAll( outListFlag );
    }

    expected<void> FlagRegistry::remove( FlagName flag )
    {
        return FlagNameTable::remove( flag );
    }
} // namespace sw
