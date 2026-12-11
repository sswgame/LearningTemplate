/**
 * @file ReplayWatches.cpp
 * @brief 리플레이의 자동화 감시 값 `Replay.PlaybackTick` · `Replay.Recording` · `Replay.RecordedTicks` · `Replay.Playing` · `Replay.Seeking` · `Replay.FreeCamera` 입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 * @details 시나리오가 `<ReplayStartRecording>` · `<ReplayStartPlayback>` 뒤에 기록 길이 · 재생 상태를 조건으로 기다린다(`<WaitUntil watch="Replay.RecordedTicks" atLeast="30"/>`).
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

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

        /** @brief 감시 값 `Replay.Recording` 입니다. 기록 중이면 1, 아니면 0 입니다(킬캠 중에도 1, 게임 인스턴스가 없으면 값이 없다). */
        [[nodiscard]] bool tryGetReplayRecording( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const ReplaySubsystem* const pReplay = game::findSubsystem<ReplaySubsystem>();
            if ( pReplay == nullptr )
                return false;
            outValue = pReplay->isRecording() ? 1.0 : 0.0;
            return true;
        }

        /** @brief 감시 값 `Replay.RecordedTicks` 입니다. 기록을 시작한 뒤 돈 조종 틱 수이고, 기록 중이 아니면 0 입니다(게임 인스턴스가 없으면 값이 없다). */
        [[nodiscard]] bool tryGetReplayRecordedTicks( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const ReplaySubsystem* const pReplay = game::findSubsystem<ReplaySubsystem>();
            if ( pReplay == nullptr )
                return false;
            outValue = static_cast<float64>( pReplay->getRecordedTickCount() );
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
    SW_AUTOMATION_WATCH( replayRecordedTicks, "Replay.RecordedTicks", "Control ticks recorded since the replay recording started (0 when not recording)", &tryGetReplayRecordedTicks, Simulation );
    SW_AUTOMATION_WATCH( replayPlaying, "Replay.Playing", "1 while a replay or a killcam plays, else 0", &tryGetReplayPlaying, Simulation );
    SW_AUTOMATION_WATCH( replaySeeking, "Replay.Seeking", "1 while the playing replay seeks to a tick", &readReplaySeeking, Simulation );
    SW_AUTOMATION_WATCH( replayFreeCamera, "Replay.FreeCamera", "1 while the playing replay looks through its free camera, else 0", &readReplayFreeCamera, Simulation );
} // namespace sw
