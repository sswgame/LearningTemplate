/**
 * @file OverworldGameModeComponentWatches.cpp
 * @brief `OverworldGameModeComponent` 의 자동화 감시 값입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Automation/AutomationComponentWatch.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"
#include "Engine/TileMap/TileMapComponent.h"

#include "Game/Framework/Kits/Feature/World/Overworld/Component/OverworldGameModeComponent.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Dialogue/DialogueRunnerComponent.h"

namespace sw
{
    SW_AUTOMATION_GETTER_WATCH( overworldHeroTileX, "Overworld.HeroTileX", "Tile column of the hero", OverworldGameModeComponent, &OverworldGameModeComponent::getHeroTileX, Simulation );
    SW_AUTOMATION_GETTER_WATCH( overworldHeroTileY, "Overworld.HeroTileY", "Tile row of the hero (rows grow down)", OverworldGameModeComponent, &OverworldGameModeComponent::getHeroTileY, Simulation );
    SW_AUTOMATION_GETTER_WATCH( overworldHeroWalking, "Overworld.HeroWalking", "1 while the hero walks between tiles (0 once it stands on a tile)", OverworldGameModeComponent, &OverworldGameModeComponent::isHeroWalking, Simulation );
    SW_AUTOMATION_GETTER_WATCH( overworldHeroFacing, "Overworld.HeroFacing", "FacingDirection name of the hero", OverworldGameModeComponent, &OverworldGameModeComponent::getHeroFacing, Simulation );
    SW_AUTOMATION_GETTER_WATCH( overworldTalking, "Overworld.Talking", "1 while a talk with a villager is open", OverworldGameModeComponent, &OverworldGameModeComponent::isTalking, Simulation );
    SW_AUTOMATION_GETTER_WATCH( overworldShownLines, "Overworld.ShownLines", "Dialogue lines shown this session", OverworldGameModeComponent, &OverworldGameModeComponent::getShownLineCount, Simulation );
    SW_AUTOMATION_GETTER_WATCH( overworldFinishedTalks, "Overworld.FinishedTalks", "Talks finished this session", OverworldGameModeComponent, &OverworldGameModeComponent::getFinishedTalkCount, Simulation );
} // namespace sw
