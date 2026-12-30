#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Game/Framework/Runtime/Character/Replay/ReplayPlayer.h"
#include "Game/Framework/Runtime/Character/Replay/ReplaySubsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct ReplayDevEntries
     * @brief `ReplaySubsystem` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct ReplayDevEntries final : DevEntryExtension<ReplayDevEntries, ReplaySubsystem>
    {
        REFLECT_BODY();

        /** @brief 트는 기록을 탐색하는 중이면 true 입니다(`ReplayPlayer::isSeeking`). 틀고 있지 않으면 false 입니다. */
        FUNCTION( Watch = "Replay.Seeking", Tooltip = "1 while the playing replay seeks to a tick" )
        bool isSeeking() const
        {
            const ReplayPlayer* const pPlayer = getTarget().findPlayer();
            return pPlayer != nullptr && pPlayer->isSeeking();
        }
        /** @brief 트는 기록의 시작 틱부터 센 지금 틱입니다(`replay.seek 0s` 뒤 0). 틀고 있지 않으면 값이 없다. */
        FUNCTION( Watch = "Replay.PlaybackTick", Tooltip = "Tick of the playing replay counted from its recording start (no value when nothing plays)" )
        optional<uint32> findPlaybackTick() const
        {
            const ReplayPlayer* const pPlayer = getTarget().findPlayer();
            if ( pPlayer == nullptr )
                return nullopt;
            return pPlayer->getTick() - pPlayer->getFirstTick();
        }
    };
} // namespace sw

#include "ReplayDevEntries.cpp.gen.inl"
