/**
 * @file ReplayWatches.cpp
 * @brief 리플레이 재생의 자동화 감시 값 `Replay.PlaybackTick` 입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Engine/Automation/Watch/AutomationWatchRegistry.h"

#include "GameFramework/Runtime/Character/Replay/ReplayPlayer.h"
#include "GameFramework/Runtime/Character/Replay/ReplaySubsystem.h"
#include "GameFramework/Runtime/Foundation/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        /** @brief 감시 값 `Replay.PlaybackTick` 입니다. 트는 기록의 시작 틱부터 센 지금 틱이고(`replay.seek 0s` 뒤 0), 틀고 있지 않으면 값이 없습니다. */
        [[nodiscard]] bool readReplayPlaybackTick( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const ReplaySubsystem* const pReplay = game::findSubsystem<ReplaySubsystem>();
            const ReplayPlayer* const    pPlayer = pReplay != nullptr ? pReplay->findPlayer() : nullptr;
            if ( pPlayer == nullptr )
                return false;
            outValue = static_cast<float64>( pPlayer->getTick() - pPlayer->getFirstTick() );
            return true;
        }
    } // namespace

    SW_AUTOMATION_WATCH( replayPlaybackTick, "Replay.PlaybackTick", "Tick of the playing replay counted from its recording start (no value when nothing plays)", &readReplayPlaybackTick, Simulation );
} // namespace sw
