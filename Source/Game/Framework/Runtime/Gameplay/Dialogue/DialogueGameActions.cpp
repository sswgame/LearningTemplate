#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Gameplay/Behavior/ActionRegistry.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Gameplay/Dialogue/DialogueRunnerComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief `dialogue.start` 의 칸입니다(`dialogue.start(Elder)`). */
    REFLECT()
    struct DialogueStartActionParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Name of the object that holds the dialogue runner" )
        hashed_string _speaker{};
        PROPERTY( Tooltip = "Graph node to start from (0: the start node)" )
        uint32 _node{ 0 };
    };

    namespace
    {
        /** @brief 이름이 가리킨 오브젝트의 대화를 대상(들어온 활성자)을 듣는 쪽으로 엽니다. 이미 말하는 중이면 끊지 않고 실패다. 서버(와 혼자 하는 게임)만 한다. */
        ActionResult runDialogueStart( ActionContext& context, const DialogueStartActionParams& params )
        {
            GameObjectManager* const pManager = GameConditions::findServerWorld( context );
            if ( pManager == nullptr )
                return ActionResult::Failed;
            const GameObject* const        pSpeaker = pManager->findGameObjectByName( params._speaker );
            DialogueRunnerComponent* const pRunner  = pSpeaker != nullptr ? pSpeaker->getComponent<DialogueRunnerComponent>() : nullptr;
            if ( pRunner == nullptr )
            {
                SW_LOG_ERROR_ID( "DialogueActions.NoRunner", "dialogue.start: 오브젝트 '%#' 이 없거나 대화 러너가 없습니다", params._speaker.c_str() );
                return ActionResult::Failed;
            }
            const DialogueRunnerState state = pRunner->getState();
            if ( state == DialogueRunnerState::ShowingDialogue || state == DialogueRunnerState::WaitingForChoice )
                return ActionResult::Failed;
            pRunner->setListener( context._world.find<ActionTargetContextKey>()->getHandle() ); // 월드를 찾았으니 대상이 있다
            return pRunner->startDialogue( params._node ) ? ActionResult::Succeeded : ActionResult::Failed;
        }
    } // namespace

    SW_GAME_ACTION( DialogueStart, "dialogue.start", DialogueStartActionParams, &runDialogueStart );
} // namespace sw

#include "DialogueGameActions.cpp.gen.inl"
