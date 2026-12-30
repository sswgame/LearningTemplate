#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyProtocol.h"

namespace sw
{
    const OnlineProtocolEntry EconomyProtocol::kOnlineEntry{ "Economy", EconomyProtocol::Table{} };

    optional<string> EconomyProtocol::makeJournalScope( const EconomyJournalScope& scope, string_view storeName )
    {
        // 스토어 이름은 `[0-9a-z_]` 다. 범위 규칙(`[0-9a-z_.]`)이 받는 '.' 은 여기서 막는다
        const bool bPlainStoreName = storeName.empty() == false && storeName.find( '.' ) == string_view::npos;
        if ( bPlainStoreName == false )
            return nullopt;
        string text{ scope._arrPrefix };
        text.append( storeName );
        if ( LedgerJournalKey::isValidScope( text ) == false )
            return nullopt;
        return text;
    }

    bool EconomyProtocol::isValidStoreName( string_view storeName )
    {
        for ( const EconomyJournalScope& scope : StructRows<EconomyJournalScopes, EconomyJournalScope>::view( kEconomyJournalScopes ) )
        {
            if ( makeJournalScope( scope, storeName ).has_value() == false )
                return false;
        }
        return true;
    }
} // namespace sw
