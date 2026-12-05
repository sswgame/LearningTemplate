#include "pch.h"

#include "Core/String/Name/TagID.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/String/Name/TagRegistry.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    namespace
    {
        struct TagRegistryInternal
        {
            using Table = HashedStringPool::DeclaredNameTable;
            using Entry = HashedStringPool::DeclaredNameEntry;

            /** @brief 태그 표입니다. 이름 풀이 들고, 풀이 서지 않았으면 nullptr 이다. */
            static Table* findTable() { return HashedStringPool::findDeclaredNameTable( HashedStringPool::DeclaredNameDomain::Tag ); }

            /** @brief 이름의 id 입니다. 대소문자를 무시한다 — 이름 풀의 같음(`hashed_string`)과 같은 규칙이라 `Player` · `player` 는 한 태그다. */
            static uint64 hashName( string_view name ) { return Hash::compute( name.data(), name.size(), TextCase::IgnoreCase ); }

            /** @brief 잠금을 든 채로 @p id 의 줄을 찾습니다. */
            static const Entry* findLocked( const Table& table, uint64 id ) SW_REQUIRES_SHARED_LOCK( table._mutex )
            {
                const auto it = table._mapEntry.find( id );
                return it != table._mapEntry.end() ? &it->second : nullptr;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool TagID::isSubtagOf( const TagID& parentTag ) const
    {
        if ( getID() == parentTag.getID() )
            return true;
        const TagRegistryInternal::Table* pTable = TagRegistryInternal::findTable();
        if ( parentTag.isValid() == false || pTable == nullptr )
            return false;
        ScopedSharedLock<shared_mutex> lock{ pTable->_mutex };
        uint64                         id = getID();
        while ( id != 0 )
        {
            const TagRegistryInternal::Entry* pEntry = TagRegistryInternal::findLocked( *pTable, id );
            if ( pEntry == nullptr )
                return false;
            id = pEntry->_parentID;
            if ( id == parentTag.getID() )
                return true;
        }
        return false;
    }

    expected<TagID> TagRegistry::declare( TagID parent, string_view leafName )
    {
        if ( leafName.empty() || leafName.find( '.' ) != string_view::npos )
            return unexpected( Error{ ErrorKind::InvalidArgument, "a tag name part is empty or holds '.' (nest <Tag> elements for the hierarchy)", leafName } );
        TagRegistryInternal::Table* pTable = TagRegistryInternal::findTable();
        if ( pTable == nullptr )
            return unexpected( Error{ ErrorKind::Unsupported, "the name pool is not up (tags are declared after it starts)", leafName } );
        string fullName;
        if ( parent.isValid() )
        {
            if ( find( parent.getString() ).has_value() == false )
                return unexpected( Error{ ErrorKind::InvalidArgument, "the parent tag is not declared", leafName } );
            fullName.append( parent.getString() );
            fullName.push_back( '.' );
        }
        fullName.append( leafName );

        const hashed_string                         internedName{ string_view( fullName ) };
        const uint64                                id = TagRegistryInternal::hashName( fullName );
        const HashedStringPool::ScopedPoolMemoryTag poolMemoryTag;
        UniqueLock<shared_mutex>                    lock{ pTable->_mutex };
        const auto [it, bInserted] = pTable->_mapEntry.try_emplace( id, TagRegistryInternal::Entry{ internedName.c_str(), parent.getID() } );
        // 같은 태그를 두 표(팩)가 선언해도 된다(공용 뿌리 `State` 따위). 철자가 다르면 어느 쪽이 맞는지 모르므로 오류이고, 이름이 다르면 해시가 부딪힌 것이다.
        if ( bInserted == false && string_view( it->second._pName ) != string_view( fullName ) )
        {
            const bool bSameName = StringUtil::equals( string_view( it->second._pName ), fullName, TextCase::IgnoreCase );
            return unexpected( Error{ ErrorKind::AlreadyExists, bSameName ? "the tag is already declared with another spelling" : "the tag shares a hash with another declared tag", fullName } );
        }
        return TagID{ id, it->second._pName };
    }

    optional<TagID> TagRegistry::find( string_view name )
    {
        const TagRegistryInternal::Table* pTable = TagRegistryInternal::findTable();
        if ( name.empty() || pTable == nullptr )
            return nullopt;
        const uint64                      id = TagRegistryInternal::hashName( name );
        ScopedSharedLock<shared_mutex>    lock{ pTable->_mutex };
        const TagRegistryInternal::Entry* pEntry = TagRegistryInternal::findLocked( *pTable, id );
        if ( pEntry == nullptr || StringUtil::equals( string_view( pEntry->_pName ), name, TextCase::IgnoreCase ) == false )
            return nullopt;
        return TagID{ id, pEntry->_pName };
    }

    expected<TagID> TagRegistry::resolve( string_view name, string_view sourceName )
    {
        const optional<TagID> tag = find( name );
        if ( tag.has_value() )
            return *tag;
        SW_LOG_ERROR_ID( "TagRegistry.Undeclared", "%#: tag '%#' is not declared in the tag tables (<pack>/data/tags.xml) - declare it there or fix the spelling", sourceName, name );
        return unexpected( Error{ ErrorKind::NotFound, "the tag is not declared", name } );
    }

    TagID TagRegistry::requireNative( string_view name )
    {
        const optional<TagID> tag = find( name );
        if ( tag.has_value() == false )
            reportFatalError( "TagRegistry: the code names tag '%#' but the tag tables (<pack>/data/tags.xml) do not declare it", name );
        return *tag;
    }

    TagID TagRegistry::getParent( TagID tag )
    {
        const TagRegistryInternal::Table* pTable = TagRegistryInternal::findTable();
        if ( tag.isValid() == false || pTable == nullptr )
            return TagID{};
        ScopedSharedLock<shared_mutex>    lock{ pTable->_mutex };
        const TagRegistryInternal::Entry* pEntry = TagRegistryInternal::findLocked( *pTable, tag.getID() );
        if ( pEntry == nullptr || pEntry->_parentID == 0 )
            return TagID{};
        const TagRegistryInternal::Entry* pParent = TagRegistryInternal::findLocked( *pTable, pEntry->_parentID );
        return pParent != nullptr ? TagID{ pEntry->_parentID, pParent->_pName } : TagID{};
    }

    size_t TagRegistry::getCount()
    {
        const TagRegistryInternal::Table* pTable = TagRegistryInternal::findTable();
        if ( pTable == nullptr )
            return 0;
        ScopedSharedLock<shared_mutex> lock{ pTable->_mutex };
        return pTable->_mapEntry.size();
    }

    void TagRegistry::collectAll( vector<TagID>& outListTag )
    {
        outListTag.clear();
        const TagRegistryInternal::Table* pTable = TagRegistryInternal::findTable();
        if ( pTable == nullptr )
            return;
        {
            ScopedSharedLock<shared_mutex> lock{ pTable->_mutex };
            outListTag.reserve( pTable->_mapEntry.size() );
            for ( const auto& [id, entry] : pTable->_mapEntry )
            {
                outListTag.push_back( TagID{ id, entry._pName } );
            }
        }
        VectorUtil::sort( outListTag, []( const TagID& lhs, const TagID& rhs )
        { return StringUtil::compare( lhs.getString(), rhs.getString(), TextCase::IgnoreCase ) < 0; } );
    }

    expected<void> TagRegistry::remove( TagID tag )
    {
        TagRegistryInternal::Table* pTable = TagRegistryInternal::findTable();
        if ( tag.isValid() && pTable != nullptr )
        {
            UniqueLock<shared_mutex> lock{ pTable->_mutex };
            const auto               it = pTable->_mapEntry.find( tag.getID() );
            if ( it != pTable->_mapEntry.end() )
            {
                for ( const auto& [id, entry] : pTable->_mapEntry )
                {
                    if ( entry._parentID == tag.getID() )
                        return unexpected( Error{ ErrorKind::InvalidArgument, "the tag still has declared children (remove them first)", tag.getString() } );
                }
                pTable->_mapEntry.erase( it );
                return {};
            }
        }
        return unexpected( Error{ ErrorKind::NotFound, "the tag is not declared", tag.isValid() ? tag.getString() : "" } );
    }
} // namespace sw
