#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/TrafficVehicleComponent.h"

#include "Foundation/Reflection/ReflectedFieldRead.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct TrafficVehicleDevEntries
     * @brief `TrafficVehicleComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct TrafficVehicleDevEntries final : DevEntryExtension<TrafficVehicleDevEntries, TrafficVehicleComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Traffic.Far", Tooltip = "The traffic car on target only advances along its lane" )
        bool isFar() const { return ReflectedFieldRead::read<bool>( getTarget(), "_bFar" ); }
    };
} // namespace sw

#include "TrafficVehicleDevEntries.cpp.gen.inl"
