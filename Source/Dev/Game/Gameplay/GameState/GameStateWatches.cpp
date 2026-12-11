/**
 * @file GameStateWatches.cpp
 * @brief 플레이어 퀘스트 일지(`QuestLogComponent`)의 자동화 감시 값 `Quest.Status` 입니다. 씬의 열린 퀘스트 일지(하나 — 둘이면 `PlayerComponentUtil::findOpen` 이 오류로 멈춘다)를 읽습니다.
 * @details 대상(`target`)이 오브젝트가 아니라 퀘스트 id 라 반사 감시 값(대상은 오브젝트)으로 옮기지 않는다. 시계 · 플래그 · 지갑 감시 값은 `GameStateComponent` · `WalletComponent` 의
 *          `FUNCTION( Watch )` 이다. 시계를 감는 단계 `AdvanceGameTime` 은 영역을 넘는 단계라 `GameplayAutomationSteps.cpp` 에 있다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"

#include "Dev/Engine/Automation/AutomationWatchRegistry.h"

#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Runtime/Gameplay/GameState/PlayerComponentUtil.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLog.h"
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
            outValue.setEnum( pQuestLog->getQuestLog().getStatus( hashed_string( query._target ) ) );
            return true;
        }
    } // namespace

    SW_AUTOMATION_QUERY_WATCH( questStatus, "Quest.Status", "NotStarted, Active, Completed or Failed for quest id target in the active scene's player quest log", &tryGetQuestStatus, true,
                               false, Simulation );
} // namespace sw
