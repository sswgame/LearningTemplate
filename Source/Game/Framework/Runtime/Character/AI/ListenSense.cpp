#include "pch.h"

#include "Game/Framework/Runtime/Character/AI/ListenSense.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    ListenSense::ListenSense()
        : _heldTime{ 0.0f }
        , _bFocused{ SW_FALSE }
    {
    }

    void ListenSense::update( const ListenRules& rules, GameSeconds deltaTime, bool bHeld, const float3& listener, const vector<ListenSource>& listSource,
                              vector<uint32>& outListID )
    {
        outListID.clear();
        _heldTime = bHeld ? _heldTime + deltaTime.count() : 0.0f;
        _bFocused = bHeld && _heldTime >= static_cast<float32>( rules._focusTime.toSeconds() ) ? SW_TRUE : SW_FALSE;
        if ( _bFocused == SW_FALSE )
            return;
        for ( const ListenSource& source : listSource )
        {
            const float32 reach = MathUtil::min( source._noiseRadius * rules._hearingScale, rules._maxRange );
            if ( reach > 0.0f && float3::getDistance( listener, source._position ) <= reach )
                outListID.push_back( source._id );
        }
    }
} // namespace sw
