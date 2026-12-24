#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/ItemOptionDef.h"

#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    float32 ItemOptionDef::computeChance( const vector<ItemOptionDef>& listDef, const hashed_string& id )
    {
        int32 total = 0;
        int32 match = 0;
        for ( const ItemOptionDef& def : listDef )
        {
            total += def._weight;
            match += def._id == id ? def._weight : 0;
        }
        return total > 0 ? static_cast<float32>( match ) / static_cast<float32>( total ) : 0.0f;
    }

    void ItemOptionDef::reroll( const vector<ItemOptionDef>& listDef, int32 count, int32 lockedCount, DeterministicRandom32& random, vector<RolledOption>& inoutList )
    {
        const size_t kept = static_cast<size_t>( MathUtil::clamp( lockedCount, 0, static_cast<int32>( inoutList.size() ) ) );
        inoutList.resize( kept );
        while ( static_cast<int32>( inoutList.size() ) < count )
        {
            const optional<int32> index = random.pickWeightedIndex( listDef, [&inoutList]( const ItemOptionDef& def )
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
            const ItemOptionDef& def = listDef[static_cast<size_t>( *index )];
            inoutList.push_back( RolledOption{ def._id, random.nextInt( def._min, def._max ) } );
        }
    }
} // namespace sw
