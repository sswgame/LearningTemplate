#include "pch.h"

#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Gameplay/Behavior/ActionRegistry.h"
#include "Engine/Gameplay/Sequencer/SequencePlayerComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief `sequence.play` 의 칸입니다(`sequence.play(GateDirector)`). */
    REFLECT()
    struct SequencePlayActionParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Name of the object that holds the sequence player" )
        hashed_string _director{};
    };

    namespace
    {
        /**
         * @brief 이름이 가리킨 오브젝트의 시퀀스를 틉니다. 재생 중이면 다시 틀지 않고 실패다.
         * @details 서버(와 혼자 하는 게임)만 한다. 관객마다 따로 트는 것과 클라이언트로 옮기는 것은 `SequenceTriggerComponent` 의 일이다.
         */
        ActionResult runSequencePlay( ActionContext& context, const SequencePlayActionParams& params )
        {
            GameObjectManager* const pManager = GameplayAuthorityInfo::findServerWorld( context );
            if ( pManager == nullptr )
                return ActionResult::Failed;
            const GameObject* const        pDirector = pManager->findGameObjectByName( params._director );
            SequencePlayerComponent* const pPlayer   = pDirector != nullptr ? pDirector->getComponent<SequencePlayerComponent>() : nullptr;
            if ( pPlayer == nullptr )
            {
                SW_LOG_ERROR_ID( "SequenceActions.NoPlayer", "sequence.play: 오브젝트 '%#' 이 없거나 시퀀스 플레이어가 없습니다", params._director.c_str() );
                return ActionResult::Failed;
            }
            if ( pPlayer->isPlaying() )
                return ActionResult::Failed;
            pPlayer->play();
            return pPlayer->isPlaying() ? ActionResult::Succeeded : ActionResult::Failed; // 틀지 못한 까닭은 플레이어가 남겼다
        }
    } // namespace

    SW_GAME_ACTION( SequencePlay, "sequence.play", SequencePlayActionParams, &runSequencePlay );
} // namespace sw

#include "SequenceGameActions.cpp.gen.inl"
