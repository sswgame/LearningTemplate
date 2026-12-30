#include "pch.h"

#include "Engine/Animation/Scene/AnimationDebugState.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

namespace sw
{
    void AnimationDebugLayer::addClip( const hashed_string& clipName, float32 weight )
    {
        for ( AnimationDebugClip& clip : _listClip )
        {
            if ( clip._name == clipName )
            {
                clip._weight += weight;
                return;
            }
        }
        _listClip.push_back( AnimationDebugClip{ clipName, weight } );
    }

    string AnimationDebugLayer::makeClipText() const
    {
        string text;
        for ( const AnimationDebugClip& clip : _listClip )
        {
            StringBuilder<>::appendFormatTo( text, "%#%# %#%%", text.empty() ? "" : " + ", clip._name.c_str(), MathUtil::roundToInt<int32>( clip._weight * constant::ratio::kPercent<float32> ) );
        }
        return text;
    }

    string AnimationDebugLayer::makeTransitionText() const
    {
        string text;
        if ( _to.empty() == false )
            StringBuilder<>::appendFormatTo( text, "%# -> %# %#%% (%.2f s)", _from.c_str(), _to.c_str(), MathUtil::roundToInt<int32>( _blendAlpha * constant::ratio::kPercent<float32> ), static_cast<float64>( _fadeRemaining ) );
        return text;
    }
} // namespace sw
