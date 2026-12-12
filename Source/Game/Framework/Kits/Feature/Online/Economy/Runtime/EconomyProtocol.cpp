#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyProtocol.h"

#include "Core/Container/EnumArray.h"

namespace sw
{
    namespace
    {
        struct EconomyProtocolInternal
        {
            // 저장된 분개 키의 글 꼴이다. 더 긴 접두를 더하면 `kLongestScopePrefixSize`(스토어 이름 상한의 셈)를 함께 올린다.
            static constexpr EnumArray<EconomyJournalScope, string_view> kArrScopePrefix = makeKeyedEnumTable<EconomyJournalScope, string_view>( {
                { EconomyJournalScope::Receipt,     "rcpt."},
                {  EconomyJournalScope::Refund,   "refund."},
                {EconomyJournalScope::Withdraw, "withdraw."},
            } );

            static constexpr bool isLongestPrefixCounted()
            {
                for ( const string_view prefix : kArrScopePrefix )
                {
                    if ( prefix.size() > static_cast<size_t>( EconomyProtocol::kLongestScopePrefixSize ) )
                        return false;
                }
                return true;
            }
        };
        static_assert( EconomyProtocolInternal::isLongestPrefixCounted(), "스토어 이름 상한(kMaxStoreNameSize)은 가장 긴 범위 접두로 셈한다. 더 긴 접두를 더하면 kLongestScopePrefixSize 를 올린다" );
    } // namespace
} // namespace sw

namespace sw
{
    const OnlineProtocolEntry EconomyProtocol::kOnlineEntry{ "Economy", EconomyProtocol::Table{} };

    optional<string> EconomyProtocol::makeJournalScope( EconomyJournalScope scope, string_view storeName )
    {
        // 스토어 이름은 `[0-9a-z_]` 다. 범위 규칙(`[0-9a-z_.]`)이 받는 '.' 은 여기서 막는다
        const bool bPlainStoreName = storeName.empty() == false && storeName.find( '.' ) == string_view::npos;
        if ( scope == EconomyJournalScope::Count || bPlainStoreName == false )
            return nullopt;
        string text{ EconomyProtocolInternal::kArrScopePrefix[scope] };
        text.append( storeName );
        if ( LedgerJournalKey::isValidScope( text ) == false )
            return nullopt;
        return text;
    }

    bool EconomyProtocol::isValidStoreName( string_view storeName )
    {
        for ( const EconomyJournalScope scope : EnumRange<EconomyJournalScope>{} )
        {
            if ( makeJournalScope( scope, storeName ).has_value() == false )
                return false;
        }
        return true;
    }
} // namespace sw
