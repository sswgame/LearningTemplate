#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Gameplay/Behavior/ActionRegistry.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLogComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief `quest.start` 의 칸입니다(`quest.start(lost_ring)`). */
    REFLECT()
    struct QuestStartActionParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Quest id in the target player's quest catalog" )
        CatalogKey<QuestDef> _quest{};
        PROPERTY( Min = 1, Tooltip = "Player level the quest's level condition is checked against" )
        int32 _level{ 1 };
    };

    namespace
    {
        /**
         * @brief 대상 플레이어의 일지에 퀘스트를 넣습니다. 일지는 대상 자신이나 그 폰을 조종하는 오브젝트에 있다. 서버(와 혼자 하는 게임)만 한다.
         * @details 이미 받았거나 조건이 모자라면 실패다(볼륨은 발동한 것으로 치지 않아 나중에 다시 묻는다). 카탈로그에 없는 이름은 데이터 결함이라 오류도 남긴다.
         */
        ActionResult runQuestStart( ActionContext& context, const QuestStartActionParams& params )
        {
            const GameObjectManager* const pManager = GameplayAuthorityInfo::findServerWorld( context );
            if ( pManager == nullptr )
                return ActionResult::Failed;
            const GameObject* const pTarget = context._world.find<ActionTargetContextKey>(); // 월드를 찾았으니 대상이 있다
            QuestLogComponent*      pQuests = pTarget->getComponent<QuestLogComponent>();
            if ( pQuests == nullptr )
            {
                const GameObject* const pController = PawnComponent::findControllerObject( *pManager, *pTarget );
                pQuests                             = pController != nullptr ? pController->getComponent<QuestLogComponent>() : nullptr;
            }
            if ( pQuests == nullptr || pQuests->isOpen() == false )
                return ActionResult::Failed; // 일지가 없는 몸(짐승 · 상자)이 들어왔다
            const QuestStartResult result = pQuests->requireQuestLog().start( params._quest.key(), params._level );
            if ( result == QuestStartResult::UnknownQuest )
                SW_LOG_ERROR_ID( "QuestActions.UnknownQuest", "quest.start: 퀘스트 카탈로그에 '%#' 이 없습니다", params._quest.c_str() );
            return result == QuestStartResult::Ok ? ActionResult::Succeeded : ActionResult::Failed;
        }
    } // namespace

    SW_GAME_ACTION( QuestStart, "quest.start", QuestStartActionParams, &runQuestStart );
} // namespace sw

#include "QuestGameActions.cpp.gen.inl"
