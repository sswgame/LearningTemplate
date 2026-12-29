/**
 * @file EnergyBladeComponent.h
 * @brief 에너지 검을 든 사람입니다(스타워즈 라이트세이버 액션). 가드는 정면 피해를 줄이고, 가드를 올린 직후에는 날아오는 탄을 되받아칩니다. 검끼리 휘두르면 맞부딪칩니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/Duration.h"

#include "Engine/World/Character/Hit/IHittable.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/TagContainer.h"

#include "Game/Framework/Runtime/Character/Combat/Health/HealthStateMachine.h"
#include "Game/Framework/Runtime/Character/Combat/Health/IHealthSource.h"
#include "Game/Framework/Runtime/Character/Combat/Health/RegenGauge.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileSimulation.h"
#include "Game/Framework/Runtime/Gameplay/Defense/DefenseState.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;

    /**
     * @class EnergyBladeComponent
     * @brief 에너지 검 하나입니다. 방어 판정은 `DefenseState` 가 합니다.
     */
    REFLECT( Category = "Combat", DisplayName = "Energy Blade", Tooltip = "Guards, reflects flying shots and clashes with other blades" )
    class SW_GAME_API EnergyBladeComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( EnergyBladeComponent );

        static constexpr Duration kTickInterval = kFixedStepTickInterval;

        explicit EnergyBladeComponent( GameObject& owner );
        ~EnergyBladeComponent() override = default;

        void onTick( TickContext& context ) override;

        void          receiveHit( const HitInfo& hit );
        HealthReading getHealthReading() const;

        /** @brief 가드를 올립니다. 반사 창이 여기서 시작합니다. 쓰러졌으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Combat", DevCommand )
        bool startGuard();
        /** @brief 가드를 내립니다. */
        [[nodiscard]] FUNCTION( Category = "Combat", DevCommand )
        bool stopGuard();
        /** @brief 사거리 안의 대상 하나를 벱니다. 상대도 휘두르는 중이면 맞부딪쳐 피해가 없습니다. 휘두르는 중이거나 닿는 대상이 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Combat", DevCommand )
        bool swing();

        FUNCTION( Watch = "Blade.Health", Tooltip = "Health of the blade wielder" )
        float32 getHealth() const { return _health.getHealth(); }
        /** @brief 남은 가드 게이지 비율(0 ~ 1)입니다. */
        float32 getGuardRatio() const { return _guardGauge.getRatio(); }

    private:
        void queueStep() { ++_pendingStepCount; }
        /** @brief 쌓인 걸음만큼 흘리고 날아오는 탄을 되받아칩니다. 게임 스레드, 틱 밖. */
        void advance( GameObjectManager& manager );
        void deflect( GameObjectManager& manager );
        bool isSwingActive() const { return _swingWait.isActive(); }

    private:
        PROPERTY( Category = "Blade", DisplayName = "Team", Min = 0 )
        int32 _team{ 0 };
        PROPERTY( Category = "Blade", DisplayName = "Damage", Min = 0.0 )
        float32 _damage{ 40.0f };
        PROPERTY( Category = "Blade", DisplayName = "Reach", Min = 0.0, Units = m )
        float32 _reach{ 2.5f };
        PROPERTY( Category = "Blade", DisplayName = "Swing Time", Min = 0.01, Units = s )
        Duration _swingTime{ Duration::fromMilliseconds( 500 ) };
        PROPERTY( Category = "Blade", DisplayName = "Target Tags" )
        TagContainer _targetTags{};
        PROPERTY( Category = "Blade", DisplayName = "Defense" )
        DefenseRules _rules{};

        PROPERTY( RuntimeState )
        DefenseState _defense{};
        PROPERTY( RuntimeState )
        HealthStateMachine _health{};
        PROPERTY( RuntimeState )
        RegenGauge _guardGauge{}; ///< 막을 때 피해 × 가드 비용만큼 줄고 바닥나면 가드가 깨진다(비용 0 이면 쓰지 않는다)
        PROPERTY( RuntimeState )
        Countdown _swingWait{};
        PROPERTY( RuntimeState, Watch = "Blade.Reflects", Tooltip = "Shots sent back" )
        int32 _reflectCount{ 0 };
        PROPERTY( RuntimeState, Watch = "Blade.Blocks", Tooltip = "Hits taken on the guard" )
        int32 _blockCount{ 0 };
        PROPERTY( RuntimeState, Watch = "Blade.GuardBreaks", Tooltip = "Times the guard gauge ran out" )
        int32 _guardBreakCount{ 0 };
        PROPERTY( RuntimeState, Watch = "Blade.Clashes", Tooltip = "Swings met by another blade" )
        int32 _clashCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _pendingStepCount{ 0 };
        PROPERTY( NoSave )
        vector<GameObject*> _listTagged{};
        PROPERTY( NoSave )
        vector<ComponentHandle> _listTurretScratch{};
        PROPERTY( NoSave )
        vector<ProjectileState> _listCaught{};

        PROPERTY( Interface = IHittable )
        HitReceiverPort<EnergyBladeComponent> _hitReceiverPort{ *this };
        PROPERTY( Interface = IHealthSource )
        HealthSourcePort<EnergyBladeComponent> _healthSourcePort{ *this };
    };
} // namespace sw
