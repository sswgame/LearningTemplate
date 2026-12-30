#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Character/Combat/FlashReactionComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kFlashReactionField{};
        template <>
        constexpr PrivateField<&FlashReactionComponent::_blindness> kFlashReactionField<struct Blindness>{};
        template <>
        constexpr PrivateField<&FlashReactionComponent::_deafness> kFlashReactionField<struct Deafness>{};
        template <>
        constexpr PrivateField<&FlashReactionComponent::_screenWeight> kFlashReactionField<struct ScreenWeight>{};
    } // namespace

    /**
     * @struct FlashReactionDevEntries
     * @brief `FlashReactionComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct FlashReactionDevEntries final : DevEntryExtension<FlashReactionDevEntries, FlashReactionComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Flash.Blindness", Tooltip = "Flash blindness of the target object (0..1)" )
        float32 getBlindness() const { return kFlashReactionField<Blindness>.read( getTarget() ); }
        FUNCTION( Watch = "Flash.Deafness", Tooltip = "Bang deafness of the target object (0..1)" )
        float32 getDeafness() const { return kFlashReactionField<Deafness>.read( getTarget() ); }
        FUNCTION( Watch = "Flash.ScreenWeight", Tooltip = "White-out weight on the screen of the target object after the photosensitivity setting (0..1)" )
        float32 getScreenWeight() const { return kFlashReactionField<ScreenWeight>.read( getTarget() ); }
    };
} // namespace sw

#include "FlashReactionDevEntries.cpp.gen.inl"
