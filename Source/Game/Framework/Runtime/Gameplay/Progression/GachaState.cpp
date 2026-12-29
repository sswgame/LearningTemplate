#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/GachaState.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    float32 DrawBannerDef::computeChance( const hashed_string& id ) const
    {
        return DeterministicRandom32::computeWeightedChance(
            _listEntry, []( const DrawEntryDef& entry )
        { return entry._weight; },
            [&id]( const DrawEntryDef& entry )
        { return entry._id == id; } );
    }

    optional<hashed_string> GachaState::draw( const DrawBannerDef& banner )
    {
        const bool bPity = banner._pityCount > 0 && _sinceTop + 1 >= banner._pityCount;
        // 천장 차례에는 최고 등급만 가중치를 갖는다.
        const optional<int32> index = _random.pickWeightedIndex( banner._listEntry, [bPity]( const DrawEntryDef& entry )
        { return bPity && entry._bTopRarity == false ? 0 : entry._weight; } );
        if ( index.has_value() == false )
            return nullopt;
        const DrawEntryDef& entry = banner._listEntry[static_cast<size_t>( *index )];
        _sinceTop                 = entry._bTopRarity ? 0 : _sinceTop + 1;
        ++NamedCount::edit( _listOwned, entry._id );
        return entry._id;
    }

    int32 GachaState::getLimitBreakLevel( const DrawBannerDef& banner, const hashed_string& id ) const
    {
        return MathUtil::clamp( getOwnedCount( id ) - 1, 0, banner._maxLimitBreak );
    }

} // namespace sw
