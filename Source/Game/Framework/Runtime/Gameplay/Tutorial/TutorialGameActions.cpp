#include "pch.h"

#include "Core/Base/Duration.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Behavior/ActionRegistry.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Subsystem/SceneNetLinkSubsystem.h"
#include "Engine/Presentation/IPlayerNotificationSink.h"
#include "Engine/UserSettings/UserSettingsSubsystem.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief `tutorial.hint` 의 칸입니다(`tutorial.hint(text="Press [action=Interact] to open")`). 글에 `=` · `,` 가 있으면 따옴표로 감싼다(`InstancedStructText::kQuote`).
     * @details 글은 현지화 키 또는 글 그대로이고 리치 텍스트 행동 태그 `[action=이름]` 은 지금 장치의 버튼 글리프가 된다. 언리얼 Lyra 의 튜토리얼 프롬프트 자리다.
     */
    REFLECT()
    struct TutorialHintActionParams
    {
        REFLECT_BODY();

        PROPERTY( Meta = "Localizable", Tooltip = "Hint text or localization key; [action=Name] shows the current input glyph" )
        string _text{};
        PROPERTY( Min = 0.5, Tooltip = "Seconds the hint stays on screen", Units = s )
        Duration _durationSeconds{ Duration::fromSeconds( 6 ) };
    };

    namespace
    {
        struct TutorialGameActionsInternal
        {
            static constexpr utf8 kShowTutorialsSetting[] = "gameplay.showTutorials";

            /**
             * @brief 대상 칸(들어온 활성자)의 월드 로컬 플레이어에게 힌트 알림(`IPlayerNotificationSink`, 종류 Hint)을 띄웁니다.
             * @details 판정 자리는 월드마다다(힌트는 그 월드 로컬 플레이어의 화면 일). 넷 월드에서는 이 월드의 로컬 플레이어가 조종하는 폰만 띄운다(언리얼 `IsLocallyControlled`).
             *          띄우지 않은 경우(빈 글 · 튜토리얼 끔 · 알림 창구 없음)는 실패라, 한 번 볼륨도 발동으로 치지 않는다(나중에 켜면 그때 보인다).
             *          설정이 없거나 타입이 다르면 `resolveKey` 가 오류로 알리고 띄우지 않는다(데이터 결함을 "켜짐" 으로 덮지 않는다).
             */
            static ActionResult runHint( ActionContext& context, const TutorialHintActionParams& params )
            {
                const GameObject* const pTarget = context._world.find<ActionTargetSlot>();
                if ( params._text.empty() || pTarget == nullptr )
                    return ActionResult::Failed;
                const PawnComponent*     pPawn     = pTarget->getComponent<PawnComponent>();
                const GameObjectManager* pManager  = pTarget->getManager();
                const bool               bNetBound = pPawn != nullptr && pManager != nullptr && pManager->getSubsystem<SceneNetLinkSubsystem>().isBound();
                if ( bNetBound && ControlSystem::isLocallyControlled( *pManager, *pPawn ) == false )
                    return ActionResult::Failed;
                const UserSettingsSubsystem* pSettings = game::findSubsystem<UserSettingsSubsystem>();
                if ( pSettings != nullptr )
                {
                    const auto showTutorialsKey = pSettings->resolveKey<bool>( hashed_string( kShowTutorialsSetting ) );
                    if ( showTutorialsKey.has_value() == false || pSettings->getBoolValue( *showTutorialsKey ) == false )
                        return ActionResult::Failed;
                }
                IPlayerNotificationSink* pNotifications = game::findSubsystem<IPlayerNotificationSink>();
                if ( pNotifications == nullptr )
                    return ActionResult::Failed; // 서버처럼 알림 화면이 없다
                pNotifications->postNotification( params._text, params._durationSeconds, PlayerNotificationKind::Hint );
                return ActionResult::Succeeded;
            }
        };
    } // namespace

    SW_GAME_ACTION( TutorialHint, "tutorial.hint", TutorialHintActionParams, &TutorialGameActionsInternal::runHint );
} // namespace sw

#include "TutorialGameActions.cpp.gen.inl"
