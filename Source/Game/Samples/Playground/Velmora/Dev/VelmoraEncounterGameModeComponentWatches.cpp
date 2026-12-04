/**
 * @file VelmoraEncounterGameModeComponentWatches.cpp
 * @brief `VelmoraEncounterGameModeComponent` 의 자동화 감시 값입니다. `Dev/` 라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Log/Logger.h"

#include "Dev/Engine/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureRegionCatalog.h"
#include "Game/Framework/Kits/Genre/Action/ActionAdventure/Component/AdventureGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Action/ActionCombat/MonsterCatalog.h"
#include "Game/Framework/Runtime/Foundation/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/GameState/PlayerComponentUtil.h"
#include "Game/Samples/Playground/Velmora/VelmoraEncounterGameModeComponent.h"

namespace sw
{
    SW_AUTOMATION_GETTER_WATCH( velmoraPhase, "Velmora.Phase", "VelmoraPhase name of the region fight", VelmoraEncounterGameModeComponent,
                                &VelmoraEncounterGameModeComponent::getPhase, Simulation );
    SW_AUTOMATION_GETTER_WATCH( velmoraAlive, "Velmora.Alive", "Living enemies in the Velmora region fight", VelmoraEncounterGameModeComponent,
                                &VelmoraEncounterGameModeComponent::getAliveEnemyCount, Simulation );
    SW_AUTOMATION_GETTER_WATCH( velmoraAttackReady, "Velmora.AttackReady", "1 once the Velmora player's attack cooldown has run out (the next attack press lands)",
                                VelmoraEncounterGameModeComponent, &VelmoraEncounterGameModeComponent::isAttackReady, Simulation );
} // namespace sw
