#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Gameplay/Dialogue/VoiceLogComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kVoiceLogField{};
        template <>
        constexpr PrivateField<&VoiceLogComponent::_playCount> kVoiceLogField<struct PlayCount>{};
    } // namespace

    /**
     * @struct VoiceLogDevEntries
     * @brief `VoiceLogComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct VoiceLogDevEntries final : DevEntryExtension<VoiceLogDevEntries, VoiceLogComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "VoiceLog.PlayCount", Tooltip = "How many times the target log was played" )
        uint32 getPlayCount() const { return kVoiceLogField<PlayCount>.read( getTarget() ); }
    };
} // namespace sw

#include "VoiceLogDevEntries.cpp.gen.inl"
