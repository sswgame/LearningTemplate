#include "pch.h"

#include "Engine/Gameplay/Behavior/AttributeRegistry.h"

#include "Core/Base/StdHeaders.h"
#include "Core/Log/Logger.h"
#include "Core/String/Name/DeclaredNameRegistry.h"

namespace sw
{
    namespace
    {
        using AttributeNameTable = DeclaredNameRegistry<AttributeName, hashed_string::computeHash( "Attribute" )>;
    } // namespace
} // namespace sw

namespace sw
{
    expected<DeclaredNameResult<AttributeName>> AttributeRegistry::declare( const hashed_string& name )
    {
        if ( name.empty() )
            return unexpected( Error{ ErrorKind::InvalidArgument, "an attribute name is empty" } );
        return AttributeNameTable::declare( name.view(), 0 ); // 어트리뷰트는 계층이 없어 늘 뿌리다
    }

    optional<AttributeName> AttributeRegistry::find( string_view name )
    {
        return AttributeNameTable::find( name );
    }

    expected<AttributeName> AttributeRegistry::resolve( string_view name, string_view sourceName )
    {
        const optional<AttributeName> attribute = find( name );
        if ( attribute.has_value() )
            return *attribute;
        SW_LOG_ERROR_ID( "AttributeRegistry.Undeclared", "%#: 어트리뷰트 '%#' 를 선언한 어트리뷰트 세트가 없다 - 어빌리티 카탈로그의 어트리뷰트 세트에 더하거나 철자를 고친다", sourceName, name );
        return unexpected( Error{ ErrorKind::NotFound, "the attribute is not declared", name } );
    }
} // namespace sw
