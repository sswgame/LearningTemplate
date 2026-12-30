#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Game/Framework/Runtime/Gameplay/Population/PopulationComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct PopulationDevEntries
     * @brief `PopulationComponent` 의 감시 값입니다. 값은 그 형식의 공개 함수가 낸다.
     */
    REFLECT()
    struct PopulationDevEntries final : DevEntryExtension<PopulationDevEntries, PopulationComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Population.Crowd", Tooltip = "Pedestrians the Population component on target keeps now" )
        int32 getCrowdCount() const { return getTarget().getCrowdCount(); }
        FUNCTION( Watch = "Population.Traffic", Tooltip = "Traffic cars the Population component on target keeps now" )
        int32 getTrafficCount() const { return getTarget().getTrafficCount(); }
    };
} // namespace sw

#include "PopulationDevEntries.cpp.gen.inl"
