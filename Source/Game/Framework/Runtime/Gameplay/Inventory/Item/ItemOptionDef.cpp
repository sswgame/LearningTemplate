#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemOptionDef.h"

#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    float32 ItemOptionDef::computeChance( const vector<ItemOptionDef>& defs, const hashed_string& id )
    {
        return DeterministicRandom32::computeWeightedChance(
            defs, []( const ItemOptionDef& def )
        { return def._weight; },
            [&id]( const ItemOptionDef& def )
        { return def._id == id; } );
    }

    void ItemOptionDef::reroll( const vector<ItemOptionDef>& defs, int32 count, int32 lockedCount, DeterministicRandom32& random, vector<RolledOption>& inoutList )
    {
        const size_t kept = static_cast<size_t>( MathUtil::clamp( lockedCount, 0, static_cast<int32>( inoutList.size() ) ) );
        inoutList.resize( kept );
        while ( static_cast<int32>( inoutList.size() ) < count )
        {
            const optional<int32> index = random.pickWeightedIndex( defs, [&inoutList]( const ItemOptionDef& def )
            {
                for ( const RolledOption& option : inoutList )
                {
                    if ( option._id == def._id )
                        return 0;
                }
                return def._weight;
            } );
            if ( index.has_value() == false )
                return; // 남은 옵션이 없다
            const ItemOptionDef& def = defs[static_cast<size_t>( *index )];
            inoutList.push_back( RolledOption{ def._id, random.nextInt( def._min, def._max ) } );
        }
    }
} // namespace sw
