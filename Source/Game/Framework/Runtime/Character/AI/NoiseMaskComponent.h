/**
 * @file NoiseMaskComponent.h
 * @brief 주위의 소리를 덮는 큰 소음원입니다(발전기 · 종 · 천둥 · 음악). 스나이퍼 엘리트의 총성 가리기 자리입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;

    /**
     * @class NoiseMaskComponent
     * @brief `_radius` 안에서 난 `_loudness` 이하의 소리는 AI 에게 들리지 않습니다(`AIPerception` 씬 판 `sense`). 오브젝트를 끄면(발전기 정지) 덮지 않습니다.
     */
    REFLECT( Category = "AI", DisplayName = "Noise Mask", Tooltip = "Drowns out noises made near it that are no louder than it" )
    class SW_GAME_API NoiseMaskComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( NoiseMaskComponent );

        explicit NoiseMaskComponent( GameObject& owner )
            : Component{ owner }
        {
        }
        ~NoiseMaskComponent() override = default;

        /** @brief @p position 에서 난 반경 @p noiseRadius 의 소리를 덮는 소음원이 있으면 true 입니다. */
        static bool isMasked( const GameObjectManager& manager, const float3& position, float32 noiseRadius );

    private:
        PROPERTY( Category = "Noise", DisplayName = "Radius", Min = 0.0, Units = m, Meta = "Shape=Sphere" )
        float32 _radius{ 10.0f };
        PROPERTY( Category = "Noise", DisplayName = "Loudness", Min = 0.0, Units = m, Tooltip = "Noises with a radius up to this are drowned out" )
        float32 _loudness{ 20.0f };
    };
} // namespace sw
