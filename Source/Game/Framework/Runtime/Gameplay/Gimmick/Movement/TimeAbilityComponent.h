/**
 * @file TimeAbilityComponent.h
 * @brief 같은 오브젝트의 3D 강체를 멈추거나(정지) 지나온 길로 되돌리는(되감기) 시간 능력입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/Time/Duration.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/TransformHistory.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 시간 능력이 지금 하는 일입니다. */
    ENUM()
    enum class TimeAbilityMode : uint8
    {
        Idle = 0,
        Frozen,
        Rewinding,
    };

    /**
     * @class TimeAbilityComponent
     * @brief 같은 오브젝트의 3D 강체에 정지(`freeze` · `strike`)와 되돌리기(`recall`)를 겁니다.
     * @details 둘 다 강체를 키네마틱으로 바꿨다가 끝에 원래 종류로 되돌립니다. 정지 중에 `strike` 로 준 충격량은 풀릴 때 한 번에 듭니다(야생의 숨결 시간 정지).
     *          쓰는 곳은 `exec <name> freeze|strike|recall` 과 게임 코드입니다.
     *          shortcut: 되감기 기록과 정지 상태는 저장 · 복제하지 않는다. 온라인 판에 넣을 때 상태 칸으로 올린다.
     */
    REFLECT( Category = "Gimmick", DisplayName = "Time Ability", Tooltip = "Stasis (store impacts while frozen) and recall (rewind the path) on this rigid body" )
    class SW_GAME_API TimeAbilityComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( TimeAbilityComponent );

        explicit TimeAbilityComponent( GameObject& owner );
        ~TimeAbilityComponent() override = default;

        void onTick( TickContext& context ) override;

        /** @brief 동적 강체를 @p seconds 동안 멈춥니다. 이미 다른 일을 하거나 동적 강체가 아니면 false 입니다. 게임 스레드, 틱 밖. */
        FUNCTION( Category = "Time", DevCommand )
        bool freeze( float32 seconds );
        /** @brief 멈춘 강체에 충격량 @p impulse 를 모읍니다. 멈춘 상태가 아니면 false 입니다. */
        FUNCTION( Category = "Time", DevCommand )
        bool strike( const float3& impulse );
        /** @brief 지나온 길을 @p seconds 만큼 거슬러 갑니다. 기록이 없거나 다른 일을 하면 false 입니다. */
        FUNCTION( Category = "Time", DevCommand )
        bool recall( float32 seconds );
        /** @brief 지금 하는 일입니다. */
        TimeAbilityMode getMode() const { return _mode; }
        /** @brief 멈춘 동안 모은 충격량의 크기(N s)입니다. */
        float32 getChargeMagnitude() const { return _charge.getMagnitude(); }

    private:
        [[nodiscard]] bool begin( TimeAbilityMode mode, float32 seconds );
        /** @brief 틱 뒤 게임 스레드에서 @p seconds 를 흘립니다(기록 · 되감기 · 끝내기). */
        void advance( float32 seconds );
        void finish( RigidBodyComponent& body );

    private:
        PROPERTY( Category = "Time", Min = 0.0, Tooltip = "Path length that can be rewound", Units = s )
        Duration _historyDuration{ Duration::fromSeconds( 6.0 ) };
        PROPERTY( Category = "Time", Min = 0.0, Tooltip = "Largest impulse a frozen body can store (N s)" )
        float32 _maxStoredImpulse{ 200.0f };

        PROPERTY( NoSave )
        float32 _pendingSeconds{ 0.0f };
        PROPERTY( NoSave )
        TransformHistory _history{};
        PROPERTY( NoSave )
        StasisCharge _charge{};
        PROPERTY( NoSave )
        PhysicsBodyType _savedBodyType{ PhysicsBodyType::Dynamic };
        PROPERTY( NoSave )
        TimeAbilityMode _mode{ TimeAbilityMode::Idle };
        PROPERTY( NoSave, Units = s )
        Duration _remainingDuration{};
    };
} // namespace sw
