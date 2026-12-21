#include "pch.h"

#include "Core/String/Name/TagID.h"

#include "Core/Base/StdHeaders.h"
#include "Core/Container/string.h"
#include "Core/Log/Logger.h"
#include "Core/String/Name/DeclaredNameRegistry.h"
#include "Core/String/Name/TagRegistry.h"

namespace sw
{
    namespace
    {
        using TagNameTable = DeclaredNameRegistry<TagID, hashed_string::computeHash( "Tag" )>;
    } // namespace
} // namespace sw

namespace sw
{
    bool TagID::isSubtagOf( const TagID& parentTag ) const
    {
        return getID() == parentTag.getID() || TagNameTable::hasAncestor( getID(), parentTag.getID() );
    }

    expected<DeclaredNameResult<TagID>> TagRegistry::declare( TagID parent, string_view leafName )
    {
        if ( leafName.empty() || leafName.find( '.' ) != string_view::npos )
            return unexpected( Error{ ErrorKind::InvalidArgument, "a tag name part is empty or holds '.' (nest <Tag> elements for the hierarchy)", leafName } );
        string fullName;
        if ( parent.isValid() )
        {
            if ( find( parent.getString() ).has_value() == false )
                return unexpected( Error{ ErrorKind::InvalidArgument, "the parent tag is not declared", leafName } );
            fullName.append( parent.getString() );
            fullName.push_back( '.' );
        }
        fullName.append( leafName );
        return TagNameTable::declare( string_view( fullName ), parent.getID() );
    }

    optional<TagID> TagRegistry::find( string_view name )
    {
        return TagNameTable::find( name );
    }

    expected<TagID> TagRegistry::resolve( string_view name, string_view sourceName )
    {
        const optional<TagID> tag = find( name );
        if ( tag.has_value() )
            return *tag;
        SW_LOG_ERROR_ID( "TagRegistry.Undeclared", "%#: tag '%#' is not declared in the tag tables (<pack>/data/tags.xml) - declare it there or fix the spelling", sourceName, name );
        return unexpected( Error{ ErrorKind::NotFound, "the tag is not declared", name } );
    }

    TagID TagRegistry::requireNative( const HashedNameLiteral& name )
    {
        const optional<TagID> tag = TagNameTable::findNative( name );
        if ( tag.has_value() == false )
            reportFatalError( "TagRegistry: the code names tag '%#' but the tag tables (<pack>/data/tags.xml) do not declare it", name._pName );
        return *tag;
    }

    bool TagRegistry::containsSelfOrDescendant( const vector<TagID>& listTag, TagID parent )
    {
        return TagNameTable::containsSelfOrDescendant( listTag, parent.getID() );
    }

    TagID TagRegistry::getParent( TagID tag )
    {
        return TagNameTable::getParent( tag );
    }

    size_t TagRegistry::getCount()
    {
        return TagNameTable::getCount();
    }

    void TagRegistry::collectAll( vector<TagID>& outListTag )
    {
        TagNameTable::collectAll( outListTag );
    }

    expected<void> TagRegistry::remove( TagID tag )
    {
        return TagNameTable::remove( tag );
    }
} // namespace sw
