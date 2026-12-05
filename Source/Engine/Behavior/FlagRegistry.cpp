#include "pch.h"

#include "Engine/Behavior/FlagRegistry.h"

#include "Core/Base/StdHeaders.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Hash/Hash.h"
#include "Core/Memory/LifetimeScope.h"
#include "Core/String/Name/NameHashIndex.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    namespace
    {
        struct FlagRegistryInternal
        {
            using Index = NameHashIndex<uint64, const utf8*>; ///< 이름 해시 → 처음 선언한 철자(이름 풀의 글자)

            static inline shared_mutex s_mutex;
            /** @brief 선언된 플래그입니다. 엔진 수명 범위가 소유한다 — 태그 표(`TagRegistry`)와 같은 까닭으로 문맥 없이 불리는 조건식 컴파일이 읽는다. */
            static inline ScopeOwned<Index> s_index;

            static uint64 hashName( string_view name ) { return Hash::compute( name.data(), name.size(), TextCase::IgnoreCase ); }
        };
    } // namespace
} // namespace sw

namespace sw
{
    expected<void> FlagRegistry::declare( const hashed_string& name )
    {
        if ( name.empty() )
            return unexpected( Error{ ErrorKind::InvalidArgument, "a flag name is empty" } );
        FlagRegistryInternal::Index* pIndex = FlagRegistryInternal::s_index.getOrCreate();
        if ( pIndex == nullptr )
            return unexpected( Error{ ErrorKind::Unsupported, "the flag table is closed (engine shutdown)", name.view() } );
        const uint64             id = FlagRegistryInternal::hashName( name.view() );
        UniqueLock<shared_mutex> lock{ FlagRegistryInternal::s_mutex };
        const utf8* const* const ppExisting = pIndex->find( id );
        if ( ppExisting != nullptr && string_view( *ppExisting ) != name.view() )
            return unexpected( Error{ ErrorKind::AlreadyExists, "the flag is already declared with another spelling", name.view() } );
        return pIndex->assign( name.view(), id, name.c_str() );
    }

    bool FlagRegistry::isDeclared( string_view name )
    {
        const FlagRegistryInternal::Index* pIndex = FlagRegistryInternal::s_index.find();
        if ( name.empty() || pIndex == nullptr )
            return false;
        const uint64                   id = FlagRegistryInternal::hashName( name );
        ScopedSharedLock<shared_mutex> lock{ FlagRegistryInternal::s_mutex };
        const utf8* const* const       ppName = pIndex->find( id );
        return ppName != nullptr && StringUtil::equals( string_view( *ppName ), name, TextCase::IgnoreCase );
    }
} // namespace sw
