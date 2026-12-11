/**
 * @file MonsterHuntGameModeComponentWatches.cpp
 * @brief `MonsterHuntGameModeComponent` 의 자동화 감시 값입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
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

#include "Game/Framework/Kits/Genre/RPG/MonsterHuntRPG/Component/MonsterHuntGameModeComponent.h"
#include "Game/Framework/Runtime/Base/GameData/DepletingValue.h"
#include "Game/Framework/Runtime/Base/GameData/StatBlock.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"
#include "Game/Framework/Runtime/World/Query/WalkSweep.h"

namespace sw
{
    SW_AUTOMATION_GETTER_WATCH( monsterHuntPhase, "MonsterHunt.Phase", "MonsterHuntPhase name of the monster hunt", MonsterHuntGameModeComponent,
                                &MonsterHuntGameModeComponent::getPhase, Simulation );
    SW_AUTOMATION_GETTER_WATCH( monsterHuntResult, "MonsterHunt.Result", "MatchResult name of the monster hunt", MonsterHuntGameModeComponent,
                                &MonsterHuntGameModeComponent::getMatchResult, Simulation );
    SW_AUTOMATION_GETTER_WATCH( monsterHuntReward, "MonsterHunt.Reward", "Current offer, or the settled reward once the haggling closed", MonsterHuntGameModeComponent, &MonsterHuntGameModeComponent::getReward, Simulation );
    SW_AUTOMATION_GETTER_WATCH( monsterHuntClues, "MonsterHunt.FoundClues", "Clues investigated", MonsterHuntGameModeComponent, &MonsterHuntGameModeComponent::getFoundClueCount, Simulation );
    SW_AUTOMATION_GETTER_WATCH( monsterHuntKnowledge, "MonsterHunt.Knowledge", "Bestiary knowledge level of the hunted monster", MonsterHuntGameModeComponent, &MonsterHuntGameModeComponent::getKnowledge, Simulation );
    SW_AUTOMATION_GETTER_WATCH( monsterHuntPlayerHP, "MonsterHunt.PlayerHP", "HP of the hunter", MonsterHuntGameModeComponent, &MonsterHuntGameModeComponent::getPlayerHP, Simulation );
    SW_AUTOMATION_GETTER_WATCH( monsterHuntMonsterHP, "MonsterHunt.MonsterHP", "HP of the monster", MonsterHuntGameModeComponent, &MonsterHuntGameModeComponent::getMonsterHP, Simulation );
    SW_AUTOMATION_GETTER_WATCH( monsterHuntOilHits, "MonsterHunt.OilHits", "Hits left on the blade oil", MonsterHuntGameModeComponent, &MonsterHuntGameModeComponent::getOilHits, Simulation );
    SW_AUTOMATION_GETTER_WATCH( monsterHuntToxicity, "MonsterHunt.Toxicity", "Potion toxicity", MonsterHuntGameModeComponent, &MonsterHuntGameModeComponent::getToxicity, Simulation );
    SW_AUTOMATION_GETTER_WATCH( monsterHuntAttackReady, "MonsterHunt.AttackReady", "1 when the attack cooldown is over", MonsterHuntGameModeComponent, &MonsterHuntGameModeComponent::getAttackReady, Simulation );
    SW_AUTOMATION_GETTER_WATCH( monsterHuntInReach, "MonsterHunt.MonsterInReach", "1 when the monster is within the attack reach", MonsterHuntGameModeComponent,
                                &MonsterHuntGameModeComponent::getMonsterInReach, Simulation );
    SW_AUTOMATION_GETTER_WATCH( monsterHuntQuest, "MonsterHunt.QuestDone", "1 when the quest of the contract is completed", MonsterHuntGameModeComponent, &MonsterHuntGameModeComponent::getQuestDone, Simulation );
    SW_AUTOMATION_GETTER_WATCH( monsterHuntSkills, "MonsterHunt.LearnedSkills", "Skill ranks learned in this hunt", MonsterHuntGameModeComponent, &MonsterHuntGameModeComponent::getLearnedSkillCount, Simulation );
    SW_AUTOMATION_GETTER_WATCH( monsterHuntIntensity, "MonsterHunt.SignIntensity", "Sign intensity (percent) from skills and mutagens", MonsterHuntGameModeComponent,
                                &MonsterHuntGameModeComponent::getSignIntensity, Simulation );
    SW_AUTOMATION_GETTER_WATCH( monsterHuntPlayerX, "MonsterHunt.PlayerX", "Absolute ground-plane X (m) of the hunter", MonsterHuntGameModeComponent, &MonsterHuntGameModeComponent::getPlayerX, Simulation );
} // namespace sw
