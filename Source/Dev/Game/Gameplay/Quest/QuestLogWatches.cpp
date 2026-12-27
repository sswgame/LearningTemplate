/**
 * @file QuestLogWatches.cpp
 * @brief 플레이어 퀘스트 일지의 자동화 감시 값 `Quest.Status` · `Quest.Stage` 와 평판 감시 값 `Reputation.Value` 입니다. 씬의 열린 퀘스트 일지(하나 — 둘이면 `PlayerComponentUtil::findOpen` 이 오류로 멈춘다)를 읽습니다.
 * @details 대상(`target`)이 오브젝트가 아니라 퀘스트 id 라 반사 감시 값(대상은 오브젝트)으로 옮기지 않는다. 시계 · 플래그 · 지갑 감시 값은 `GameStateComponent` · `WalletComponent` 의
 *          `FUNCTION( Watch )` 이다. 시계를 감는 단계 `AdvanceGameTime` 은 영역을 넘는 단계라 `GameplayAutomationSteps.cpp` 에 있다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"

#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Runtime/Gameplay/GameState/PlayerComponentUtil.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLogComponent.h"

namespace sw
{
    namespace
    {
        /** @brief 감시 값 `Quest.Status` 입니다. 플레이어 퀘스트 일지에서 퀘스트 id `target` 의 상태(`NotStarted` · `Active` · `Completed` · `Failed`)입니다. */
        [[nodiscard]] bool tryGetQuestStatus( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
        {
            const QuestLogComponent* pQuestLog = PlayerComponentUtil::findOpen<QuestLogComponent>( query._pManager );
            if ( pQuestLog == nullptr )
            {
                outValue.setText( "the active scene has no single open QuestLogComponent" );
                return false;
            }
            outValue.setEnum( pQuestLog->requireQuestLog().getStatus( hashed_string( query._target ) ) );
            return true;
        }

        /** @brief 감시 값 `Quest.Stage` 입니다. 퀘스트 id `target` 이 지금(또는 마지막으로) 있는 단계 id 이고, 진행이 없으면 빈 글입니다. */
        [[nodiscard]] bool tryGetQuestStage( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
        {
            const QuestLogComponent* pQuestLog = PlayerComponentUtil::findOpen<QuestLogComponent>( query._pManager );
            if ( pQuestLog == nullptr )
            {
                outValue.setText( "the active scene has no single open QuestLogComponent" );
                return false;
            }
            const QuestProgress* pProgress = pQuestLog->requireQuestLog().findProgress( hashed_string( query._target ) );
            outValue.setText( pProgress != nullptr ? pProgress->_stageID.c_str() : "" );
            return true;
        }

        /** @brief 감시 값 `Reputation.Value` 입니다. 플레이어 평판에서 세력 id `target` 의 값입니다. */
        [[nodiscard]] bool tryGetReputationValue( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
        {
            const ReputationComponent* pReputation = PlayerComponentUtil::findOpen<ReputationComponent>( query._pManager );
            if ( pReputation == nullptr )
            {
                outValue.setText( "the active scene has no single open ReputationComponent" );
                return false;
            }
            outValue.setNumber( pReputation->requireReputation().getValue( hashed_string( query._target ) ) );
            return true;
        }
    } // namespace

    SW_AUTOMATION_QUERY_WATCH( questStatus, "Quest.Status", "NotStarted, Active, Completed or Failed for quest id target in the active scene's player quest log", &tryGetQuestStatus, true,
                               false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( questStage, "Quest.Stage", "current stage id of quest id target in the active scene's player quest log", &tryGetQuestStage, true, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( reputationValue, "Reputation.Value", "reputation value of faction id target in the active scene's player reputation", &tryGetReputationValue, true, false, Simulation );
} // namespace sw
