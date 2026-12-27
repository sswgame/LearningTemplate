#include "pch.h"

#include "Engine/UI/Animation/UIAnimation.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    Duration UIAnimation::computeDuration() const
    {
        float32 endTime = 0.0f; // 키 · 이벤트 시각이 float 초다
        for ( const UIAnimationTrack& track : _tracks )
        {
            for ( const UIAnimationKey& key : track._keys )
            {
                endTime = MathUtil::max( endTime, key._time );
            }
        }
        for ( const UIAnimationEvent& event : _events )
        {
            endTime = MathUtil::max( endTime, event._time );
        }
        return Duration::fromSeconds( endTime );
    }
} // namespace sw
