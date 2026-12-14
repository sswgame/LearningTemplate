/**
 * @file MinigameSubsystemDevCommands.cpp
 * @brief 미니게임 흐름(`MinigameSubsystem`)의 개발 명령입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 * @details `minigame.switch` · `minigame.quit` 는 `MinigameSubsystem` 의 `FUNCTION( DevCommand )` 다. 여기 남은 둘은 인자를 손으로 푼다.
 *          enter 는 얹을 사물 이름을 활성 씬에서 찾아 하위 레벨 자리(`SubLevelPlacement`)로 바꾸고, leave 는 `이름=수` 토큰을 결과 값 목록으로 푼다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Scene/Scene.h"

#include "Game/Framework/Runtime/Base/Minigame/MinigameSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        struct MinigameSubsystemDevCommandsInternal
        {
            /** @brief 플레이 씬의 사물 @p objectName(`AutomationTarget` 규칙)의 변환을 하위 레벨 자리로 만듭니다. 고르지 못하면 그 까닭입니다. */
            static expected<SubLevelPlacement> findAnchorPlacement( string_view objectName )
            {
                Scene* const                pScene = MinigameSubsystem::findActivePlayScene();
                const expected<GameObject*> anchor = AutomationTarget::find( pScene != nullptr ? pScene->getObjectManager() : nullptr, objectName );
                if ( anchor.has_value() == false )
                    return unexpected( anchor.error() );
                const optional<SubLevelPlacement> placement = MinigameSubsystem::makeAnchorPlacement( **anchor );
                if ( placement.has_value() == false )
                    return unexpected( Error{ ErrorKind::NotFound, "the anchor object has no scene component", objectName } );
                return *placement;
            }

            /** @brief `minigame.enter <이름> [얹을 사물]` 의 몸통입니다. 맡기기만 하고 켜졌는지는 로그 · 감시 값으로 본다(맵 로드를 기다린다). */
            static DevCommandResult runEnterCommand( const vector<string>& listArgument )
            {
                MinigameSubsystem* const pFlow = game::findSubsystem<MinigameSubsystem>();
                if ( pFlow == nullptr )
                    return DevCommandFailure::make( "minigame.enter: no game is running" );
                optional<SubLevelPlacement> placement = nullopt;
                if ( listArgument.size() == 2 )
                {
                    const expected<SubLevelPlacement> anchor = findAnchorPlacement( listArgument[1] );
                    // 적은 사물을 고르지 못하면 멈춘다 — 기본 자리에 조용히 열면 오타가 틀린 위치로 통과한다.
                    if ( anchor.has_value() == false )
                    {
                        StringBuilder<constant::buffer::kMax256> failureBuilder;
                        failureBuilder.appendFormat( "minigame.enter: %#", anchor.error() );
                        return DevCommandFailure::make( failureBuilder.view() );
                    }
                    placement = *anchor;
                }
                const bool                               bEntering = pFlow->enter( listArgument[0], placement );
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "minigame.enter: %# '%#'", bEntering ? "entering" : "refused", listArgument[0].c_str() );
                if ( bEntering == false )
                    return DevCommandFailure::make( replyBuilder.view() );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            /**
             * @brief `minigame.leave [결과] [이름=수 ...]` 의 몸통입니다 — 맨 위 미니게임을 끄고 돌아올 자리로 간다(돌아왔는지는 감시 값 `Minigame.Active` · `Minigame.RestoreCount` · `Minigame.LastResult`).
             * @details 뒤의 `이름=수` 는 결과 값(`MinigameResultValue`)이다 — 디렉터 없이 결과를 받는 쪽(허브의 `MinigameRewardComponent`)을 시나리오가 볼 때 쓴다. 꼴이 틀리면 거절한다.
             */
            static DevCommandResult runLeaveCommand( const vector<string>& listArgument )
            {
                vector<MinigameResultValue> listValue;
                for ( size_t index = 1; index < listArgument.size(); ++index )
                {
                    const string_view   token  = listArgument[index];
                    const size_t        equals = token.find( '=' );
                    MinigameResultValue value;
                    const bool          bParsed = equals != string_view::npos && equals > 0 && StringUtil::parseInt64( token.substr( equals + 1 ), value._amount );
                    if ( bParsed == false )
                        return DevCommandFailure::make( "minigame.leave: a result value must be name=integer" );
                    value._name = hashed_string( token.substr( 0, equals ) );
                    listValue.push_back( std::move( value ) );
                }
                MinigameSubsystem* const pFlow = game::findSubsystem<MinigameSubsystem>();
                if ( pFlow == nullptr )
                    return DevCommandFailure::make( "minigame.leave: no game is running" );
                if ( pFlow->leave( listArgument.empty() ? hashed_string{} : hashed_string( listArgument[0] ), std::move( listValue ) ) == false )
                    return DevCommandFailure::make( "minigame.leave: refused" );
                return DevCommandReply::ok( "minigame.leave: leaving" );
            }
        };
    } // namespace

    // 시나리오 · 개발용 입구 — 맵의 진입 자리는 `MinigameTriggerComponent` 다.
    SW_DEV_COMMAND( MinigameEnter, "minigame.enter", "minigame.enter <name> [<anchor object>]",
                    "Stack a minigame (<pack>/minigames/<name>.minigame.xml); a sub-level minigame is placed at the anchor object's transform", &MinigameSubsystemDevCommandsInternal::runEnterCommand );
    SW_DEV_COMMAND( MinigameLeave, "minigame.leave", "minigame.leave [result] [name=amount ...]",
                    "Leave the top minigame and return to the scene it was entered from (restored from the capture on a scene switch; the entrance scene without one), then hand over the result and its values",
                    &MinigameSubsystemDevCommandsInternal::runLeaveCommand );
} // namespace sw
