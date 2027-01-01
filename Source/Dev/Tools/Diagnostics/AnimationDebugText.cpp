#include "pch.h"

#include "Dev/Tools/Diagnostics/AnimationDebugText.h"

#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Animation/Scene/AnimationDebugState.h"

namespace sw
{
    string AnimationDebugText::makeClipText( const AnimationDebugLayer& layer )
    {
        string text;
        for ( const AnimationDebugClip& clip : layer._listClip )
        {
            StringBuilder<>::appendFormatTo( text, "%#%# %#%%", text.empty() ? "" : " + ", clip._name.c_str(), MathUtil::roundToInt<int32>( clip._weight * constant::ratio::kPercent<float32> ) );
        }
        return text;
    }

    string AnimationDebugText::makeTransitionText( const AnimationDebugLayer& layer )
    {
        string text;
        if ( layer._to.empty() == false )
        {
            StringBuilder<>::appendFormatTo( text, "%# -> %# %#%% (%.2f s)", layer._from.c_str(), layer._to.c_str(), MathUtil::roundToInt<int32>( layer._blendAlpha * constant::ratio::kPercent<float32> ),
                                             static_cast<float64>( layer._fadeRemaining ) );
        }
        return text;
    }
} // namespace sw
