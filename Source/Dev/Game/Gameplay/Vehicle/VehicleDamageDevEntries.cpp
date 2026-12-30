#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleDamageComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct VehicleDamageDevEntries
     * @brief `VehicleDamageComponent` 의 개발 명령입니다. 하는 일은 그 형식의 공개 함수에 있다.
     */
    REFLECT()
    struct VehicleDamageDevEntries final : DevEntryExtension<VehicleDamageDevEntries, VehicleDamageComponent>
    {
        REFLECT_BODY();

        [[nodiscard]] FUNCTION( DevCommand = "vehicle.damage", Tooltip = "Damage the named part of the vehicle on the object" )
        bool damagePart( const hashed_string& partName, float32 amount ) { return getTarget().damagePart( partName, amount ); }
    };
} // namespace sw

#include "VehicleDamageDevEntries.cpp.gen.inl"
