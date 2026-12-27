#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/NPCGuild.h"

#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"

namespace sw
{
    NPCGuild::NPCGuild( const NPCGuildRules& rules )
        : _rules{ rules }
        , _reputation{ 0 }
        , _bMember{ SW_FALSE }
    {
    }

    NPCGuildResult NPCGuild::join( Wallet& wallet )
    {
        if ( isMember() )
            return NPCGuildResult::AlreadyMember;
        if ( wallet.trySpend( _rules._currency, _rules._joinFee ) == false )
            return NPCGuildResult::NotEnoughMoney;
        _bMember = SW_TRUE;
        return NPCGuildResult::Ok;
    }

    NPCGuildResult NPCGuild::turnIn( Inventory& bag, Wallet& wallet )
    {
        if ( isMember() == false )
            return NPCGuildResult::NotMember;
        vector<InventorySlot> listTaken;
        if ( bag.takeItem( _rules._commissionItem, _rules._commissionCount, listTaken ) == false )
            return NPCGuildResult::MissingItem;
        const int32 cap = _rules._maxRank * MathUtil::max( 1, _rules._rankStep ); // 최고 등급 위의 평판은 쌓지 않는다
        _reputation     = MathUtil::min( cap, _reputation + _rules._commissionReputation );
        if ( _rules._commissionReward > 0 )
            (void)wallet.add( _rules._currency, _rules._commissionReward ); // 넘침은 지갑이 알린다
        return NPCGuildResult::Ok;
    }

    int32 NPCGuild::getRank() const
    {
        return MathUtil::min( _rules._maxRank, _reputation / MathUtil::max( 1, _rules._rankStep ) );
    }

    void NPCGuild::serializeState( StateIO& io )
    {
        io.header( kStateFormat );
        io.value( _bMember );
        io.value( _reputation );
        (void)io.validate( 0 <= _reputation );
    }
} // namespace sw
