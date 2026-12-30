#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Engine/World/Environment/Fog/SmokeCloudComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @struct SmokeCloudDevEntries @brief 연막의 감시 값입니다. */
    REFLECT()
    struct SmokeCloudDevEntries final : DevEntryExtension<SmokeCloudDevEntries, SmokeCloudComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Smoke.HoleCount", Tooltip = "Holes currently punched in the smoke cloud" )
        uint32 getHoleCount() const { return static_cast<uint32>( getTarget().getHoles().size() ); }
    };
} // namespace sw

#include "SmokeCloudDevEntries.cpp.gen.inl"
