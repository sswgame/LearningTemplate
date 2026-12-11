/**
 * @file GameStateComponentDevCommands.cpp
 * @brief 판 상태(`GameStateComponent`)의 개발 명령 `cheat.weather` 입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Scene/SceneSubsystem.h"
#include "Engine/Serialization/Format/FormatUpgradeStep.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Progression/ReputationCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLog.h"

namespace sw
{
    namespace
    {
        struct GameStateDevCommandsInternalDev
        {
            /** @brief 활성 씬에서 열린 월드 상태(씬에 하나)입니다. 없으면 까닭을 담은 실패입니다. */
            static expected<GameStateComponent*, DevCommandFailure> findGameState()
            {
                SceneSubsystem* const    pSceneManager = game::findSubsystem<SceneSubsystem>();
                const GameObjectManager* pManager      = pSceneManager != nullptr ? pSceneManager->findActiveObjectManager() : nullptr;
                if ( pManager == nullptr )
                    return DevCommandFailure::make( "cheat: no active scene" );
                GameStateComponent* const pFound = GameStateComponent::findOpen( pManager );
                if ( pFound == nullptr )
                    return DevCommandFailure::make( "cheat: no initialized GameStateComponent in the active scene" );
                return pFound;
            }

            /** @brief `cheat.weather <weatherID> [duration]` — 판 상태의 날씨를 곧바로 바꿉니다(전환 없이). 기간을 빼면 정의의 범위에서 고른다. 표면 젖음 · 강수 시나리오가 쓴다. */
            static DevCommandResult runWeather( const vector<string>& listArgument )
            {
                float32    duration                 = 0.0f;
                const bool bInvalidWeatherArguments = listArgument.empty() || listArgument.size() > 2 || ( listArgument.size() == 2 && DevCommandRegistrySubsystem::readFloatArgument( listArgument[1], 0.0f, MathUtil::kMaxFloat, duration ) == false );
                if ( bInvalidWeatherArguments )
                    return DevCommandFailure::invalidArguments();
                const expected<GameStateComponent*, DevCommandFailure> state = findGameState();
                if ( state.has_value() == false )
                    return unexpected<DevCommandFailure>( state.error() );
                WeatherState&       weather   = ( *state )->getWeather();
                const hashed_string weatherID = hashed_string( listArgument[0] );
                weather.forceWeather( weatherID, Duration::fromSeconds( duration ), true );
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                if ( weather.getCurrent() != weatherID )
                {
                    replyBuilder.appendFormat( "cheat.weather: the session state has no weather '%#' (no weather catalog or unknown id)", listArgument[0] );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                replyBuilder.appendFormat( "cheat.weather %#", listArgument[0] );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }
        };
    } // namespace

    // 지갑 · 가방 명령(`cheat.money` · `cheat.give`)은 플레이어 상태 개발 도구(GameFrameworkDev 의 `PlayerStateDevTools.cpp`)에 있다.
    SW_DEV_COMMAND( CheatWeather, "cheat.weather", "cheat.weather <weatherID> [duration]", "Switch the session state's weather now, without the transition (duration in game seconds; none picks from the definition)",
                    &GameStateDevCommandsInternalDev::runWeather );
} // namespace sw
