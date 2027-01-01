#include "pch.h"

#include "Engine/World/Object/Component/BlendVolumeHistory.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Time/Duration.h"

namespace sw
{
    void BlendVolumeHistory::reset()
    {
        _listPrevious.clear();
        _listCurrent.clear();
    }

    void BlendVolumeHistory::beginFrame( float64 elapsedSeconds )
    {
        _deltaSeconds   = static_cast<float32>( elapsedSeconds - _elapsedSeconds );
        _elapsedSeconds = elapsedSeconds;
        _listPrevious.swap( _listCurrent );
        _listCurrent.clear();
    }

    float32 BlendVolumeHistory::advance( ComponentHandle volume, float32 target, Duration blendTime )
    {
        const Entry* const pPrevious = VectorUtil::findBy<&Entry::_volume>( _listPrevious, volume );
        const float32      blend     = blendTime.toSecondsFloat32();
        const bool         bAtOnce   = pPrevious == nullptr || blend <= 0.0f || _deltaSeconds <= 0.0f;
        const float32      weight    = bAtOnce ? target : MathUtil::moveToward( pPrevious->_weight, target, _deltaSeconds / blend );
        _listCurrent.push_back( Entry{ volume, weight } );
        return weight;
    }
} // namespace sw
