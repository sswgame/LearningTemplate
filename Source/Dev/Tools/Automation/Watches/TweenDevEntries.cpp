#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Gameplay/Sequencer/TweenComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kTweenEntryField{};
        template <>
        constexpr PrivateField<&TweenComponent::_listActive> kTweenEntryField<struct ActiveTweenList>{};
    } // namespace

    /** @struct TweenDevEntries @brief 트윈의 감시 값입니다. */
    REFLECT()
    struct TweenDevEntries final : DevEntryExtension<TweenDevEntries, TweenComponent>
    {
        REFLECT_BODY();

        /** @brief 지금 도는(지연 중 포함) 트윈 수입니다. */
        FUNCTION( Watch = "Tween.ActiveCount", Tooltip = "Tweens running or waiting on the target" )
        uint32 getActiveCount() const { return static_cast<uint32>( kTweenEntryField<ActiveTweenList>.read( getTarget() ).size() ); }
    };
} // namespace sw

#include "TweenDevEntries.cpp.gen.inl"
