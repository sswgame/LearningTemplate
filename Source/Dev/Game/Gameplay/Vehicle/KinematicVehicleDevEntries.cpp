#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/KinematicVehicleComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct KinematicVehicleDevEntries
     * @brief `KinematicVehicleComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct KinematicVehicleDevEntries final : DevEntryExtension<KinematicVehicleDevEntries, KinematicVehicleComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Vehicle.RailDistance", Tooltip = "Distance (m) the kinematic vehicle on target has run along its rail" )
        float32 getRailDistance() const { return getTarget().getMotor().getRailDistance(); }
    };
} // namespace sw

#include "KinematicVehicleDevEntries.cpp.gen.inl"
