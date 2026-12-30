#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleLampComponent.h"

#include "Foundation/Reflection/ReflectedFieldRead.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct VehicleLampDevEntries
     * @brief `VehicleLampComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct VehicleLampDevEntries final : DevEntryExtension<VehicleLampDevEntries, VehicleLampComponent>
    {
        REFLECT_BODY();

        /** @brief 지금 켜져 있으면 true 입니다(방향지시등의 깜빡임은 켜진 것으로 친다). */
        FUNCTION( Watch = "Vehicle.LampLit", Tooltip = "The lamp on target is lit" )
        bool isLit() const { return ReflectedFieldRead::read<bool>( getTarget(), "_bLit" ); }
    };
} // namespace sw

#include "VehicleLampDevEntries.cpp.gen.inl"
