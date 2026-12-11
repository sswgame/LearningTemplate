/**
 * @file ReplayWatches.cpp
 * @brief 리플레이의 자동화 감시 값 `Replay.PlaybackTick` 입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 * @details 틀고 있지 않으면 값이 없어야 해서 반사 감시 값(`FUNCTION( Watch )` 은 늘 값을 낸다)으로 옮기지 않는다. 기록 · 재생 상태 값(`Replay.Recording` 등)은 `ReplaySubsystem` 의 `FUNCTION( Watch )` 다.
 */
#include "pch.h"

#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Replay/ReplayPlayer.h"
#include "Game/Framework/Runtime/Character/Replay/ReplaySubsystem.h"

namespace sw
{
    namespace
    {
        /** @brief 감시 값 `Replay.PlaybackTick` 입니다. 트는 기록의 시작 틱부터 센 지금 틱이고(`replay.seek 0s` 뒤 0), 틀고 있지 않으면 값이 없습니다. */
        [[nodiscard]] bool tryGetReplayPlaybackTick( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const ReplaySubsystem* const pReplay = game::findSubsystem<ReplaySubsystem>();
            const ReplayPlayer* const    pPlayer = pReplay != nullptr ? pReplay->findPlayer() : nullptr;
            if ( pPlayer == nullptr )
                return false;
            outValue = static_cast<float64>( pPlayer->getTick() - pPlayer->getFirstTick() );
            return true;
        }
    } // namespace

    SW_AUTOMATION_WATCH( replayPlaybackTick, "Replay.PlaybackTick", "Tick of the playing replay counted from its recording start (no value when nothing plays)", &tryGetReplayPlaybackTick, Simulation );
} // namespace sw
