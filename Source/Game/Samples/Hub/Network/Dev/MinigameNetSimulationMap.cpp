#include "pch.h"

#include "Game/Samples/Hub/Network/Dev/MinigameNetSimulationMap.h"

#include "Dev/Tools/Network/Session/Interface/NetSimulationHarness.h"

#include "Engine/System/Config/GameConfig.h"

#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameDef.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    bool MinigameNetSimulationMap::instantiate( NetSimulationWorld& world, string_view minigame )
    {
        GamePack packConfig{};
        packConfig._packRoot = GameInstanceSubsystem::getSubsystem<const GameConfig>()._packRoot;
        MinigameDef definition{};
        if ( MinigameSubsystem::loadDefinitionFile( packConfig, minigame, definition ) == false )
            return false; // 이유는 읽기가 남겼다
        return world.instantiateScene( definition._map.get() );
    }
} // namespace sw
