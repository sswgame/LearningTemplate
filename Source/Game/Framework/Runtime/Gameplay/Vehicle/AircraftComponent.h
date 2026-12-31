/**
 * @file AircraftComponent.h
 * @brief 조종 의도를 항공기(강체)의 힘 · 각속도로 바꾸는 컴포넌트입니다. 비행 계산은 `AircraftFlightDef` 입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Character/Movement/CharacterTraversalDef.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct ControlIntent;

    /** @brief 비행 방식입니다. */
    ENUM()
    enum class AircraftType : uint8
    {
        FixedWing = 0, ///< 추력 + 날개 양력(이륙에 속도가 든다)
        Rotorcraft,    ///< 콜렉티브 + 사이클릭(제자리 비행)
        Spacecraft,    ///< 6 자유도 우주선(세 축 병진 + 세 축 회전, 중력 상쇄)
    };

    /** @brief 조종입니다. 모두 -1..1 입니다. */
    struct AircraftInput
    {
        float32 _pitch{ 0.0f };  ///< + 는 기수 올림
        float32 _roll{ 0.0f };   ///< + 는 오른쪽으로 기울임
        float32 _yaw{ 0.0f };    ///< + 는 오른쪽으로 돌기
        float32 _lift{ 0.0f };   ///< 고정익은 스로틀을 올리고 내리며, 회전익은 콜렉티브, 우주선은 위아래 병진이다
        float32 _surge{ 0.0f };  ///< 우주선의 앞뒤 병진(+ 앞)
        float32 _strafe{ 0.0f }; ///< 우주선의 좌우 병진(+ 오른쪽)
    };

    /**
     * @brief 기종 하나의 값과 비행 모델입니다. (조종, 기체 축, 속도)에서 강체에 줄 가속과 각속도를 내는 함수(`step`)라 물리 없이 검사합니다.
     * @details 풀 공력(날개 면마다 받음각)은 넣지 않는다. 언리얼 · 유니티 기본 비행 견본처럼 추력 · 양력 · 항력 · 옆 흐름 감쇠만 두고, 아케이드와 사실 조작은 데이터 값
     *          (`_autoLevel` · `_hoverDamping` · `_gripRate` 0 = 보조 없음)으로 가른다. 양력 · 실속은 활강과 같은 `AeroDef` 식이다.
     *          카메라 · 스트리밍은 높이와 무관한 2 차원 셀 격자를 그대로 쓴다(언리얼 World Partition 과 같이 먼 곳은 HLOD 몫이다).
     */
    REFLECT()
    struct SW_GAME_API AircraftFlightDef
    {
        REFLECT_BODY();
        /** @brief 기체의 월드 단위 축입니다. */
        struct Axes
        {
            float3 _right{ 1.0f, 0.0f, 0.0f };
            float3 _up{ 0.0f, 1.0f, 0.0f };
            float3 _forward{ 0.0f, 0.0f, 1.0f };
        };

        /** @brief 이번 걸음에 강체에 줄 값입니다. */
        struct PhysicsOutput
        {
            float3 _acceleration{};    ///< 중력을 뺀 가속(m/s²) — 중력은 물리가 준다
            float3 _angularVelocity{}; ///< 월드 각속도(rad/s)
        };

        PROPERTY( DisplayName = "Type" )
        AircraftType _type{ AircraftType::FixedWing };
        PROPERTY( DisplayName = "Aerodynamics" )
        AeroDef _aero{}; ///< 고정익의 양력 · 항력 · 실속 · 방향타 빠르기. 회전익은 항력과 `turnRate`(꼬리 로터)만 쓴다
        PROPERTY( DisplayName = "Thrust", Min = 0.0, Units = "m/s2" )
        float32 _thrust{ 10.0f };
        PROPERTY( DisplayName = "Throttle Rate", Min = 0.0 )
        float32 _throttleRate{ 0.6f }; ///< 초당 스로틀 변화
        PROPERTY( DisplayName = "Climb Acceleration", Min = 0.0, Units = "m/s2" )
        float32 _climbAcceleration{ 6.0f }; ///< 콜렉티브 끝에서 중력에 더하거나 빼는 양
        PROPERTY( DisplayName = "Hover Damping", Min = 0.0 )
        float32 _hoverDamping{ 2.0f }; ///< 위아래 속도를 죽이는 빠르기(1/s) — 제자리 비행 보조. 0 이면 보조 없음
        PROPERTY( DisplayName = "Pitch Rate", Min = 0.0 )
        float32 _pitchRate{ 1.2f };
        PROPERTY( DisplayName = "Roll Rate", Min = 0.0 )
        float32 _rollRate{ 1.8f };
        PROPERTY( DisplayName = "Auto Level", Min = 0.0 )
        float32 _autoLevel{ 1.5f }; ///< 수평으로 되돌리는 빠르기(1/s). 0 이면 조종 그대로 돈다
        PROPERTY( DisplayName = "Grip Rate", Min = 0.0 )
        float32 _gripRate{ 2.0f }; ///< 고정익의 옆 · 위아래 흐름을 죽여 속도를 기수에 맞추는 빠르기(1/s)
        PROPERTY( DisplayName = "Bank Turn Rate", Min = 0.0 )
        float32 _bankTurnRate{ 0.8f }; ///< 고정익이 90 도로 기울었을 때의 선회(rad/s)

        /** @brief 조종 @p input 으로 한 걸음(@p deltaTime)의 가속 · 각속도를 냅니다. @p inoutThrottle 은 고정익의 스로틀(0..1)입니다. */
        PhysicsOutput step( const AircraftInput& input, const Axes& axes, const float3& velocity, float32 gravity, float32 deltaTime, float32& inoutThrottle ) const;
    };

    /**
     * @class AircraftComponent
     * @brief 같은 오브젝트의 `PawnComponent` · `RigidBodyComponent`(동적)를 씁니다. 좌석 · 탑승은 다른 탈것과 같습니다(`VehicleSeatComponent`).
     * @details 조종: 이동 앞뒤 = 기수(앞 = 내림, 조종간 관례), 이동 좌우 = 기울임, 위아래 의도 = 스로틀 · 콜렉티브, 아날로그 `_rudderAnalog` = 방향타.
     *          조종자가 없으면 아무것도 하지 않아 강체가 중력대로 움직입니다. PrePhysics 틱에서 준 힘은 이번 물리 프레임에 듭니다.
     */
    REFLECT( Category = "Vehicle", DisplayName = "Aircraft", Tooltip = "Control intent -> fixed wing or rotorcraft forces on the rigid body" )
    class SW_GAME_API AircraftComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PrePhysics;

        explicit AircraftComponent( GameObject& owner );
        ~AircraftComponent() override = default;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;

    private:
        /** @brief 폰의 입력 목록에서 아날로그 @p name 의 첨자를 찾습니다. 빈 이름은 nullopt, 없는 이름은 오류를 남깁니다. */
        optional<int32> findAnalogIndex( const hashed_string& name ) const;
        /** @brief 의도를 조종으로 바꿉니다. 카메라 요와 무관하게 막대를 그대로 읽습니다. */
        FUNCTION( TestCallable )
        static AircraftInput toAircraftInput( const ControlIntent& intent, const optional<int32> rudderIndex );

    private:
        PROPERTY( Category = "Vehicle", DisplayName = "Flight", Tooltip = "Fixed wing or rotorcraft tuning" )
        AircraftFlightDef _flight{};
        PROPERTY( Category = "Vehicle", DisplayName = "Rudder Analog", Tooltip = "Intent analog for the rudder or tail rotor (empty: none)" )
        hashed_string _rudderAnalog{};
        PROPERTY( Category = "Vehicle", DisplayName = "Pitch Analog", Tooltip = "Spacecraft only: intent analog for the nose" )
        hashed_string _pitchAnalog{};
        PROPERTY( Category = "Vehicle", DisplayName = "Roll Analog", Tooltip = "Spacecraft only: intent analog for the bank" )
        hashed_string _rollAnalog{};

        PROPERTY( RuntimeState, Watch = "Aircraft.Throttle", Tooltip = "Fixed wing throttle 0..1" )
        float32 _throttle{ 0.0f }; ///< 고정익의 스로틀 0..1
        PROPERTY( NoSave )
        optional<int32> _rudderIndex;
        PROPERTY( NoSave )
        optional<int32> _pitchIndex;
        PROPERTY( NoSave )
        optional<int32> _rollIndex;
    };
} // namespace sw
