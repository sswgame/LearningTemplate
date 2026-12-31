#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Engine/World/Significance/Component/SignificanceComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @struct SignificanceDevEntries @brief 중요도의 감시 값입니다. */
    REFLECT()
    struct SignificanceDevEntries final : DevEntryExtension<SignificanceDevEntries, SignificanceComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Significance.Tier", Tooltip = "Significance tier of the object (0 = full rate)" )
        uint32 getTier() const { return getTarget().getTier(); }
    };
} // namespace sw

#include "SignificanceDevEntries.cpp.gen.inl"
