#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/TrafficLaneComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct TrafficLaneDevEntries
     * @brief `TrafficLaneComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct TrafficLaneDevEntries final : DevEntryExtension<TrafficLaneDevEntries, TrafficLaneComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Traffic.Light", Tooltip = "Signal of the lane on target: 0 green, 1 yellow, 2 red" )
        int32 getLightNumber() const { return static_cast<int32>( getTarget().getLight() ); }
    };
} // namespace sw

#include "TrafficLaneDevEntries.cpp.gen.inl"
