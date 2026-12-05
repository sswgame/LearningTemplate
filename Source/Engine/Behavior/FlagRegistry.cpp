#include "pch.h"

#include "Engine/Behavior/FlagRegistry.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    namespace
    {
        struct FlagRegistryInternal
        {
            using Table = HashedStringPool::DeclaredNameTable;
            using Entry = HashedStringPool::DeclaredNameEntry;

            /** @brief 플래그 표입니다. 이름 풀이 들고(태그 표와 같은 자리), 풀이 서지 않았으면 nullptr 이다. */
            static Table* findTable() { return HashedStringPool::findDeclaredNameTable( HashedStringPool::DeclaredNameDomain::Flag ); }

            static uint64 hashName( string_view name ) { return Hash::compute( name.data(), name.size(), TextCase::IgnoreCase ); }
        };
    } // namespace
} // namespace sw

namespace sw
{
    expected<FlagName> FlagRegistry::declare( const hashed_string& name )
    {
        if ( name.empty() )
            return unexpected( Error{ ErrorKind::InvalidArgument, "a flag name is empty" } );
        FlagRegistryInternal::Table* pTable = FlagRegistryInternal::findTable();
        if ( pTable == nullptr )
            return unexpected( Error{ ErrorKind::Unsupported, "the name pool is not up (flags are declared after it starts)", name.view() } );
        const uint64                                id = FlagRegistryInternal::hashName( name.view() );
        const HashedStringPool::ScopedPoolMemoryTag poolMemoryTag;
        UniqueLock<shared_mutex>                    lock{ pTable->_mutex };
        const auto [it, bInserted] = pTable->_mapEntry.try_emplace( id, FlagRegistryInternal::Entry{ name.c_str(), 0 } );
        // 같은 플래그를 두 팩이 같은 철자로 선언하면 하나다. 철자가 다르면 오류이고, 이름이 다르면 해시가 부딪힌 것이다.
        if ( bInserted == false && string_view( it->second._pName ) != name.view() )
        {
            const bool bSameName = StringUtil::equals( string_view( it->second._pName ), name.view(), TextCase::IgnoreCase );
            return unexpected( Error{ ErrorKind::AlreadyExists, bSameName ? "the flag is already declared with another spelling" : "the flag shares a hash with another declared flag", name.view() } );
        }
        return FlagName{ id, it->second._pName };
    }

    optional<FlagName> FlagRegistry::find( string_view name )
    {
        const FlagRegistryInternal::Table* pTable = FlagRegistryInternal::findTable();
        if ( name.empty() || pTable == nullptr )
            return nullopt;
        const uint64                   id = FlagRegistryInternal::hashName( name );
        ScopedSharedLock<shared_mutex> lock{ pTable->_mutex };
        const auto                     it = pTable->_mapEntry.find( id );
        if ( it == pTable->_mapEntry.end() || StringUtil::equals( string_view( it->second._pName ), name, TextCase::IgnoreCase ) == false )
            return nullopt;
        return FlagName{ id, it->second._pName };
    }

    expected<FlagName> FlagRegistry::resolve( string_view name, string_view sourceName )
    {
        const optional<FlagName> flag = find( name );
        if ( flag.has_value() )
            return *flag;
        SW_LOG_ERROR_ID( "FlagRegistry.Undeclared", "%#: flag '%#' is not declared in the flag tables (<pack>/data/flags.xml) - declare it there or fix the spelling", sourceName, name );
        return unexpected( Error{ ErrorKind::NotFound, "the flag is not declared", name } );
    }

    void FlagRegistry::collectAll( vector<FlagName>& outListFlag )
    {
        outListFlag.clear();
        const FlagRegistryInternal::Table* pTable = FlagRegistryInternal::findTable();
        if ( pTable == nullptr )
            return;
        {
            ScopedSharedLock<shared_mutex> lock{ pTable->_mutex };
            outListFlag.reserve( pTable->_mapEntry.size() );
            for ( const auto& [id, entry] : pTable->_mapEntry )
            {
                outListFlag.push_back( FlagName{ id, entry._pName } );
            }
        }
        VectorUtil::sort( outListFlag, []( const FlagName& lhs, const FlagName& rhs )
        { return StringUtil::compare( lhs.getString(), rhs.getString(), TextCase::IgnoreCase ) < 0; } );
    }

    expected<void> FlagRegistry::remove( FlagName flag )
    {
        FlagRegistryInternal::Table* pTable = FlagRegistryInternal::findTable();
        if ( flag.isValid() && pTable != nullptr )
        {
            UniqueLock<shared_mutex> lock{ pTable->_mutex };
            const auto               it = pTable->_mapEntry.find( flag.getID() );
            if ( it != pTable->_mapEntry.end() )
            {
                pTable->_mapEntry.erase( it );
                return {};
            }
        }
        return unexpected( Error{ ErrorKind::NotFound, "the flag is not declared", flag.isValid() ? flag.getString() : "" } );
    }
} // namespace sw
