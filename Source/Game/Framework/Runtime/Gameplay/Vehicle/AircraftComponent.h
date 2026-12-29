/**
 * @file AircraftComponent.h
 * @brief 조종 의도를 항공기(강체)의 힘 · 각속도로 바꾸는 컴포넌트입니다. 비행 계산은 `AircraftFlightDef.h` 입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/AircraftFlightDef.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct ControlIntent;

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

        /** @brief 지금 대기 속력(m/s)입니다. */
        FUNCTION( Watch = "Aircraft.Airspeed", Tooltip = "Speed of the aircraft body in m/s" )
        float32 getAirspeed() const;

    private:
        friend struct AircraftComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 폰의 입력 목록에서 아날로그 @p name 의 첨자를 찾습니다. 빈 이름은 nullopt, 없는 이름은 오류를 남깁니다. */
        optional<int32> findAnalogIndex( const hashed_string& name ) const;
        /** @brief 의도를 조종으로 바꿉니다. 카메라 요와 무관하게 막대를 그대로 읽습니다. */
        static AircraftInput toAircraftInput( const ControlIntent& intent, const optional<int32>& rudderIndex );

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
        PROPERTY( Transient )
        optional<int32> _rudderIndex;
        PROPERTY( Transient )
        optional<int32> _pitchIndex;
        PROPERTY( Transient )
        optional<int32> _rollIndex;
    };
} // namespace sw
