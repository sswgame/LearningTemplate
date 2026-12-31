/**
 * @file DeclaredNameRegistry.h
 * @brief 선언된 이름(태그 · 게임 플래그 · 어트리뷰트)의 선언 표입니다. 줄은 이름 풀이 들고(`HashedStringPool::findDeclaredNameTable`), 표마다 다른 것은 이름 형식뿐이다.
 * @details 이름을 묻는 쪽은 종류의 표(`TagRegistry` · `FlagRegistry` · `AttributeRegistry`)로 부른다. 제 규칙(태그의 계층 · 플래그의 수명 · 범위)이 있는 표만 이 형식을 상속하고, 없으면 별칭이다.
 *          이름은 대소문자를 무시한다(이름 풀의 같음과 같은 규칙). 언리얼 `UGameplayTagsManager` 의 선언 표 자리이고, 표 종류마다 사본을 두지 않는다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/spin_lock.h"
#include "Core/Container/vector.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/String/ClosestName.h"
#include "Core/String/Name/DeclaredName.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    /** @brief 이름 형식(`TagID` · `FlagName`)은 생성자를 private 으로 두고 이 형식을 friend 로 둔다. */
    template <typename TName, typename TRegistry>
    struct DeclaredName<TName, TRegistry>::Access
    {
        [[nodiscard]] static constexpr TName make( uint64 id, const utf8* pString )
        {
            return TName{ id, pString };
        }
    };

    /**
     * @class DeclaredNameRegistry
     * @brief 이름 형식 @p TName 의 선언 표 하나입니다(전부 static, 어느 스레드에서 불러도 된다). 줄마다 부모 링크를 들고, 계층 없는 표는 늘 뿌리(부모 0)다.
     * @details 줄은 이름 풀이 들어 글자와 수명이 같다. 엔진을 다시 세우면 빈 표에서 다시 선언된다.
     * @tparam TName 표가 짓는 이름 형식입니다. 종류의 사실을 이 형식이 든다: `kTypeName`(표를 가르는 종류 이름)과 `kDeclaredIn`(어디에 선언하는지, 오류 로그에 싣는다). Core 는 위 층의 종류를 모른다.
     */
    template <typename TName>
    class DeclaredNameRegistry
    {
    public:
        /**
         * @brief 전체 이름 @p fullName 을 @p parent 아래로 선언합니다(빈 이름이면 뿌리). 같은 철자로 이미 있으면 그 이름이고 `_bAdded` 는 false 다(여러 팩의 표가 공용 뿌리를 함께 선언한다).
         * @details 더했는지는 표 잠금 안의 삽입 결과다. 잠금 밖에서 수 · 있음을 앞뒤로 묻는 판정은 다른 스레드의 선언과 겹치면 틀린다.
         * @param payload 줄에 함께 두는 값입니다(뜻은 표 종류가 정한다 — 플래그 표는 수명과 범위). 같은 이름을 다른 값으로 다시 선언하면 어느 쪽이 맞는지 모르므로 오류다.
         * @return 비었거나 빈 이름의 철자("None")면 `InvalidArgument`, 풀이 서지 않았으면 `Unsupported`, 같은 이름이 다른 철자(대소문자) · 다른 값으로 있거나 다른 이름과 해시가 부딪히면
         *         `AlreadyExists` 이고 표는 그대로입니다.
         */
        [[nodiscard]] static expected<typename TName::DeclareResult> declare( string_view fullName, TName parent = {}, uint32 payload = 0 )
        {
            Table* pTable = findTable();
            if ( pTable == nullptr )
                return unexpected( Error{ Error::Type::Unsupported, "the name pool is not up (names are declared after it starts)", fullName } );
            const hashed_string internedName{ fullName };
            // 이름 풀은 빈 글 · "None"(대소문자 무시)을 빈 이름으로 돌려준다. 그대로 담으면 철자 "" 로 저장되어 다음 같은 선언이 AlreadyExists 로 깨진다.
            if ( internedName.empty() )
                return unexpected( Error{ Error::Type::InvalidArgument, "the name is empty or the reserved empty name 'None'", fullName } );
            const uint64           id = hashName( fullName );
            const ScopedMemoryTag  poolMemoryTag{ HashedStringPool::kPoolMemoryTag };
            unique_lock<spin_lock> lock{ pTable->_mutex };
            const auto [it, bInserted] = pTable->_mapEntry.try_emplace( id, Entry{ internedName.c_str(), parent.getID(), payload } );
            // 철자가 다르면 어느 쪽이 맞는지 모르므로 오류이고, 이름이 다르면 해시가 부딪힌 것이다.
            if ( bInserted == false && string_view( it->second._pName ) != fullName )
            {
                const bool bSameName = StringUtil::equals( string_view( it->second._pName ), fullName, TextCase::IgnoreCase );
                return unexpected( Error{ Error::Type::AlreadyExists, bSameName ? "the name is already declared with another spelling" : "the name shares a hash with another declared name", fullName } );
            }
            if ( bInserted == false && it->second._payload != payload )
                return unexpected( Error{ Error::Type::AlreadyExists, "the name is already declared with another value", fullName } );
            return typename TName::DeclareResult{ TName::Access::make( id, it->second._pName ), bInserted };
        }

        /** @brief @p name 의 줄에 둔 값(`declare` 의 payload)입니다. 선언되지 않은 이름이면 비었습니다. */
        [[nodiscard]] static optional<uint32> findPayload( TName name )
        {
            const Table* pTable = findTable();
            if ( name.isValid() == false || pTable == nullptr )
                return nullopt;
            shared_lock<spin_lock> lock{ pTable->_mutex };
            const Entry*           pEntry = findLocked( *pTable, name.getID() );
            if ( pEntry == nullptr )
                return nullopt;
            return pEntry->_payload;
        }

        /** @brief 선언된 이름 @p name(전체 이름)입니다. 없으면 비었습니다. 사람이 친 글(에디터 칸 · 개발 명령)처럼 없을 수 있는 이름을 묻습니다. */
        [[nodiscard]] static optional<TName> find( string_view name ) { return findDeclared( name, nullptr ); }
        /** @brief @p name 이 선언된 이름이면 true 입니다(조건식의 이름 판정 `ConditionNameResolver::declared` 가 함수로 받는다). */
        [[nodiscard]] static bool isDeclared( string_view name ) { return find( name ).has_value(); }

        /**
         * @brief 데이터가 적은 이름 @p name 을 풉니다. 선언되지 않았으면 오류 로그(`DeclaredNameRegistry.Undeclared`, @p sourceName · 종류 · 이름)를 남기고 `NotFound` 입니다.
         * @details 읽는 쪽은 실패를 로드 실패로 올린다. 빈 이름으로 바꿔 읽기를 잇지 않는다 — 오타가 "없음" 으로 조용히 읽히는 길이 그것이다.
         */
        [[nodiscard]] static expected<TName> resolve( string_view name, string_view sourceName )
        {
            const optional<TName> declared = find( name );
            if ( declared.has_value() )
                return *declared;
            vector<TName> listDeclared;
            collectAll( listDeclared );
            ClosestName closest( name );
            for ( const TName& declaredName : listDeclared )
            {
                closest.consider( declaredName.getString() );
            }
            SW_LOG_ERROR_ID( "DeclaredNameRegistry.Undeclared", "%#: %# '%#' 는 선언되지 않았다 - %#에 더하거나 철자를 고친다%#", sourceName, TName::kTypeName, name, TName::kDeclaredIn,
                             closest.makeHint() );
            return unexpected( Error{ Error::Type::NotFound, "the name is not declared", name } );
        }

        /**
         * @brief 코드가 아는 이름 @p name(리터럴 상수)입니다. 풀이 쥔 값이 이 이름의 것이면 잠금 없이 돌려주고, 아니면(처음 · 풀이 비거나 선언이 빠진 뒤 · 칸을 다른 이름이 쥠) 표에서 찾아 칸에 쥔다.
         * @details 값을 함수 정적으로 쥐지 않고 풀 안에 쥐는 까닭: 풀을 다시 세우면 표와 글자가 새로 서므로 값의 수명이 표와 같아야 한다(`HashedStringPool::cacheNativeName`).
         *          칸은 해시 % 칸 수로 고르므로 다른 이름이 같은 칸(해시가 같아도)을 쥘 수 있어, 읽은 글자를 이름과 대조한다(해시 · 표 잠금이 없는 길이라 글자 대조 하나가 비용이다).
         */
        [[nodiscard]] static optional<TName> findNative( const HashedNameLiteral& name )
        {
            uint64      id    = 0;
            const utf8* pName = nullptr;
            if ( HashedStringPool::tryReadNativeName( kDomainKey, name._hash, id, pName ) && StringUtil::equals( string_view( pName ), string_view( name._pName ), TextCase::IgnoreCase ) )
                return TName::Access::make( id, pName );
            return findDeclared( name._pName, &name._hash );
        }

        /** @brief @p name 의 부모 사슬에 @p ancestor 가 있으면 true 입니다(자신은 보지 않는다). 판정은 표의 부모 링크로 한다. */
        [[nodiscard]] static bool hasAncestor( TName name, TName ancestor )
        {
            const Table* pTable = findTable();
            if ( ancestor.isValid() == false || pTable == nullptr )
                return false;
            shared_lock<spin_lock> lock{ pTable->_mutex };
            return hasAncestorLocked( *pTable, name.getID(), ancestor.getID() );
        }

        /**
         * @brief @p listName 가운데 @p ancestor 이거나 그 자손인 이름이 있으면 true 입니다. @p ancestor 가 빈 이름이면 false 입니다. 표 잠금은 한 번만 잡는다.
         * @details 이름마다 `hasAncestor` 를 부르면 목록 길이만큼 잠금을 잡는다(태그 집합의 계층 판정이 매 틱 그렇게 돌았다).
         */
        [[nodiscard]] static bool containsSelfOrDescendant( const vector<TName>& listName, TName ancestor )
        {
            if ( ancestor.isValid() == false )
                return false;
            for ( const TName& name : listName )
            {
                if ( name == ancestor )
                    return true;
            }
            const Table* pTable = findTable();
            if ( pTable == nullptr )
                return false;
            shared_lock<spin_lock> lock{ pTable->_mutex };
            for ( const TName& name : listName )
            {
                if ( hasAncestorLocked( *pTable, name.getID(), ancestor.getID() ) )
                    return true;
            }
            return false;
        }

        /** @brief @p name 의 부모입니다. 뿌리 · 빈 이름 · 선언되지 않은 이름이면 빈 이름입니다. */
        [[nodiscard]] static TName getParent( TName name )
        {
            const Table* pTable = findTable();
            if ( name.isValid() == false || pTable == nullptr )
                return TName{};
            shared_lock<spin_lock> lock{ pTable->_mutex };
            const Entry*           pEntry = findLocked( *pTable, name.getID() );
            if ( pEntry == nullptr || pEntry->_parentID == 0 )
                return TName{};
            const Entry* pParent = findLocked( *pTable, pEntry->_parentID );
            return pParent != nullptr ? TName::Access::make( pEntry->_parentID, pParent->_pName ) : TName{};
        }

        /** @brief 선언된 이름을 이름순(대소문자 무시)으로 @p outListName 에 채웁니다(먼저 비운다). 에디터의 이름 선택기가 읽는다. */
        static void collectAll( vector<TName>& outListName )
        {
            outListName.clear();
            const Table* pTable = findTable();
            if ( pTable == nullptr )
                return;
            {
                shared_lock<spin_lock> lock{ pTable->_mutex };
                outListName.reserve( pTable->_mapEntry.size() );
                for ( const auto& [id, entry] : pTable->_mapEntry )
                {
                    outListName.push_back( TName::Access::make( id, entry._pName ) );
                }
            }
            VectorUtil::sort( outListName, []( const TName& lhs, const TName& rhs )
            { return StringUtil::compare( lhs.getString(), rhs.getString(), TextCase::IgnoreCase ) < 0; } );
        }

        /** @brief @p name 의 선언을 뺍니다. 세션 중에 붙었다 떨어지는 팩(모드)만 쓴다(`DeclarationCatalogSubsystem::removeNames`). 선언되지 않았으면 `NotFound`, 아직 자식이 선언돼 있으면 `InvalidArgument` 이고 표는 그대로입니다. */
        [[nodiscard]] static expected<void> remove( TName name )
        {
            Table* pTable = findTable();
            if ( name.isValid() && pTable != nullptr )
            {
                unique_lock<spin_lock> lock{ pTable->_mutex };
                const auto             it = pTable->_mapEntry.find( name.getID() );
                if ( it != pTable->_mapEntry.end() )
                {
                    for ( const auto& [id, entry] : pTable->_mapEntry )
                    {
                        if ( entry._parentID == name.getID() )
                            return unexpected( Error{ Error::Type::InvalidArgument, "the name still has declared children (remove them first)", name.getString() } );
                    }
                    pTable->_mapEntry.erase( it );
                    HashedStringPool::clearNativeNames( kDomainKey ); // 뺀 이름을 든 칸이 남지 않게 한다(드문 길이라 칸을 모두 비운다)
                    return {};
                }
            }
            return unexpected( Error{ Error::Type::NotFound, "the name is not declared", name.isValid() ? name.getString() : "" } );
        }

    private:
        using Table = HashedStringPool::DeclaredNameTable;
        using Entry = HashedStringPool::DeclaredNameEntry;

        static constexpr uint32 kDomainKey = hashed_string::computeHash( TName::kTypeName ); ///< 이름 풀에서 이 종류의 표를 가르는 키

        /**
         * @brief 선언된 이름 @p name 입니다. @p pCacheHash 가 있으면 찾은 값을 그 해시의 칸에 쥔다(`findNative`).
         * @details 칸 쓰기를 표 공유 잠금 안에서 한다: `remove` 가 독점 잠금 안에서 칸을 비우므로, 뺀 이름을 든 칸이 비운 뒤에 쓰이는 길이 없다.
         */
        [[nodiscard]] static optional<TName> findDeclared( string_view name, const NameHash* pCacheHash )
        {
            const Table* pTable = findTable();
            if ( name.empty() || pTable == nullptr )
                return nullopt;
            const uint64           id = hashName( name );
            shared_lock<spin_lock> lock{ pTable->_mutex };
            const Entry*           pEntry = findLocked( *pTable, id );
            if ( pEntry == nullptr || StringUtil::equals( string_view( pEntry->_pName ), name, TextCase::IgnoreCase ) == false )
                return nullopt;
            if ( pCacheHash != nullptr )
                HashedStringPool::cacheNativeName( kDomainKey, *pCacheHash, id, pEntry->_pName );
            return TName::Access::make( id, pEntry->_pName );
        }

        /** @brief 이 종류의 표입니다. 이름 풀이 들고, 풀이 서지 않았으면 nullptr 이다. */
        static Table* findTable() { return HashedStringPool::findDeclaredNameTable( kDomainKey ); }

        /** @brief 이름의 id 입니다. 대소문자를 무시한다 — 이름 풀의 같음(`hashed_string`)과 같은 규칙이라 `Player` · `player` 는 한 이름이다. */
        static uint64 hashName( string_view name ) { return Hash::compute( name.data(), name.size(), TextCase::IgnoreCase ); }

        /** @brief 잠금을 든 채로 @p id 의 부모 사슬에 @p ancestorID 가 있는지 봅니다(자신은 보지 않는다). */
        static bool hasAncestorLocked( const Table& table, uint64 id, uint64 ancestorID ) SW_REQUIRES_SHARED_LOCK( table._mutex )
        {
            while ( id != 0 )
            {
                const Entry* pEntry = findLocked( table, id );
                if ( pEntry == nullptr )
                    return false;
                id = pEntry->_parentID;
                if ( id == ancestorID )
                    return true;
            }
            return false;
        }

        /** @brief 잠금을 든 채로 @p id 의 줄을 찾습니다. */
        static const Entry* findLocked( const Table& table, uint64 id ) SW_REQUIRES_SHARED_LOCK( table._mutex )
        {
            const auto it = table._mapEntry.find( id );
            return it != table._mapEntry.end() ? &it->second : nullptr;
        }
    };
} // namespace sw
