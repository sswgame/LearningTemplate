#include "pch.h"

#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Gameplay/Behavior/ActionRegistry.h"

#include "Game/Framework/Runtime/Gameplay/Progression/ReputationCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLogComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief `reputation.add` 의 칸입니다(`reputation.add(sprout, -5)`). */
    REFLECT()
    struct ReputationAddActionParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Faction or NPC id" )
        hashed_string _faction{};
        PROPERTY( Required, Tooltip = "Amount to add; negative lowers" )
        int32 _amount{ 0 };
    };

    namespace
    {
        /** @brief 그 플레이어의 평판을 바꿉니다(퀘스트 실패 · 보상). 평판 칸이 없으면 실패다. */
        ActionResult runReputationAdd( ActionContext& context, const ReputationAddActionParams& params )
        {
            ReputationState* const pReputation = context._world.find<ReputationSlot>();
            if ( pReputation == nullptr )
                return ActionResult::Failed;
            (void)pReputation->changeValue( params._faction, params._amount );
            return ActionResult::Succeeded;
        }
    } // namespace

    SW_GAME_ACTION( ReputationAdd, "reputation.add", ReputationAddActionParams, &runReputationAdd );
} // namespace sw

#include "QuestGameActions.cpp.gen.inl"
