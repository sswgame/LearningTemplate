#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Casual/HideSeek/Component/HideSeekViewComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kHideSeekViewField{};
        template <>
        constexpr PrivateField<&HideSeekViewComponent::_brush> kHideSeekViewField<struct Brush>{};
    } // namespace

    /**
     * @struct HideSeekViewDevEntries
     * @brief `HideSeekViewComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct HideSeekViewDevEntries final : DevEntryExtension<HideSeekViewDevEntries, HideSeekViewComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "HideSeek.BrushRed", Tooltip = "Red of the color picked by the eyedropper on target" )
        float32 getBrushRed() const { return kHideSeekViewField<Brush>.read( getTarget() )._x; }
    };
} // namespace sw

#include "HideSeekViewDevEntries.cpp.gen.inl"
