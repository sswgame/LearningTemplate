#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Gameplay/Sequencer/SequencePlayerComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kSequencePlayerEntryField{};
        template <>
        constexpr PrivateField<&SequencePlayerComponent::_cutscene> kSequencePlayerEntryField<struct PlayerCutscene>{};
        template <>
        constexpr PrivateField<&SequencePlayerComponent::_player> kSequencePlayerEntryField<struct TimelinePlayer>{};
    } // namespace

    /** @struct SequencePlayerDevEntries @brief 시퀀스 플레이어의 감시 값입니다. */
    REFLECT()
    struct SequencePlayerDevEntries final : DevEntryExtension<SequencePlayerDevEntries, SequencePlayerComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Sequence.InputBlocked", Tooltip = "1 while the target's sequence player blocks player movement, look and game actions with the Cutscene input layer" )
        bool isBlockingPlayerInput() const { return kSequencePlayerEntryField<PlayerCutscene>.read( getTarget() ).isBlockingInput(); }
        FUNCTION( Watch = "Sequence.Reversed", Tooltip = "1 while the target's sequence plays backwards (negative rate or a ping-pong turn)" )
        bool isReversed() const { return kSequencePlayerEntryField<TimelinePlayer>.read( getTarget() ).isReversed(); }
        FUNCTION( Watch = "Sequence.PlayRate", Tooltip = "Play rate applied to the target's sequence player now (fast forward included; negative plays backwards)" )
        float32 getEffectivePlayRate() const { return kSequencePlayerEntryField<TimelinePlayer>.read( getTarget() ).getPlayRate(); }
    };
} // namespace sw

#include "SequencePlayerDevEntries.cpp.gen.inl"
