#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/ClassicJRPG/JRPGStoryProgress.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    void JRPGStoryProgress::serializeState( StateIO& io )
    {
        io.header( kStateFormat );
        io.reflected( *this );
        io.end();
    }
} // namespace sw
