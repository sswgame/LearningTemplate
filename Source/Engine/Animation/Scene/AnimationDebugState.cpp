#include "pch.h"

#include "Engine/Animation/Scene/AnimationDebugState.h"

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
} // namespace sw
