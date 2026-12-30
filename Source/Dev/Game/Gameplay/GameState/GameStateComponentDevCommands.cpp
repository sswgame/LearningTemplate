/**
 * @file GameStateComponentDevCommands.cpp
 * @brief 판 상태(`GameStateComponent`)의 개발 명령 `cheat.weather` · `cheat.hour` 입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Engine/Data/Serialization/Format/FormatUpgradeStep.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"

namespace sw
{
    namespace
    {
        struct GameStateComponentDevCommandsInternal
        {
            /** @brief 활성 씬에서 열린 월드 상태(씬에 하나)입니다. 없으면 까닭을 담은 실패입니다. */
            static expected<GameStateComponent*, DevCommandFailure> findGameState()
            {
                const GameObjectManager* pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                if ( pManager == nullptr )
                    return DevCommandFailure::noActiveScene();
                GameStateComponent* const pFound = GameStateComponent::findOpen( pManager );
                if ( pFound == nullptr )
                    return DevCommandFailure::make( "cheat: no initialized GameStateComponent in the active scene" );
                return pFound;
            }

            /** @brief `cheat.weather <weatherID> [duration]` — 판 상태의 날씨를 곧바로 바꿉니다(전환 없이). 기간을 빼면 정의의 범위에서 고른다. 표면 젖음 · 강수 시나리오가 쓴다. */
            static DevCommandResult runWeather( const vector<string>& listArgument )
            {
                float32    duration                 = 0.0f;
                const bool bInvalidWeatherArguments = listArgument.size() == 2 && DevCommandRegistrySubsystem::readFloatArgument( listArgument[1], 0.0f, MathUtil::kMaxFloat, duration ) == false;
                if ( bInvalidWeatherArguments )
                    return DevCommandFailure::invalidArguments();
                const expected<GameStateComponent*, DevCommandFailure> state = findGameState();
                if ( state.has_value() == false )
                    return DevCommandFailure::make( state.error() );
                WeatherState&       weather   = ( *state )->getWeather();
                const hashed_string weatherID = hashed_string( listArgument[0] );
                weather.forceWeather( weatherID, Duration::fromSeconds( duration ), true );
                if ( weather.getCurrent() != weatherID )
                    return DevCommandFailure::makeFormat( "cheat.weather: the session state has no weather '%#' (no weather catalog or unknown id)", listArgument[0] );
                return DevCommandReply::okFormat( "cheat.weather %#", listArgument[0] );
            }

            /** @brief `cheat.hour <hour>` — 판 상태의 시계를 다음 @p hour 시까지 보냅니다. 넘은 시 · 날의 알림도 납니다. 시간대로 달라지는 것(색조 · 인구 밀도)의 시나리오가 쓴다. */
            static DevCommandResult runHour( const vector<string>& listArgument )
            {
                constexpr float32 kLastHour = 23.99f; // 시계는 24 를 받지 않는다(`WorldClock::advanceToHour`)
                float32           hour      = 0.0f;
                if ( DevCommandRegistrySubsystem::readFloatArgument( listArgument[0], 0.0f, kLastHour, hour ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<GameStateComponent*, DevCommandFailure> state = findGameState();
                if ( state.has_value() == false )
                    return DevCommandFailure::make( state.error() );
                ( *state )->getClock().advanceToHour( hour );
                return DevCommandReply::okFormat( "cheat.hour %#", listArgument[0] );
            }
        };
    } // namespace

    // 지갑 · 가방 명령(`cheat.money` · `cheat.give`)은 `PlayerStateDevCommands.cpp`에 있다.
    SW_DEV_COMMAND( CheatWeather, "cheat.weather", "cheat.weather <weatherID> [duration]", "Switch the session state's weather now, without the transition (duration in game seconds; none picks from the definition)",
                    &GameStateComponentDevCommandsInternal::runWeather );
    SW_DEV_COMMAND( CheatHour, "cheat.hour", "cheat.hour <hour>", "Run the session state's clock forward to the next given hour (0 to 23.99)", &GameStateComponentDevCommandsInternal::runHour );
} // namespace sw
