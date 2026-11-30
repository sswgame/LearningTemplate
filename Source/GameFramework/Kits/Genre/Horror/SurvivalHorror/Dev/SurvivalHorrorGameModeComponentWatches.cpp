/**
 * @file SurvivalHorrorGameModeComponentWatches.cpp
 * @brief `SurvivalHorrorGameModeComponent` 의 자동화 감시 값입니다. `Dev/` 라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Foundation/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Automation/Watch/AutomationComponentWatch.h"
#include "Engine/Automation/Watch/AutomationWatchRegistry.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Serialization/Format/FormatDesc.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "GameFramework/Kits/Genre/Horror/SurvivalHorror/Component/SurvivalHorrorGameModeComponent.h"
#include "GameFramework/Runtime/Foundation/Minigame/MinigameStack.h"

namespace sw
{
    SW_AUTOMATION_GETTER_WATCH( survivalHorrorResult, "SurvivalHorror.Result", "MatchResult name of the game", SurvivalHorrorGameModeComponent, &SurvivalHorrorGameModeComponent::getMatchResult, Simulation );
    SW_AUTOMATION_GETTER_WATCH( survivalHorrorPlayerX, "SurvivalHorror.PlayerX", "Absolute X of the player (m)", SurvivalHorrorGameModeComponent, &SurvivalHorrorGameModeComponent::getPlayerX, Simulation );
    SW_AUTOMATION_GETTER_WATCH( survivalHorrorItems, "SurvivalHorror.Items", "Stacks in the bag", SurvivalHorrorGameModeComponent, &SurvivalHorrorGameModeComponent::getItemCount, Simulation );
    SW_AUTOMATION_GETTER_WATCH( survivalHorrorSanity, "SurvivalHorror.Sanity", "Sanity of the player", SurvivalHorrorGameModeComponent, &SurvivalHorrorGameModeComponent::getSanity, Simulation );
    SW_AUTOMATION_GETTER_WATCH( survivalHorrorHealth, "SurvivalHorror.Health", "Health of the player", SurvivalHorrorGameModeComponent, &SurvivalHorrorGameModeComponent::getHealth, Simulation );
    SW_AUTOMATION_GETTER_WATCH( survivalHorrorFlashlight, "SurvivalHorror.Flashlight", "1 while the flashlight is on", SurvivalHorrorGameModeComponent,
                                &SurvivalHorrorGameModeComponent::isFlashlightOn, Simulation );
    SW_AUTOMATION_GETTER_WATCH( survivalHorrorDark, "SurvivalHorror.Dark", "1 while the player is in a dark room", SurvivalHorrorGameModeComponent, &SurvivalHorrorGameModeComponent::isInDarkness, Simulation );
    SW_AUTOMATION_GETTER_WATCH( survivalHorrorFighting, "SurvivalHorror.Fighting", "1 during a fight", SurvivalHorrorGameModeComponent, &SurvivalHorrorGameModeComponent::isFighting, Simulation );
    SW_AUTOMATION_GETTER_WATCH( survivalHorrorMonsters, "SurvivalHorror.Monsters", "Monsters left", SurvivalHorrorGameModeComponent, &SurvivalHorrorGameModeComponent::countMonsters, Simulation );
} // namespace sw
