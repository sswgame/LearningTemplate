#include "pch.h"

#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Gameplay/Behavior/ActionRegistry.h"

#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief `weather.force` 의 칸입니다(`weather.force(Storm, 120)`). */
    REFLECT()
    struct WeatherForceActionParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Weather id in the session's weather catalog" )
        CatalogKey<WeatherDef> _weather{};
        PROPERTY( Min = 0.0, Tooltip = "Game time it lasts (0: picked from the weather's own range)", Units = s )
        Duration _duration{};
        PROPERTY( Tooltip = "Skip the transition blend" )
        bool _bImmediate{ false };
    };

    namespace
    {
        /** @brief 판 상태(`GameStateComponent`)의 날씨를 정합니다. 서버(와 혼자 하는 게임)만 한다. 연 판이 없거나 카탈로그에 없는 날씨면 오류를 남기고 실패다. */
        ActionResult runWeatherForce( ActionContext& context, const WeatherForceActionParams& params )
        {
            const GameObjectManager* const pManager = GameplayAuthorityInfo::findServerWorld( context );
            if ( pManager == nullptr )
                return ActionResult::Failed;
            GameStateComponent* const pState = GameStateComponent::findOpen( pManager );
            if ( pState != nullptr )
                pState->getWeather().forceWeather( params._weather.key(), params._duration, params._bImmediate );
            // 모르는 이름은 날씨 상태가 말없이 지나친다 — 정해졌는지 되읽는다.
            if ( pState != nullptr && pState->getWeather().getCurrent() == params._weather.key() )
                return ActionResult::Succeeded;
            SW_LOG_ERROR_ID( "WeatherActions.UnknownWeather", "weather.force: 씬에 연 판 상태가 없거나 그 날씨 카탈로그에 '%#' 이 없습니다", params._weather.c_str() );
            return ActionResult::Failed;
        }
    } // namespace

    SW_GAME_ACTION( WeatherForce, "weather.force", WeatherForceActionParams, &runWeatherForce );
} // namespace sw

#include "WeatherGameActions.cpp.gen.inl"
