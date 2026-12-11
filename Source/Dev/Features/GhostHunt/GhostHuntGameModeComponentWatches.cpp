/**
 * @file GhostHuntGameModeComponentWatches.cpp
 * @brief `GhostHuntGameModeComponent` 의 자동화 감시 값입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Horror/GhostHunt/Component/GhostHuntGameModeComponent.h"
#include "Game/Framework/Runtime/Base/GameData/DepletingValue.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemStackList.h"

namespace sw
{
    SW_AUTOMATION_GETTER_WATCH( ghostHuntResult, "GhostHunt.Result", "MatchResult name of the hunt", GhostHuntGameModeComponent, &GhostHuntGameModeComponent::getMatchResult, Simulation );
    SW_AUTOMATION_GETTER_WATCH( ghostHuntLitRooms, "GhostHunt.LitRooms", "Rooms whose light is on", GhostHuntGameModeComponent, &GhostHuntGameModeComponent::countLitRooms, Simulation );
    SW_AUTOMATION_GETTER_WATCH( ghostHuntRemaining, "GhostHunt.Remaining", "Ghosts left in the current room", GhostHuntGameModeComponent, &GhostHuntGameModeComponent::getRemainingGhosts, Simulation );
    SW_AUTOMATION_GETTER_WATCH( ghostHuntCoins, "GhostHunt.Coins", "Coins collected", GhostHuntGameModeComponent, &GhostHuntGameModeComponent::getCoins, Simulation );
    SW_AUTOMATION_GETTER_WATCH( ghostHuntKeys, "GhostHunt.Keys", "Keys in the bag", GhostHuntGameModeComponent, &GhostHuntGameModeComponent::getKeyCount, Simulation );
    SW_AUTOMATION_GETTER_WATCH( ghostHuntHealth, "GhostHunt.Health", "Player health", GhostHuntGameModeComponent, &GhostHuntGameModeComponent::getHealth, Simulation );
    SW_AUTOMATION_GETTER_WATCH( ghostHuntPlayerX, "GhostHunt.PlayerX", "Absolute X of the player (m)", GhostHuntGameModeComponent, &GhostHuntGameModeComponent::getPlayerX, Simulation );
    SW_AUTOMATION_GETTER_WATCH( ghostHuntPlayerZ, "GhostHunt.PlayerZ", "Absolute Z of the player (m)", GhostHuntGameModeComponent, &GhostHuntGameModeComponent::getPlayerZ, Simulation );
    SW_AUTOMATION_GETTER_WATCH( ghostHuntSucking, "GhostHunt.Sucking", "1 while a ghost is in the vacuum", GhostHuntGameModeComponent, &GhostHuntGameModeComponent::isSucking, Simulation );
} // namespace sw
