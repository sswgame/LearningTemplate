/**
 * @file ProximityStaticComponent.h
 * @brief 적이 가까울수록 잡음이 커지는 라디오입니다(사일런트 힐). 세기(0..1)를 내고, 같은 오브젝트에 빛이 있으면 그 세기로 켭니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/TagContainer.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;

    /**
     * @class ProximityStaticComponent
     * @brief `_threatTags` 를 가진 가장 가까운 오브젝트까지의 거리로 잡음 세기를 정합니다. 남을 읽으므로 틱 뒤에 셉니다.
     */
    REFLECT( Category = "Gimmick", DisplayName = "Proximity Static", Tooltip = "Radio that gets louder as a tagged threat comes near" )
    class SW_GAME_API ProximityStaticComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr Duration kTickInterval = kFixedStepTickInterval;

        explicit ProximityStaticComponent( GameObject& owner );
        ~ProximityStaticComponent() override = default;

        void onTick( TickContext& context ) override;

        /** @brief 거리 @p distance 의 잡음 세기입니다. @p range 밖은 0, 겹치면 1 입니다. */
        static float32 computeStrength( float32 distance, float32 range );

    private:
        void refresh( const GameObjectManager& manager );

    private:
        PROPERTY( Category = "Proximity Static", DisplayName = "Threat Tags" )
        TagContainer _threatTags{};
        PROPERTY( Category = "Proximity Static", DisplayName = "Range", Min = 0.01, Units = m )
        float32 _range{ 15.0f };
        PROPERTY( Category = "Proximity Static", DisplayName = "Peak Light", Min = 0.0, Tooltip = "Light intensity at full static" )
        float32 _peakIntensity{ 5.0f };

        PROPERTY( RuntimeState, Category = "Proximity Static", DisplayName = "Strength", Tooltip = "Runtime, 0..1" )
        float32 _strength{ 0.0f };
        PROPERTY( Transient )
        vector<GameObject*> _listTagged{};
    };
} // namespace sw
