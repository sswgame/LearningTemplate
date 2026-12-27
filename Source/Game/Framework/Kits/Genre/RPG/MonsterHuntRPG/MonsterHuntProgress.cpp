#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/MonsterHuntRPG/MonsterHuntProgress.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    void MonsterHuntProgress::serializeState( StateIO& io )
    {
        io.header( kStateFormat );
        io.reflected( *this );
        io.end();
    }
} // namespace sw
