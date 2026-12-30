#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Gameplay/Survival/VisionConeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kVisionConeField{};
        template <>
        constexpr PrivateField<&VisionConeComponent::_hiddenCount> kVisionConeField<struct HiddenCount>{};
    } // namespace

    /**
     * @struct VisionConeDevEntries
     * @brief `VisionConeComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct VisionConeDevEntries final : DevEntryExtension<VisionConeDevEntries, VisionConeComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Vision.HiddenCount", Tooltip = "Threats hidden by the view cone" )
        int32 getHiddenCount() const { return kVisionConeField<HiddenCount>.read( getTarget() ); }
    };
} // namespace sw

#include "VisionConeDevEntries.cpp.gen.inl"
