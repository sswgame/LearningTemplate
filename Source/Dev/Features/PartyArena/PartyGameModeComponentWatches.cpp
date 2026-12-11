/**
 * @file PartyGameModeComponentWatches.cpp
 * @brief `PartyGameModeComponent` 의 자동화 감시 값입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Casual/PartyArena/Component/PartyGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Casual/PartyArena/TrampolineArena.h"
#include "Game/Framework/Runtime/Base/Random/GameRandom.h"

namespace sw
{
    SW_AUTOMATION_GETTER_WATCH( partyArenaPhase, "PartyArena.Phase", "PartyGamePhase name of the party game", PartyGameModeComponent, &PartyGameModeComponent::getPhase, Simulation );
    SW_AUTOMATION_GETTER_WATCH( partyArenaRound, "PartyArena.Round", "Round number (0 = first)", PartyGameModeComponent, &PartyGameModeComponent::getRound, Simulation );
    SW_AUTOMATION_GETTER_WATCH( partyArenaTotal, "PartyArena.PlayerTotal", "Placement points of the local player", PartyGameModeComponent, &PartyGameModeComponent::getPlayerTotal, Simulation );
    SW_AUTOMATION_GETTER_WATCH( partyArenaRingOuts, "PartyArena.PlayerRingOuts", "Times the local player fell off the arena", PartyGameModeComponent, &PartyGameModeComponent::getPlayerRingOutCount, Simulation );
} // namespace sw
