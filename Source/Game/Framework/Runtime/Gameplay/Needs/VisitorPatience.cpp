#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Needs/VisitorPatience.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    bool VisitorPatience::advance( float32 elapsed, float32 patience )
    {
        _waited += elapsed;
        return _waited > patience;
    }

    float32 VisitorPatience::computeWaitRatio( float32 patience ) const
    {
        return MathUtil::saturate( _waited / MathUtil::max( 1.0f, patience ) );
    }
} // namespace sw
