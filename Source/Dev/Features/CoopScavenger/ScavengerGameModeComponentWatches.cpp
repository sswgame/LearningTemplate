/**
 * @file ScavengerGameModeComponentWatches.cpp
 * @brief `ScavengerGameModeComponent` 의 자동화 감시 값입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/Component/ScavengerGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"

namespace sw
{
    SW_AUTOMATION_GETTER_WATCH( scavengerResult, "Scavenger.Result", "MatchResult name of the expedition", ScavengerGameModeComponent, &ScavengerGameModeComponent::getMatchResult, Simulation );
    SW_AUTOMATION_GETTER_WATCH( scavengerPhase, "Scavenger.Phase", "ScavengerPhase name of the expedition", ScavengerGameModeComponent, &ScavengerGameModeComponent::getPhase, Simulation );
    SW_AUTOMATION_GETTER_WATCH( scavengerQuota, "Scavenger.Quota", "Quota of this cycle", ScavengerGameModeComponent, &ScavengerGameModeComponent::getQuota, Simulation );
    SW_AUTOMATION_GETTER_WATCH( scavengerFulfilled, "Scavenger.Fulfilled", "Credits sold towards the quota", ScavengerGameModeComponent, &ScavengerGameModeComponent::getFulfilled, Simulation );
    SW_AUTOMATION_GETTER_WATCH( scavengerDaysLeft, "Scavenger.DaysLeft", "Days before the deadline day", ScavengerGameModeComponent, &ScavengerGameModeComponent::getDaysLeft, Simulation );
    SW_AUTOMATION_GETTER_WATCH( scavengerShipValue, "Scavenger.ShipValue", "Value of the scrap on the ship", ScavengerGameModeComponent, &ScavengerGameModeComponent::getShipValue, Simulation );
    SW_AUTOMATION_GETTER_WATCH( scavengerCredits, "Scavenger.Credits", "Credits of the crew", ScavengerGameModeComponent, &ScavengerGameModeComponent::getCredits, Simulation );
    SW_AUTOMATION_GETTER_WATCH( scavengerGround, "Scavenger.GroundScrap", "Scrap left on the moon", ScavengerGameModeComponent, &ScavengerGameModeComponent::getGroundScrapCount, Simulation );
    SW_AUTOMATION_GETTER_WATCH( scavengerCarried, "Scavenger.Carried", "Scrap in the hands of the crew", ScavengerGameModeComponent, &ScavengerGameModeComponent::countCarried, Simulation );
    SW_AUTOMATION_GETTER_WATCH( scavengerThreats, "Scavenger.Threats", "Threats on the moon", ScavengerGameModeComponent, &ScavengerGameModeComponent::getThreatCount, Simulation );
    SW_AUTOMATION_GETTER_WATCH( scavengerPlayerInShip, "Scavenger.PlayerInShip", "1 while crew member 0 is in the ship", ScavengerGameModeComponent, &ScavengerGameModeComponent::isPlayerInShip, Simulation );
    SW_AUTOMATION_GETTER_WATCH( scavengerCanUnlock, "Scavenger.CanUnlock", "1 while the ship holds a lockpick", ScavengerGameModeComponent, &ScavengerGameModeComponent::canUnlockDoor, Simulation );
} // namespace sw
