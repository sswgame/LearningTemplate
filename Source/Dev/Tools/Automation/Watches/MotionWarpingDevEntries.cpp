#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Animation/Component/MotionWarpingComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kMotionWarpingEntryField{};
        template <>
        constexpr PrivateField<&MotionWarpingComponent::_listWindow> kMotionWarpingEntryField<struct WarpWindowList>{};
    } // namespace

    /** @struct MotionWarpingDevEntries @brief 모션 워핑의 감시 값입니다. */
    REFLECT()
    struct MotionWarpingDevEntries final : DevEntryExtension<MotionWarpingDevEntries, MotionWarpingComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "MotionWarping.OpenWindows", Tooltip = "Warp windows open on the first motion warping component" )
        uint32 getOpenWindowCount() const { return static_cast<uint32>( kMotionWarpingEntryField<WarpWindowList>.read( getTarget() ).size() ); }
    };
} // namespace sw

#include "MotionWarpingDevEntries.cpp.gen.inl"
