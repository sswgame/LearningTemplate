#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Weather/WeatherWaveComponent.h"

#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Environment/Water/WaterBodyComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"

namespace sw
{
    WeatherWaveComponent::WeatherWaveComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    float32 WeatherWaveComponent::computeAmplitudeScale( float32 weatherValue, float32 stormScale )
    {
        return 1.0f + ( stormScale - 1.0f ) * MathUtil::max( weatherValue, 0.0f );
    }

    void WeatherWaveComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        WaterBodyComponent* pWater = getOwner().getComponent<WaterBodyComponent>();
        if ( pWater == nullptr )
        {
            SW_LOG_ERROR_ONCE_ID( "WeatherWave.NoWater", "'%#' has a WeatherWaveComponent without a WaterBodyComponent - the weather changes no waves",
                                  getOwnerName().c_str() );
            return;
        }
        pWater->setWaveAmplitudeScale( computeAmplitudeScale( GameStateComponent::readWeather( context.getManager(), _weatherValue ), _stormScale ) ); // 날씨가 없는 씬은 잔잔하다(0)
    }
} // namespace sw
