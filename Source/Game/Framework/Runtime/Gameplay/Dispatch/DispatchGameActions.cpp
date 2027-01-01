#include "pch.h"

#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Gameplay/Behavior/ActionRegistry.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Gameplay/Dispatch/DispatchComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief `dispatch.report` 의 칸입니다(`dispatch.report(Medic, 1)`). */
    REFLECT()
    struct DispatchReportActionParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Service id in the scene's dispatch catalog" )
        CatalogKey<DispatchServiceDef> _service{};
        PROPERTY( Min = 1, Tooltip = "How severe the incident is" )
        int32 _severity{ 1 };
    };

    namespace
    {
        /** @brief 대상(들어온 활성자)의 자리를 출동에 신고합니다. 서버(와 혼자 하는 게임)만 한다. 씬에 출동 관리자가 없거나 신고를 받지 않으면 실패다. */
        ActionResult runDispatchReport( ActionContext& context, const DispatchReportActionParams& params )
        {
            const GameObjectManager* const pManager = GameplayAuthorityInfo::findServerWorld( context );
            if ( pManager == nullptr )
                return ActionResult::Failed;
            const GameObject* const pTarget   = context._world.find<ActionTargetContextKey>();
            const SceneComponent*   pRoot     = pTarget != nullptr ? pTarget->getPrimarySceneComponent() : nullptr;
            DispatchComponent*      pDispatch = pManager->getComponentRegistry().findUniqueActive<DispatchComponent>();
            if ( pDispatch == nullptr || pRoot == nullptr )
            {
                SW_LOG_ERROR_ID( "DispatchActions.DispatchMissing", "dispatch.report: 씬에 DispatchComponent 가 하나 있어야 하고 대상에 자리가 있어야 한다('%#')", params._service.c_str() );
                return ActionResult::Failed;
            }
            return pDispatch->report( params._service.key(), pRoot->getWorldPosition(), params._severity ) ? ActionResult::Succeeded : ActionResult::Failed;
        }
    } // namespace

    SW_GAME_ACTION( DispatchReport, "dispatch.report", DispatchReportActionParams, &runDispatchReport );
} // namespace sw

#include "DispatchGameActions.cpp.gen.inl"
