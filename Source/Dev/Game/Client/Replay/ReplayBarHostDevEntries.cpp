#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Client/Replay/ReplayBarHostSubsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kReplayBarHostField{};
        template <>
        constexpr PrivateField<&ReplayBarHostSubsystem::_bar> kReplayBarHostField<struct Bar>{};
    } // namespace

    /**
     * @struct ReplayBarHostDevEntries
     * @brief `ReplayBarHostSubsystem` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct ReplayBarHostDevEntries final : DevEntryExtension<ReplayBarHostDevEntries, ReplayBarHostSubsystem>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Replay.BarOpen", Tooltip = "1 while the replay bar is open over a playing replay, else 0" )
        bool isBarOpen() const { return kReplayBarHostField<Bar>.read( getTarget() ).isOpen(); }
    };
} // namespace sw

#include "ReplayBarHostDevEntries.cpp.gen.inl"
