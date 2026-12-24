#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/DrawHistory.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    float32 DrawBannerDef::computeChance( const hashed_string& id ) const
    {
        int32 total = 0;
        int32 match = 0;
        for ( const DrawEntryDef& entry : _listEntry )
        {
            total += entry._weight;
            match += entry._id == id ? entry._weight : 0;
        }
        return total > 0 ? static_cast<float32>( match ) / static_cast<float32>( total ) : 0.0f;
    }

    optional<hashed_string> DrawHistory::draw( const DrawBannerDef& banner )
    {
        const bool bPity = banner._pityCount > 0 && _sinceTop + 1 >= banner._pityCount;
        // 천장 차례에는 최고 등급만 가중치를 갖는다.
        const optional<int32> index = _random.pickWeightedIndex( banner._listEntry, [bPity]( const DrawEntryDef& entry )
        { return bPity && entry._bTop == false ? 0 : entry._weight; } );
        if ( index.has_value() == false )
            return nullopt;
        const DrawEntryDef& entry = banner._listEntry[static_cast<size_t>( *index )];
        _sinceTop                 = entry._bTop ? 0 : _sinceTop + 1;
        ++NamedCount::edit( _listOwned, entry._id );
        return entry._id;
    }

    int32 DrawHistory::getBreakthrough( const DrawBannerDef& banner, const hashed_string& id ) const
    {
        return MathUtil::clamp( getOwnedCount( id ) - 1, 0, banner._maxBreakthrough );
    }

} // namespace sw
