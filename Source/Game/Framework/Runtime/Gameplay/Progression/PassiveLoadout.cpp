#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/PassiveLoadout.h"

#include "Core/Algorithm/VectorUtil.h"

namespace sw
{
    const PassiveDef* PassiveRules::findPassive( const hashed_string& id ) const
    {
        for ( const PassiveDef& def : _listPassive )
        {
            if ( def._id == id )
                return &def;
        }
        return nullptr;
    }

    void PassiveLoadout::finishBattle( const PassiveRules& rules, const vector<hashed_string>& listWorn )
    {
        for ( const hashed_string& passiveID : listWorn )
        {
            const PassiveDef* pDef = rules.findPassive( passiveID );
            if ( pDef == nullptr )
                continue;
            int32& count = NamedCount::edit( _listBattle, passiveID );
            if ( count < pDef->_battlesToLearn )
                ++count;
        }
    }

    bool PassiveLoadout::isLearned( const PassiveRules& rules, const hashed_string& passiveID ) const
    {
        const PassiveDef* pDef = rules.findPassive( passiveID );
        return pDef != nullptr && NamedCount::get( _listBattle, passiveID ) >= pDef->_battlesToLearn;
    }

    bool PassiveLoadout::equip( const PassiveRules& rules, const hashed_string& passiveID )
    {
        const bool bCanEquip = isLearned( rules, passiveID ) && isEquipped( passiveID ) == false;
        if ( bCanEquip == false || computeUsedCost( rules ) + rules.findPassive( passiveID )->_cost > rules._budget )
            return false;
        _listEquipped.push_back( passiveID );
        return true;
    }

    void PassiveLoadout::unequip( const hashed_string& passiveID )
    {
        VectorUtil::removeIf( _listEquipped, [&passiveID]( const hashed_string& equipped )
        { return equipped == passiveID; } );
    }

    bool PassiveLoadout::isEquipped( const hashed_string& passiveID ) const
    {
        return VectorUtil::contains( _listEquipped, passiveID );
    }

    int32 PassiveLoadout::computeUsedCost( const PassiveRules& rules ) const
    {
        int32 cost = 0;
        for ( const hashed_string& passiveID : _listEquipped )
        {
            const PassiveDef* pDef = rules.findPassive( passiveID );
            cost += pDef != nullptr ? pDef->_cost : 0;
        }
        return cost;
    }
} // namespace sw
