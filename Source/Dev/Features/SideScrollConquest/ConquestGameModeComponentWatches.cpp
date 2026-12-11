/**
 * @file ConquestGameModeComponentWatches.cpp
 * @brief `ConquestGameModeComponent` 의 자동화 감시 값입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Strategy/SideScrollConquest/Component/ConquestGameModeComponent.h"

namespace sw
{
    SW_AUTOMATION_GETTER_WATCH( conquestResult, "Conquest.Result", "MatchResult name of the conquest (Win when the enemy holds no site, Lose when the player holds none)", ConquestGameModeComponent,
                                &ConquestGameModeComponent::getMatchResult, Simulation );
    SW_AUTOMATION_GETTER_WATCH( conquestTerritory, "Conquest.Territory", "Sites the player owns", ConquestGameModeComponent, &ConquestGameModeComponent::getTerritory, Simulation );
    SW_AUTOMATION_GETTER_WATCH( conquestSquad, "Conquest.Squad", "Soldiers in the commander's squad", ConquestGameModeComponent, &ConquestGameModeComponent::getSquadSize, Simulation );
    SW_AUTOMATION_GETTER_WATCH( conquestCommanderX, "Conquest.CommanderX", "Commander X (m)", ConquestGameModeComponent, &ConquestGameModeComponent::getCommanderX, Simulation );
} // namespace sw
