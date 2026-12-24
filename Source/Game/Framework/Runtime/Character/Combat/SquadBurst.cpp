#include "pch.h"

#include "Game/Framework/Runtime/Character/Combat/SquadBurst.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Duration.h"
#include "Core/Math/MathUtil.h"

#include "Game/Framework/Runtime/Base/GameData/DepletingValue.h"

namespace sw
{
    void SquadCover::takeDamage( int32 damage )
    {
        if ( damage <= 0 )
            return;
        const bool bCovered = _bFiring == false && _coverHP > 0;
        DepletingValue::take( bCovered ? _coverHP : _memberHP, damage );
    }

    bool SquadBurst::tryBurst( int32 stage, Duration fullBurstDuration )
    {
        if ( isFullBurst() || stage != _stage + 1 )
            return false;
        _stage = stage;
        if ( stage == kStageCount )
            _fullBurst.start( fullBurstDuration );
        return true;
    }

    void SquadBurst::update( GameSeconds frameTime )
    {
        if ( _fullBurst.update( frameTime ) )
            _stage = 0;
    }

    int32 SquadBurst::computeSyncedLevel( const vector<int32>& listLevel, int32 ownLevel, int32 topCount )
    {
        if ( topCount <= 0 || static_cast<int32>( listLevel.size() ) < topCount )
            return ownLevel;
        vector<int32> listSorted = listLevel;
        VectorUtil::sort( listSorted );
        return MathUtil::max( ownLevel, listSorted[listSorted.size() - static_cast<size_t>( topCount )] );
    }

    float32 SquadBurst::computeFormationBonus( const vector<hashed_string>& listTag )
    {
        int32 best = 0;
        for ( const hashed_string& tag : listTag )
        {
            int32 count = 0;
            for ( const hashed_string& other : listTag )
            {
                count += other == tag ? 1 : 0;
            }
            best = MathUtil::max( best, count );
        }
        if ( best < kFormationMinCount )
            return kNoFormationBonus;
        return best == static_cast<int32>( listTag.size() ) ? kFullFormationBonus : kPartialFormationBonus;
    }
} // namespace sw
