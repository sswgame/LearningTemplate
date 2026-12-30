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
    } // namespace

    /** @struct SequencePlayerDevEntries @brief 시퀀스 플레이어의 감시 값입니다. */
    REFLECT()
    struct SequencePlayerDevEntries final : DevEntryExtension<SequencePlayerDevEntries, SequencePlayerComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Sequence.InputBlocked", Tooltip = "1 while the target's sequence player blocks player movement, look and game actions with the Cutscene input layer" )
        bool isBlockingPlayerInput() const { return kSequencePlayerEntryField<PlayerCutscene>.read( getTarget() ).isBlockingInput(); }
    };
} // namespace sw

#include "SequencePlayerDevEntries.cpp.gen.inl"
