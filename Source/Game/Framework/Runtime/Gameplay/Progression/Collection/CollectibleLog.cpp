#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Collection/CollectibleLog.h"

#include "Core/Algorithm/VectorUtil.h"

namespace sw
{
    bool CollectibleLog::add( const hashed_string& id )
    {
        if ( id.empty() || contains( id ) )
            return false;
        _listFound.push_back( id );
        return true;
    }

    bool CollectibleLog::contains( const hashed_string& id ) const
    {
        return VectorUtil::contains( _listFound, id );
    }
} // namespace sw
