#include "pch.h"

#include "Engine/World/Physics/Field/WindComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

namespace sw
{
    WindComponent::WindComponent( GameObject& owner )
        : Component{ owner }
        , _strengthScale{ 1.0f }
        , _speedScale{ 1.0f }
        , _bodyPushScale{ 1.0f }
    {
    }

    WindSettings WindComponent::makeSettings() const
    {
        WindSettings settings  = _settings;
        settings._direction    = float2{ MathUtil::cos( _direction.radians() ), MathUtil::sin( _direction.radians() ) };
        settings._strength     = _settings._strength * _strengthScale;
        settings._gustStrength = _settings._gustStrength * _strengthScale;
        settings._speed        = _settings._speed * _speedScale;
        settings._bodyPush     = _settings._bodyPush * _bodyPushScale;
        return settings;
    }

    float3 WindSettings::computeVelocity( const float3& position, float32 time ) const
    {
        const float32 along = position._x * _direction._x + position._z * _direction._y;
        const float32 gust  = MathUtil::sin( time * _gustFrequency * MathUtil::kTwoPi + along * kGustPhasePerMeter ) * 0.5f + 0.5f;
        const float32 speed = _speed * ( 1.0f + _gustStrength * gust );
        return float3{ _direction._x * speed, 0.0f, _direction._y * speed };
    }

    bool WindComponent::tryGetWind( const GameObjectManager& manager, WindSettings& outSettings )
    {
        outSettings = WindSettings{};
        // 바람은 씬에 하나다(씬 전체의 풀 · 천 바람) — 켜진 것이 둘이면 오류로 쓰지 않는다(등록 순서로 고르지 않는다).
        const WindComponent* pWind = manager.getComponentRegistry().findUniqueActive<WindComponent>();
        if ( pWind == nullptr )
            return false;
        outSettings = pWind->makeSettings();
        return true;
    }
} // namespace sw
