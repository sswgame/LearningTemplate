/**
 * @file BodyPartAimComponent.h
 * @brief 시간을 멈추고 맞힐 부위를 고릅니다(Fallout 의 V.A.T.S.). 고른 부위로 다음 근접 공격이 들어갑니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/optional.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Character/Movement/IMovementConstraintSource.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    /** @brief 고르는 부위입니다. */
    ENUM()
    enum class AimPart : uint8
    {
        Torso = 0,
        Head,
        Legs
    };

    /**
     * @class BodyPartAimComponent
     * @brief `_focusButton` 으로 겨누기를 켜고 `_partButton` 으로 부위를 돌립니다. 겨누는 동안 감염체와 자신은 멈추고, `SurvivorMeleeComponent` 의 공격이 고른 부위에 들어가며 겨누기가 끝납니다.
     * @details 전역 시간 배율은 건드리지 않는다(입력 · 화면이 함께 멈춘다). 멈추는 쪽은 `ThreatComponent` 가 `isAnyAiming` 을 물어 스스로 쉰다.
     *          shortcut: 애니메이션 · 물리는 흐른다. 화면까지 멈춰야 하면 씬의 시간 배율을 낮추고 겨누기 입력만 실시간으로 읽는다.
     */
    REFLECT( Category = "Survival", DisplayName = "Body Part Aim", Tooltip = "Freezes the threats while a body part is picked; the next melee strike hits it" )
    class SW_GAME_API BodyPartAimComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( BodyPartAimComponent );

        explicit BodyPartAimComponent( GameObject& owner );
        ~BodyPartAimComponent() override = default;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief 겨누기를 켜거나 끕니다. 켤 때 다시 켜기 대기 중이면 false 입니다. */
        bool toggleAim();
        /** @brief 겨누는 중이면 다음 부위로 돌립니다(몸통 → 머리 → 다리). */
        void cyclePart();
        /**
         * @brief 겨누는 중이면 @p damage 를 고른 부위에 싣고 겨누기를 끝냅니다. 겨누지 않으면 false 이고 값은 그대로입니다.
         */
        bool consumeAim( float32 damage, float32& outBodyDamage, float32& outLegDamage );
        /** @brief 씬에서 누군가 겨누는 중인지입니다. */
        static bool isAnyAiming( const GameObjectManager& manager );
        /** @brief 겨누는 동안 이동 배율 0 입니다. */
        [[nodiscard]] MovementConstraint readMovementConstraint() const;

        FUNCTION( Watch = "Aim.Active", Tooltip = "1 while a body part is being picked" )
        bool isAiming() const { return _aimLeft > 0.0f; }
        FUNCTION( Watch = "Aim.Part", Tooltip = "Picked part: 0 torso, 1 head, 2 legs" )
        int32   getPartIndex() const { return static_cast<int32>( _part ); }
        AimPart getPart() const { return _part; }

    private:
        /** @brief 겨누기를 끝내고 다시 켜기 대기를 겁니다. */
        void endAim();

    private:
        PROPERTY( Category = "Aim", DisplayName = "Focus Button" )
        hashed_string _focusButton{};
        PROPERTY( Category = "Aim", DisplayName = "Part Button" )
        hashed_string _partButton{};
        PROPERTY( Category = "Aim", DisplayName = "Max Aim Time", Min = 0.1, Units = s )
        Duration _maxAimDuration{ Duration::fromSeconds( 5 ) };
        PROPERTY( Category = "Aim", DisplayName = "Cooldown", Min = 0.0, Units = s )
        Duration _cooldown{ Duration::fromSeconds( 8 ) };
        PROPERTY( Category = "Aim", DisplayName = "Weak Part Scale", Min = 0.0, Tooltip = "Damage multiplier of a head or leg strike" )
        float32 _partScale{ 3.0f };

        PROPERTY( RuntimeState, Min = 0.0 )
        float32 _aimLeft{ 0.0f };
        PROPERTY( RuntimeState, Min = 0.0 )
        float32 _cooldownLeft{ 0.0f };
        PROPERTY( RuntimeState )
        AimPart _part{ AimPart::Torso };
        PROPERTY( Transient )
        optional<int32> _focusIndex;
        PROPERTY( Transient )
        optional<int32> _partIndex;

        PROPERTY( Interface = IMovementConstraintSource )
        MovementConstraintPort<BodyPartAimComponent> _movementConstraintPort{ *this };
    };
} // namespace sw
