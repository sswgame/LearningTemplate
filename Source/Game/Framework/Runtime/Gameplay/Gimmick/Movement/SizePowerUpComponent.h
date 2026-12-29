/**
 * @file SizePowerUpComponent.h
 * @brief 먹으면 커지거나 활강 능력을 얻고, 맞으면 능력 · 크기를 차례로 잃는 파워업입니다(슈퍼 마리오의 버섯 · 망토).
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
     * @class SizePowerUpComponent
     * @brief 몸(루트 씬 컴포넌트)의 배율을 키워 캡슐과 그림을 함께 키웁니다. 큰 동안 맞으면 작아지고 잠시 더 맞지 않습니다. 머리 위가 막혀 있으면 커지지 않습니다.
     * @details 배율이 바뀌면 캐릭터 컨트롤러가 캡슐을 다시 짓는다(언리얼 `SetActorScale3D` 가 캡슐을 함께 키우는 것과 같다).
     */
    REFLECT( Category = "Gimmick", DisplayName = "Size Power", Tooltip = "Grows the body on a power item; a hit shrinks it again" )
    class SW_GAME_API SizePowerUpComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr Duration kTickInterval = kFixedStepTickInterval;

        explicit SizePowerUpComponent( GameObject& owner );
        ~SizePowerUpComponent() override = default;

        void onBeginPlay() override;
        void onEndPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief 커집니다. 이미 크거나 머리 위가 막혀 있으면 false 입니다. */
        bool grow();
        /** @brief 공중에서 점프를 다시 누르면 활강하는 능력을 줍니다. 이미 있거나 캐릭터 이동이 없으면 false 입니다. */
        bool grantGlide();
        bool hasGlide() const { return _bGlide == SW_TRUE; }
        /** @brief 되돌린 상태의 능력을 이동 조절 값에 다시 겁니다(조절 값은 저작 칸이라 상태에 없다). */
        void onStateApplied( bool bRestored ) override;

    private:
        friend struct SizePowerUpComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        void handleHit( const HitInfo& hit );
        /** @brief 같은 오브젝트의 캐릭터 이동에 활강을 켜고 끕니다. 캐릭터 이동이 없으면 false 입니다. */
        bool applyGlide( bool bGlide );
        void stepOnce();
        bool isGrown() const { return _growCount > _shrinkCount; }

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

        PROPERTY( RuntimeState, Category = "Power", DisplayName = "Glide Power", Tooltip = "Runtime" )
        uint8 _bGlide : 1;
        PROPERTY( Transient )      // 상태로 실으면 능력 전으로 되돌릴 때 함께 꺼져 `onStateApplied` 가 활강을 걷지 못한다
        uint8 _bTuningChanged : 1; ///< 이 인스턴스가 이동 조절 값을 바꾼 적이 있다(저작한 활강은 건드리지 않는다)
        PROPERTY( RuntimeState, Category = "Power", DisplayName = "Glide Count", Tooltip = "Runtime" )
        int32 _glideCount{ 0 };

        Subscription _hitSubscription;
    };

    /**
     * @class SizePowerUpItemComponent
     * @brief 들어온 것이 `SizePowerUpComponent` 를 가졌으면 키우거나 활강 능력을 주고 자기 몸을 치웁니다.
     */
    REFLECT( Category = "Gimmick", DisplayName = "Size Power Item", Tooltip = "Power item that grows the body that touches it" )
    class SW_GAME_API SizePowerUpItemComponent : public TriggerComponent
    {
    public:
        REFLECT_BODY();

        explicit SizePowerUpItemComponent( GameObject& owner );
        ~SizePowerUpItemComponent() override = default;

    protected:
        [[nodiscard]] bool onVolumeActivated( const GameObject& activator ) override;

    private:
        PROPERTY( Category = "Power", DisplayName = "Grants Glide", Tooltip = "Gives the glide ability instead of growing" )
        uint8 _bGrantsGlide : 1;
    };
} // namespace sw
