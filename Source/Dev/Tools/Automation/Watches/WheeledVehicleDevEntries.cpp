#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/World/Physics/Component/WheeledVehicleComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kWheeledVehicleEntryField{};
        template <>
        constexpr PrivateField<&WheeledVehicleComponent::_state> kWheeledVehicleEntryField<struct VehicleState>{};
    } // namespace

    /** @struct WheeledVehicleDevEntries @brief 물리 차의 감시 값입니다. */
    REFLECT()
    struct WheeledVehicleDevEntries final : DevEntryExtension<WheeledVehicleDevEntries, WheeledVehicleComponent>
    {
        REFLECT_BODY();

        /** @brief 마지막 물리 프레임에 땅에 닿은 바퀴 수입니다(차가 아직 서지 않았으면 0). */
        FUNCTION( Watch = "Vehicle.GroundedWheels", Tooltip = "Wheels of the physics car on target that touch the ground" )
        uint32 countGroundedWheels() const { return kWheeledVehicleEntryField<VehicleState>.read( getTarget() )._groundedWheelCount; }
        FUNCTION( Watch = "Vehicle.Gear", Tooltip = "Gear of the physics car on target (0 neutral, negative reverse)" )
        int32 getGear() const { return kWheeledVehicleEntryField<VehicleState>.read( getTarget() )._gear; }
    };
} // namespace sw

#include "WheeledVehicleDevEntries.cpp.gen.inl"
