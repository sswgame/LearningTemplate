/**
 * @file VehicleLampControlComponent.h
 * @brief 차 한 대의 램프 상태입니다. 같은 오브젝트의 차(바퀴 차 · 키네마틱 차)의 운전 입력 · 속도, 시각, 날씨로 매 프레임 램프 깃발을 정합니다.
 *        램프 오브젝트(`VehicleLampComponent`, 차의 자식)가 이 깃발을 읽어 켜고 끕니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Game/Framework/Runtime/Base/GameMode/GameComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleLamp.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class VehicleLampControlComponent
     * @brief 램프 깃발을 정하는 컴포넌트입니다. 규칙은 `VehicleLampInput::computeFlags` 이고 여기는 입력을 모읍니다.
     * @details 어두움은 게임 모드의 시각(`ITimeOfDaySource`, 없으면 밤으로 치지 않는다)과 날씨의 젖음(`wetness`)으로 정한다. 점광 · 스폿은 게임 카메라에서
     *          `_lightDistance` 안의 차만 켠다(발광 메시는 늘 켠다).
     */
    REFLECT( Category = "Vehicle", DisplayName = "Vehicle Lamp Control", Tooltip = "Decides the lamp flags of the vehicle on this object" )
    class SW_GAME_API VehicleLampControlComponent : public GameComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate; ///< 차(PrePhysics · 물리 프레임)가 상태를 정한 뒤에 읽는다

        explicit VehicleLampControlComponent( GameObject& owner );
        ~VehicleLampControlComponent() override = default;

        void onTick( TickContext& context ) override;

        /** @brief 지금 켜야 할 램프 깃발(`VehicleLampInput::toVehicleLampFlag` 의 합)입니다. */
        FUNCTION( Watch = "Vehicle.Lamps", Tooltip = "Lamp flags of the vehicle on target: headlight 1, tail 2, brake 4, reverse 8, left 16, right 32" )
        uint32 getLampFlags() const { return _lampFlags; }
        /** @brief 빛(점광 · 스폿)까지 켤 만큼 카메라에 가까우면 true 입니다. */
        bool isLightSourceEnabled() const { return _bLightSource == SW_TRUE; }
        /** @brief 방향지시를 정합니다(−1 왼쪽, 1 오른쪽, 0 자동). */
        void setTurnIntent( int32 turnIntent ) { _turnIntent = turnIntent; }
        /** @brief 비상등을 켜고 끕니다. */
        void setHazard( bool bHazard ) { _bHazard = bHazard ? SW_TRUE : SW_FALSE; }

    private:
        /** @brief 시각이나 날씨가 어두우면 true 입니다. */
        bool isDark( TickContext& context ) const;

    private:
        PROPERTY( Category = "Lamps", DisplayName = "Night Start Hour", Min = 0.0, Max = 24.0 )
        float32 _nightStartHour{ 19.0f };
        PROPERTY( Category = "Lamps", DisplayName = "Night End Hour", Min = 0.0, Max = 24.0 )
        float32 _nightEndHour{ 6.0f };
        PROPERTY( Category = "Lamps", DisplayName = "Wetness Threshold", Min = 0.0, Max = 1.0, Tooltip = "Weather wetness above this turns the headlights on" )
        float32 _wetnessThreshold{ 0.3f };
        PROPERTY( Category = "Lamps", DisplayName = "Light Distance", Min = 0.0, Tooltip = "Light sources are lit only within this distance of the game camera", Units = m )
        float32 _lightDistance{ 60.0f };

        PROPERTY( Transient )
        uint32 _lampFlags{ 0 };
        PROPERTY( RuntimeState )
        int32 _turnIntent{ 0 };
        PROPERTY( Category = "Lamps", DisplayName = "Hazard" )
        uint8 _bHazard : 1;
        PROPERTY( Transient )
        uint8                  _bLightSource : 1;
        [[maybe_unused]] uint8 _reserved     : 6;
    };
} // namespace sw
