#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/VehiclePartComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct VehiclePartDevEntries
     * @brief `VehiclePartComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct VehiclePartDevEntries final : DevEntryExtension<VehiclePartDevEntries, VehiclePartComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Vehicle.PartStage", Tooltip = "Damage stage of the vehicle part on target: 0 intact, 1 dented, 2 broken" )
        int32 getStageNumber() const { return static_cast<int32>( getTarget().getStage() ); }
    };
} // namespace sw

#include "VehiclePartDevEntries.cpp.gen.inl"
