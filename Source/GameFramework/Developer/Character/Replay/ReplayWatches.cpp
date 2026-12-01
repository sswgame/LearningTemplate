/**
 * @file ReplayWatches.cpp
 * @brief 리플레이의 자동화 감시 값 `Replay.PlaybackTick` · `Replay.Recording` · `Replay.Playing` · `Replay.Seeking` · `Replay.FreeCamera` 입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 * @details 시나리오가 `replay.record` · `replay.play` 뒤에 기록 · 재생이 끝나기를 조건으로 기다린다(`<WaitUntil watch="Replay.Playing" equals="0"/>`).
 */
#include "pch.h"

#include "GameFramework/Runtime/Character/Replay/ReplayPlayer.h"
#include "GameFramework/Runtime/Character/Replay/ReplaySubsystem.h"
#include "GameFramework/Runtime/Foundation/Subsystem/GameSubsystems.h"

#include "EngineDev/Automation/AutomationWatchRegistration.h"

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

        /** @brief 감시 값 `Replay.Recording` 입니다. 기록 중이면 1, 아니면 0 입니다(킬캠 중에도 1, 게임 인스턴스가 없으면 값이 없다). */
        [[nodiscard]] bool tryGetReplayRecording( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const ReplaySubsystem* const pReplay = game::findSubsystem<ReplaySubsystem>();
            if ( pReplay == nullptr )
                return false;
            outValue = pReplay->isRecording() ? 1.0 : 0.0;
            return true;
        }

        /** @brief 감시 값 `Replay.Playing` 입니다. 재생 · 킬캠을 틀고 있으면 1, 아니면 0 입니다(게임 인스턴스가 없으면 값이 없다). */
        [[nodiscard]] bool tryGetReplayPlaying( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const ReplaySubsystem* const pReplay = game::findSubsystem<ReplaySubsystem>();
            if ( pReplay == nullptr )
                return false;
            outValue = pReplay->isPlaying() ? 1.0 : 0.0;
            return true;
        }

        /** @brief 감시 값 `Replay.Seeking` 입니다. 트는 기록을 탐색하는 중이면 1, 아니면 0 입니다(게임 인스턴스가 없으면 값이 없다). */
        [[nodiscard]] bool readReplaySeeking( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const ReplaySubsystem* const pReplay = game::findSubsystem<ReplaySubsystem>();
            if ( pReplay == nullptr )
                return false;
            const ReplayPlayer* const pPlayer = pReplay->findPlayer();
            outValue                          = pPlayer != nullptr && pPlayer->isSeeking() ? 1.0 : 0.0;
            return true;
        }

        /** @brief 감시 값 `Replay.FreeCamera` 입니다. 재생 중에 자유 시점을 켰으면 1, 아니면 0 입니다(게임 인스턴스가 없으면 값이 없다). */
        [[nodiscard]] bool readReplayFreeCamera( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const ReplaySubsystem* const pReplay = game::findSubsystem<ReplaySubsystem>();
            if ( pReplay == nullptr )
                return false;
            outValue = pReplay->isFreeCamera() ? 1.0 : 0.0;
            return true;
        }
    } // namespace

    SW_AUTOMATION_WATCH( replayPlaybackTick, "Replay.PlaybackTick", "Tick of the playing replay counted from its recording start (no value when nothing plays)", &tryGetReplayPlaybackTick, Simulation );
    SW_AUTOMATION_WATCH( replayRecording, "Replay.Recording", "1 while a replay is being recorded (also during a killcam), else 0", &tryGetReplayRecording, Simulation );
    SW_AUTOMATION_WATCH( replayPlaying, "Replay.Playing", "1 while a replay or a killcam plays, else 0", &tryGetReplayPlaying, Simulation );
    SW_AUTOMATION_WATCH( replaySeeking, "Replay.Seeking", "1 while the playing replay seeks to a tick", &readReplaySeeking, Simulation );
    SW_AUTOMATION_WATCH( replayFreeCamera, "Replay.FreeCamera", "1 while the playing replay looks through its free camera, else 0", &readReplayFreeCamera, Simulation );
} // namespace sw
