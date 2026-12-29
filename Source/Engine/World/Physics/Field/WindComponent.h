/**
 * @file WindComponent.h
 * @brief 씬의 바람입니다. 방향, 세기, 돌풍, 풍속을 담습니다. 식생(`FoliageComponent`)이 틱마다 읽어 머티리얼에 싣고, 돛(`BoatComponent`) · 천(`ClothComponent`) · 이펙트 · 바디는 `ForceFieldSubsystem` 이 낸 풍속을 힘으로 읽습니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/Math/Radians.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    /**
     * @brief 바람 값 한 벌입니다. 씬에 `WindComponent` 가 없으면 식생의 흔들림(그림)만 기본값(약한 바람)을 쓰고, 힘으로 받는 쪽(`ForceFieldSubsystem::computeWindVelocity`)은 바람이 없습니다.
     * @details `WindComponent` 가 이 값을 칸 하나로 들고 저장한다(`FogComponent` 와 `FogSettings` 의 꼴). 방향만은 적는 꼴(각도)과 읽는 꼴(xz 단위 벡터)이 달라
     *          컴포넌트가 각도로 들고, 여기의 방향은 `WindComponent::makeSettings` 가 채운다(저장하지 않는다).
     */
    REFLECT()
    struct SW_API WindSettings
    {
        REFLECT_BODY();

        /** @brief 공기 밀도(kg/m³, 해수면 15 도)입니다. 바람을 힘으로 받는 쪽(돛 · 천)이 함께 쓴다. */
        static constexpr float32 kAirDensity = 1.225f;
        /** @brief 돌풍이 바람 방향으로 1 m 갈 때 밀리는 위상(rad)입니다 — foliage.hlsl 의 gust 와 같다(풀과 천이 같은 돌풍에 눕는다). */
        static constexpr float32 kGustPhasePerMeter = 0.05f;

        float2 _direction{ 1.0f, 0.0f }; ///< 정규화된 xz 방향이다(`WindComponent::_direction` 각도에서 센다. PROPERTY 가 없어 저장하지 않는다).
        PROPERTY( Category = "Wind", DisplayName = "Strength", Min = 0.0, Units = m, Tooltip = "Base sway: how far the tip of a 1 m stem bends" )
        float32 _strength{ 0.35f };
        PROPERTY( Category = "Wind", DisplayName = "Gust Strength", Min = 0.0, Units = m )
        float32 _gustStrength{ 0.25f };
        PROPERTY( Category = "Wind", DisplayName = "Gust Frequency", Min = 0.0, Units = Hz )
        float32 _gustFrequency{ 0.25f };
        PROPERTY( Category = "Wind", DisplayName = "Sway Frequency", Min = 0.0, Units = Hz )
        float32 _swayFrequency{ 1.2f };
        // 힘을 받는 쪽(돛 · 천)이 읽는다. 흔들림 세기(`_strength`)는 그림의 값이라 따로 둔다.
        PROPERTY( Category = "Wind", DisplayName = "Speed", Min = 0.0, Units = "m/s", Tooltip = "Wind speed that pushes sails (foliage sway uses Strength)" )
        float32 _speed{ 2.0f };
        // 강체 · 캐릭터는 적은 씬만 민다(기본 0 — 약한 바람이 모든 상자를 깨우지 않게). 날씨(모래폭풍)가 배율로 켠다.
        PROPERTY( Category = "Wind", DisplayName = "Body Push", Min = 0.0, Tooltip = "Acceleration per m/s of wind given to rigid bodies and characters, 1/s (0 = wind does not move them)" )
        float32 _bodyPush{ 0.0f };

        /** @brief @p position 에서 시각 @p time(초)의 바람 속도(m/s)입니다 — 풍속에 돌풍(`_gustStrength` 배까지 더한다)이 풀(foliage.hlsl)과 같은 위상으로 지나갑니다. */
        float3 computeVelocity( const float3& position, float32 time ) const;
    };

    /**
     * @class WindComponent
     * @brief 전역 바람 하나입니다(유니티 WindZone 의 방향성 바람, 언리얼 WindDirectionalSource). 켜진 것이 둘 이상이면 오류이고 바람을 쓰지 않습니다(`tryGetWind`).
     */
    REFLECT( Category = "Environment", DisplayName = "Wind", Tooltip = "Global directional wind read by foliage", Meta = "Icon=Wind, IconColor=Environment, Billboard" )
    class SW_API WindComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( WindComponent );

        explicit WindComponent( GameObject& owner );
        ~WindComponent() override = default;

        void setDirection( float32 radians ) { _direction = Radians::fromRadians( radians ); }
        void setStrength( float32 strength ) { _settings._strength = strength; }
        void setSpeed( float32 speed ) { _settings._speed = speed; }
        /** @brief 적은 흔들림 세기(돌풍 포함)에 곱할 배율입니다(날씨 — 폭풍). 저장하지 않습니다. 음수는 0 으로 자릅니다. */
        void setStrengthScale( float32 scale ) { _strengthScale = scale > 0.0f ? scale : 0.0f; }
        /** @brief 적은 풍속에 곱할 배율입니다(날씨 — 폭풍). 저장하지 않습니다. 음수는 0 으로 자릅니다. */
        void setSpeedScale( float32 scale ) { _speedScale = scale > 0.0f ? scale : 0.0f; }
        /** @brief 적은 바디 밀기 세기에 곱할 배율입니다(날씨 — 모래폭풍). 저장하지 않습니다. 음수는 0 으로 자릅니다. */
        void setBodyPushScale( float32 scale ) { _bodyPushScale = scale > 0.0f ? scale : 0.0f; }

        /** @brief @p manager 의 켜진 바람(씬에 하나)입니다. 없거나 둘 이상이면(오류) 기본값을 채우고 false 입니다. 병렬 틱 안에서 불러도 됩니다(읽기만 합니다). */
        [[nodiscard]] static bool tryGetWind( const GameObjectManager& manager, WindSettings& outSettings );

    private:
        friend struct WindComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 지금 값입니다. */
        WindSettings makeSettings() const;

    private:
        PROPERTY( Category = "Wind", DisplayName = "Direction", Tooltip = "Blowing towards, from +x towards +z" )
        Radians _direction{ Radians::fromRadians( 0.6f ) };
        PROPERTY( Category = "Wind", DisplayName = "Wind", Tooltip = "Sway, gust and wind speed values" )
        WindSettings _settings;

        PROPERTY( Transient )
        float32 _strengthScale; ///< 날씨 같은 실행 중 배율(저장하지 않는다)
        PROPERTY( Transient )
        float32 _speedScale; ///< 날씨 같은 실행 중 배율(저장하지 않는다)
        PROPERTY( Transient )
        float32 _bodyPushScale; ///< 날씨 같은 실행 중 배율(저장하지 않는다)
    };
} // namespace sw
