#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/ContentRule/ContentRuleDef.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    int32 ContentRuleDef::limitValue( int32 chosen, int32 allowedAge ) const
    {
        int32 value = MathUtil::clamp( chosen, _minValue, _maxValue );
        for ( const ContentAgeLimit& limit : _listAgeLimit )
        {
            if ( allowedAge < limit._belowAge )
                value = MathUtil::min( value, limit._maxValue );
        }
        return value;
    }

    int32 ContentRegionRating::computeAllowedAge( const vector<ContentRegionRating>& listRating, const hashed_string& region, int32 playerAge, int32 lockAge )
    {
        int32 regionAge = MathUtil::kMaxInt32;
        int32 lowestAge = MathUtil::kMaxInt32;
        for ( const ContentRegionRating& rating : listRating )
        {
            lowestAge = MathUtil::min( lowestAge, rating._age );
            if ( rating._region == region )
                regionAge = rating._age;
        }
        int32 allowed = regionAge != MathUtil::kMaxInt32 ? regionAge : lowestAge;
        if ( playerAge != kUnknownAge )
            allowed = MathUtil::min( allowed, playerAge );
        if ( lockAge != kUnknownAge )
            allowed = MathUtil::min( allowed, lockAge );
        return allowed;
    }
} // namespace sw
