/**
 * @file GravityGunComponent.h
 * @brief 중력총입니다(하프라이프 2). 조준한 동적 강체를 끌어와 `GrabberComponent` 로 쥐고, 다시 누르면 조준 방향으로 던집니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class GravityGunComponent
     * @brief 같은 오브젝트의 `GrabberComponent` 를 씁니다. 속도를 직접 주므로 질량과 무관하게 무거운 것도 끌려옵니다.
     */
    REFLECT( Category = "Interaction", DisplayName = "Gravity Gun", Tooltip = "Pulls the aimed rigid body in, holds it and launches it" )
    class SW_GAME_API GravityGunComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PrePhysics;

        explicit GravityGunComponent( GameObject& owner );
        ~GravityGunComponent() override = default;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief 요 · 피치(도)로 한 번 씁니다. 쥐고 있으면 던지고, 아니면 광선이 맞힌 동적 강체를 끌기 시작합니다. 무엇을 했으면 true 입니다. */
        FUNCTION( DevCommand = "gravitygun.use", Tooltip = "yawDegrees pitchDegrees" )
        bool use( float32 yawDegree, float32 pitchDegree );
        /** @brief 조준 방향 @p direction(단위)으로 한 번 씁니다. */
        bool useDirection( const float3& direction );
        bool hasPullTarget() const { return _pullTarget.isValid(); }

        /** @brief @p from 의 것을 @p to 로 @p speed 로 끄는 속도입니다. 다음 걸음에 지나치지 않게 거리에 맞춰 줄입니다. */
        static float3 computePullVelocity( const float3& from, const float3& to, float32 speed, float32 stepSeconds );

    private:
        /** @brief 폰의 지금 조종 시선으로 한 번 씁니다(틱 뒤). */
        void useAimed();
        /** @brief 끄는 대상을 한 걸음 당기고, `_catchDistance` 안이면 쥡니다(게임 스레드, 틱 밖). */
        void pull( float32 stepSeconds );

    private:
        PROPERTY( Category = "Gravity Gun", DisplayName = "Range", Min = 0.0, Units = m )
        float32 _range{ 20.0f };
        PROPERTY( Category = "Gravity Gun", DisplayName = "Pull Speed", Min = 0.0, Units = "m/s" )
        float32 _pullSpeed{ 10.0f };
        PROPERTY( Category = "Gravity Gun", DisplayName = "Catch Distance", Min = 0.0, Units = m )
        float32 _catchDistance{ 1.5f };
        PROPERTY( Category = "Gravity Gun", DisplayName = "Launch Speed", Min = 0.0, Units = "m/s" )
        float32 _launchSpeed{ 20.0f };
        PROPERTY( Category = "Input", DisplayName = "Use Button" )
        hashed_string _useButton{};
        PROPERTY( RuntimeState, Category = "Gravity Gun", DisplayName = "Pulled", Tooltip = "Runtime" )
        GameObjectHandle _pullTarget{};
        PROPERTY( Transient )
        optional<int32> _useIndex;
        PROPERTY( Transient )
        float32 _stepSeconds; ///< 이번 틱의 걸음(틱 뒤 `pull` 이 읽는다)
    };
} // namespace sw
