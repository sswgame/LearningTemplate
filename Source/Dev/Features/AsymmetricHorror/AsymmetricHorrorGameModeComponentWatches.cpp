/**
 * @file AsymmetricHorrorGameModeComponentWatches.cpp
 * @brief `AsymmetricHorrorGameModeComponent` 의 자동화 감시 값입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Horror/AsymmetricHorror/Component/AsymmetricHorrorGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"

namespace sw
{
    SW_AUTOMATION_GETTER_WATCH( asymmetricHorrorResult, "AsymmetricHorror.Result", "MatchResult name of the match for the survivors", AsymmetricHorrorGameModeComponent,
                                &AsymmetricHorrorGameModeComponent::getMatchResult, Simulation );
    SW_AUTOMATION_GETTER_WATCH( asymmetricHorrorGenerators, "AsymmetricHorror.Generators", "Generators repaired", AsymmetricHorrorGameModeComponent,
                                &AsymmetricHorrorGameModeComponent::getCompletedGenerators, Simulation );
    SW_AUTOMATION_GETTER_WATCH( asymmetricHorrorPowered, "AsymmetricHorror.GatesPowered", "1 when the exit gates have power", AsymmetricHorrorGameModeComponent,
                                &AsymmetricHorrorGameModeComponent::isEveryGatePowered, Simulation );
    SW_AUTOMATION_GETTER_WATCH( asymmetricHorrorOpenGates, "AsymmetricHorror.OpenGates", "Exit gates that stand open", AsymmetricHorrorGameModeComponent,
                                &AsymmetricHorrorGameModeComponent::countOpenGates, Simulation );
    SW_AUTOMATION_GETTER_WATCH( asymmetricHorrorEscaped, "AsymmetricHorror.Escaped", "Survivors who escaped", AsymmetricHorrorGameModeComponent, &AsymmetricHorrorGameModeComponent::countEscaped, Simulation );
    SW_AUTOMATION_GETTER_WATCH( asymmetricHorrorSacrificed, "AsymmetricHorror.Sacrificed", "Survivors who were sacrificed", AsymmetricHorrorGameModeComponent,
                                &AsymmetricHorrorGameModeComponent::countSacrificed, Simulation );
    SW_AUTOMATION_GETTER_WATCH( asymmetricHorrorPlayerX, "AsymmetricHorror.PlayerX", "Absolute X of survivor 0 (m)", AsymmetricHorrorGameModeComponent, &AsymmetricHorrorGameModeComponent::getPlayerX, Simulation );
    SW_AUTOMATION_GETTER_WATCH( asymmetricHorrorActivity, "AsymmetricHorror.PlayerActivity", "SurvivorActivity name of what the first survivor does",
                                AsymmetricHorrorGameModeComponent, &AsymmetricHorrorGameModeComponent::getPlayerActivity, Simulation );
} // namespace sw
