#include "pch.h"

#include "Game/Framework/Runtime/Online/Ledger/Server/LedgerItemInstance.h"

#include "Game/Framework/Runtime/Online/Ledger/LedgerTypes.h"

namespace sw
{
    bool LedgerItemInstance::isValidAmount( string_view assetID, int64 amount )
    {
        const optional<LedgerAssetID> parsed = LedgerAssetID::tryParse( assetID );
        if ( parsed.has_value() && parsed->getKind() == LedgerAssetKind::ItemInstance )
            return amount == 1;
        return 1 <= amount && amount <= LedgerConstant::kMaxAmount;
    }
} // namespace sw
