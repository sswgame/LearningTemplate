/**
 * @file SizePowerComponent.h
 * @brief 먹으면 커지고 맞으면 작아지는 파워업입니다(슈퍼 마리오의 버섯).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/Subscription.h"

#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Base/Trigger/TriggerComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class SizePowerComponent
     * @brief 몸(루트 씬 컴포넌트)의 배율을 키워 캡슐과 그림을 함께 키웁니다. 큰 동안 맞으면 작아지고 잠시 더 맞지 않습니다. 머리 위가 막혀 있으면 커지지 않습니다.
     * @details 배율이 바뀌면 캐릭터 컨트롤러가 캡슐을 다시 짓는다(언리얼 `SetActorScale3D` 가 캡슐을 함께 키우는 것과 같다).
     */
    REFLECT( Category = "Gimmick", DisplayName = "Size Power", Tooltip = "Grows the body on a power item; a hit shrinks it again" )
    class SW_GAME_API SizePowerComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr Duration kTickInterval = kFixedStepTickInterval;

        explicit SizePowerComponent( GameObject& owner );
        ~SizePowerComponent() override = default;

        void onBeginPlay() override;
        void onEndPlay() override;
        void onTick( TickContext& context ) override;
        void stepOnce();

        /** @brief 커집니다. 이미 크거나 머리 위가 막혀 있으면 false 입니다. */
        bool grow();
        bool isGrown() const { return _growCount > _shrinkCount; }

    private:
        void handleHit( const HitInfo& hit );

    private:
        PROPERTY( Category = "Power", DisplayName = "Grown Scale", Min = 1.0 )
        float32 _grownScale{ 1.4f };
        PROPERTY( Category = "Power", DisplayName = "Body Height", Tooltip = "Height of the small body, for the headroom check", Min = 0.0, Units = m )
        float32 _bodyHeight{ 1.8f };
        PROPERTY( Category = "Power", DisplayName = "Invulnerable Time", Min = 0.0, Units = s )
        Duration _invulnerableTime{ Duration::fromSeconds( 1 ) };

        PROPERTY( RuntimeState, Category = "Power", DisplayName = "Grow Count", Tooltip = "Runtime" )
        int32 _growCount{ 0 };
        PROPERTY( RuntimeState, Category = "Power", DisplayName = "Shrink Count", Tooltip = "Runtime" )
        int32 _shrinkCount{ 0 };
        PROPERTY( RuntimeState, Category = "Power", DisplayName = "Invulnerable Steps Left", Tooltip = "Runtime" )
        int32 _invulnerableStepsLeft{ 0 };

        Subscription _hitSubscription;
    };
} // namespace sw

namespace sw
{
    /**
     * @class SizePowerItemComponent
     * @brief 들어온 것이 `SizePowerComponent` 를 가졌으면 키우고 자기 몸을 치웁니다.
     */
    REFLECT( Category = "Gimmick", DisplayName = "Size Power Item", Tooltip = "Power item that grows the body that touches it" )
    class SW_GAME_API SizePowerItemComponent : public TriggerComponent
    {
    public:
        REFLECT_BODY();

        explicit SizePowerItemComponent( GameObject& owner );
        ~SizePowerItemComponent() override = default;

    protected:
        [[nodiscard]] bool onVolumeActivated( const GameObject& activator ) override;
    };
} // namespace sw
