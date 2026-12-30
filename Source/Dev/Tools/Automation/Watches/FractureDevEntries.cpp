#include "pch.h"

#include "Dev/Engine/Data/Reflection/DevEntryExtension.h"
#include "Dev/Engine/World/Destruction/FractureBodyCount.h"

#include "Engine/World/Destruction/Fracture/FractureBaseComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @struct FractureDevEntries @brief 파괴물의 감시 값입니다. */
    REFLECT()
    struct FractureDevEntries final : DevEntryExtension<FractureDevEntries, FractureBaseComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Fracture.DynamicBodies", Tooltip = "Flying piece bodies of the fracture component on target" )
        uint32 getDynamicBodyCount() const { return FractureBodyCount::count( getTarget() )._dynamic; }
        FUNCTION( Watch = "Fracture.StaticBodies", Tooltip = "Static bodies of the pieces still anchored on the fracture component on target" )
        uint32 getStaticBodyCount() const { return FractureBodyCount::count( getTarget() )._static; }
    };
} // namespace sw

#include "FractureDevEntries.cpp.gen.inl"
