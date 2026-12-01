/**
 * @file ReplayWatches.cpp
 * @brief 리플레이 세션(`ReplaySubsystem`)의 자동화 감시 값입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 * @details 시나리오가 `replay.record` · `replay.play` 뒤에 기록 · 재생이 끝나기를 조건으로 기다린다(`<WaitUntil watch="Replay.Playing" equals="0"/>`).
 *          갈라짐은 재생이 멈추며 남기는 오류 로그(`Replay.Diverged`)로 본다.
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
        struct ReplayWatchesInternal
        {
            /** @brief 감시 값 `Replay.Recording` 입니다. 기록 중이면 1 입니다. */
            [[nodiscard]] static bool readRecording( const GameObjectManager* pManager, float64& outValue )
            {
                (void)pManager;
                const ReplaySubsystem* const pReplay = game::findSubsystem<ReplaySubsystem>();
                if ( pReplay == nullptr )
                    return false;
                outValue = pReplay->isRecording() ? 1.0 : 0.0;
                return true;
            }

            /** @brief 감시 값 `Replay.Playing` 입니다. 틀고 있으면 1 이고, 끝 · 갈라짐 · 장면 바뀜으로 멈추면 0 입니다. */
            [[nodiscard]] static bool readPlaying( const GameObjectManager* pManager, float64& outValue )
            {
                (void)pManager;
                const ReplaySubsystem* const pReplay = game::findSubsystem<ReplaySubsystem>();
                if ( pReplay == nullptr )
                    return false;
                outValue = pReplay->isPlaying() ? 1.0 : 0.0;
                return true;
            }

            /** @brief 감시 값 `Replay.Seeking` 입니다. 트는 기록을 탐색하는 중이면 1 입니다. */
            [[nodiscard]] static bool readSeeking( const GameObjectManager* pManager, float64& outValue )
            {
                (void)pManager;
                const ReplaySubsystem* const pReplay = game::findSubsystem<ReplaySubsystem>();
                if ( pReplay == nullptr )
                    return false;
                const ReplayPlayer* const pPlayer = pReplay->findPlayer();
                outValue                          = pPlayer != nullptr && pPlayer->isSeeking() ? 1.0 : 0.0;
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_WATCH( replayRecording, "Replay.Recording", "1 while the running game records a replay (replay.record)", &ReplayWatchesInternal::readRecording, Simulation );
    SW_AUTOMATION_WATCH( replayPlaying, "Replay.Playing", "1 while a replay plays into the active scene; 0 once it reached its end, diverged or lost its scene", &ReplayWatchesInternal::readPlaying, Simulation );
    SW_AUTOMATION_WATCH( replaySeeking, "Replay.Seeking", "1 while the playing replay seeks to a tick", &ReplayWatchesInternal::readSeeking, Simulation );
} // namespace sw
