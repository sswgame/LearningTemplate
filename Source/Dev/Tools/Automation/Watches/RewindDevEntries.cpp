#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Gameplay/Time/RewindComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kRewindEntryField{};
        template <>
        constexpr PrivateField<&RewindComponent::_history> kRewindEntryField<struct RecordedHistory>{};
        template <>
        constexpr PrivateField<&RewindComponent::_sinceRecord> kRewindEntryField<struct SinceRecord>{};
    } // namespace

    /** @struct RewindDevEntries @brief 되감기의 감시 값입니다. */
    REFLECT()
    struct RewindDevEntries final : DevEntryExtension<RewindDevEntries, RewindComponent>
    {
        REFLECT_BODY();

        /** @brief 지금 되감을 수 있는 시간(초)입니다(기록의 길이와 마지막 기록 뒤에 흐른 시간). */
        FUNCTION( Watch = "Rewind.RecordedSeconds", Tooltip = "Seconds that can be rewound right now" )
        float32 getElapsedRecordedSeconds() const
        {
            const Duration recorded = kRewindEntryField<RecordedHistory>.read( getTarget() ).getLength() + kRewindEntryField<SinceRecord>.read( getTarget() );
            return recorded.toSecondsFloat32();
        }
    };
} // namespace sw

#include "RewindDevEntries.cpp.gen.inl"
