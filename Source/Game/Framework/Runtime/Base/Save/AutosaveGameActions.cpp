#include "pch.h"

#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Behavior/ActionRegistry.h"
#include "Engine/Object/GameObject/GameObject.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Save/AutosaveController.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Base/Trigger/TriggerComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief `save.autosave` 의 칸입니다(`save.autosave(Checkpoint, town_gate)`). */
    REFLECT()
    struct AutosaveActionParams
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Why it saves: Checkpoint, BeforeBoss, AreaChanged, Manual" )
        AutosaveTrigger _trigger{ AutosaveTrigger::Checkpoint };
        PROPERTY( Tooltip = "Checkpoint id, boss or area name written into the slot" )
        hashed_string _label{};
    };

    namespace
    {
        struct AutosaveGameActionsInternal
        {
            /**
             * @brief 게임 서비스 `AutosaveController` 에 까닭과 이름을 넘깁니다. 저장 자체는 관리자의 다음 `update` 가 한다(막기 · 최소 간격).
             * @details 서버(와 혼자 하는 게임)만 한다. 저장은 권위 있는 판 상태를 싣고 클라이언트 월드의 복제본을 저장하지 않는다(언리얼 `USaveGame` 은 서버 · 호스트가 쓴다).
             *          판정 자리는 동작이 스스로 본다(언리얼 GameplayAbility `NetExecutionPolicy` ServerOnly 자리). 월드는 대상 칸(들어온 활성자)으로 안다.
             *          관리자는 gamesettings 의 `<autosaveSettings>` 를 적은 게임에만 있고, 없으면 실패다(볼륨은 발동한 것으로 치지 않는다).
             */
            static ActionResult runAutosave( ActionContext& context, const AutosaveActionParams& params )
            {
                const GameObject* const        pTarget  = context._world.find<ActionTargetSlot>();
                const GameObjectManager* const pManager = pTarget != nullptr ? pTarget->getManager() : nullptr;
                if ( pManager == nullptr || GameplayAuthorityRule::hasAuthority( GameplayAuthority::Server, *pManager ) == false )
                    return ActionResult::Failed;
                AutosaveController* const pAutosave = game::findSubsystem<AutosaveController>();
                if ( pAutosave == nullptr )
                    return ActionResult::Failed;
                switch ( params._trigger )
                {
                    case AutosaveTrigger::Checkpoint:
                    {
                        pAutosave->reachCheckpoint( params._label );
                        break;
                    }
                    case AutosaveTrigger::BeforeBoss:
                    {
                        pAutosave->notifyBeforeBoss( params._label );
                        break;
                    }
                    case AutosaveTrigger::AreaChanged:
                    {
                        pAutosave->notifyAreaChanged( params._label );
                        break;
                    }
                    default:
                    {
                        pAutosave->requestSave( params._trigger, params._label );
                        break;
                    }
                }
                return ActionResult::Succeeded;
            }
        };
    } // namespace

    SW_GAME_ACTION( SaveAutosave, "save.autosave", AutosaveActionParams, &AutosaveGameActionsInternal::runAutosave );
} // namespace sw

#include "AutosaveGameActions.cpp.gen.inl"
