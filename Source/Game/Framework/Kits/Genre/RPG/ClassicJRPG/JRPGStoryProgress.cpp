#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/ClassicJRPG/JRPGStoryProgress.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    PassiveLoadout& JRPGStoryProgress::editLoadout( const hashed_string& memberID )
    {
        return VectorUtil::getOrCreateBy<&JRPGPassiveMastery::_memberID>( _listMastery, memberID )._loadout;
    }

    void JRPGStoryProgress::serializeState( StateIO& io )
    {
        io.header( kStateFormat );
        io.reflected( *this );
        io.end();
    }
} // namespace sw
