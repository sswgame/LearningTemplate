#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyProtocol.h"

namespace sw
{
    const OnlineProtocolEntry EconomyProtocol::kOnlineEntry{ "Economy", EconomyProtocol::Table{} };

    optional<string> EconomyProtocol::makeReceiptScope( string_view storeName )
    {
        // 스토어 이름은 `[0-9a-z_]` 다. 범위 규칙(`[0-9a-z_.]`)이 받는 '.' 은 여기서 막는다
        if ( storeName.empty() || storeName.find( '.' ) != string_view::npos )
            return nullopt;
        string scope{ kReceiptScopePrefix };
        scope.append( storeName );
        if ( LedgerJournalKey::isValidScope( scope ) == false )
            return nullopt;
        return scope;
    }

    bool EconomyProtocol::isValidStoreName( string_view storeName )
    {
        return makeReceiptScope( storeName ).has_value();
    }
} // namespace sw
