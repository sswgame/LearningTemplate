#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Engine/World/Character/Hit/RagdollComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @struct RagdollDevEntries @brief 래그돌의 감시 값입니다. */
    REFLECT()
    struct RagdollDevEntries final : DevEntryExtension<RagdollDevEntries, RagdollComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Ragdoll.State", Tooltip = "Ragdoll state of the object on target (Animated, Ragdoll, Partial, BlendingBack)" )
        RagdollState getState() const { return getTarget().getState(); }
    };
} // namespace sw

#include "RagdollDevEntries.cpp.gen.inl"
