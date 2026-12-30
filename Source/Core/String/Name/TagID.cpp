#include "pch.h"

#include "Core/String/Name/TagID.h"

#include "Core/Base/StdHeaders.h"
#include "Core/Container/string.h"
#include "Core/Log/Logger.h"
#include "Core/String/Name/TagRegistry.h"

namespace sw
{
    bool TagID::isSubtagOf( const TagID& parentTag ) const
    {
        return getID() == parentTag.getID() || TagRegistry::hasAncestor( *this, parentTag );
    }

    expected<TagID::DeclareResult> TagRegistry::declare( TagID parent, string_view leafName )
    {
        if ( leafName.empty() || leafName.find( '.' ) != string_view::npos )
            return unexpected( Error{ Error::Type::InvalidArgument, "a tag name part is empty or holds '.' (nest <Tag> elements for the hierarchy)", leafName } );
        string fullName;
        if ( parent.isValid() )
        {
            if ( find( parent.getString() ).has_value() == false )
                return unexpected( Error{ Error::Type::InvalidArgument, "the parent tag is not declared", leafName } );
            fullName.append( parent.getString() );
            fullName.push_back( '.' );
        }
        fullName.append( leafName );
        return DeclaredNameRegistry::declare( string_view( fullName ), parent );
    }

    TagID TagRegistry::requireNative( const HashedNameLiteral& name )
    {
        const optional<TagID> tag = findNative( name );
        if ( tag.has_value() == false )
            FatalFormat::reportFatalError( "TagRegistry: the code names tag '%#' but the tag tables (*.tags.xml) do not declare it", name._pName );
        return *tag;
    }
} // namespace sw
