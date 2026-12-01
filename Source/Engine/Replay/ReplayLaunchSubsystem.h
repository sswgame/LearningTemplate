/**
 * @file ReplayLaunchSubsystem.h
 * @brief 명령줄의 리플레이 요청(`-replay` · `-replayRecord` · `-replayExit`)을 기동 때 한 번 읽어 둔 값입니다(서비스 범위 서브시스템).
 * @details 명령줄은 호스트만 보므로(`CommandLine` 칸이 HostOnly) 게임의 리플레이 세션(`ReplaySubsystem`)은 이 값을 읽고, 첫 씬이 서면 요청을 건다.
 *          서로 어긋난 인자(재생과 기록을 함께, 재생 없이 `-replayExit`)는 여기서 기동을 멈춘다. 파일 내용(잘림 · 판 · 크기)은 읽는 쪽(`ReplayFile::readFile`)이 본다.
 *          언리얼은 `-demorec=` · `-demoplay=` 를 `UGameInstance` 가 읽어 `UReplaySubsystem` 에 넘기는 자리다.
 */
#pragma once
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

namespace sw
{
    /**
     * @class ReplayLaunchSubsystem
     * @brief 기동 인자로 받은 리플레이 재생 · 기록 요청입니다. 파일 머리말 참고. 게임 스레드에서 읽는다.
     */
    class SW_API ReplayLaunchSubsystem final : public Subsystem
    {
    public:
        static constexpr const utf8* kSubsystemName = "ReplayLaunchSubsystem";

        ReplayLaunchSubsystem();

        /** @brief 명령줄을 읽습니다. 어긋난 인자면 오류를 남기고 실패입니다. */
        SubsystemInitResult initializeSubsystem() override;
        void                shutdownSubsystem() override {}
        const utf8*         getSubsystemName() const override { return kSubsystemName; }

        /** @brief 틀 리플레이 파일입니다. 요청이 없으면 빈 경로입니다. */
        const AbsolutePath& getPlayPath() const { return _playPath; }
        /** @brief 기록해 쓸 리플레이 파일입니다. 요청이 없으면 빈 경로입니다. */
        const AbsolutePath& getRecordPath() const { return _recordPath; }
        /** @brief 재생이 끝나면 프로세스를 끝낸다(`-replayExit`). */
        bool shouldExitAfterPlay() const { return _bExitAfterPlay; }

    private:
        AbsolutePath _playPath;
        AbsolutePath _recordPath;
        uint8        _bExitAfterPlay : 1;

        SW_SUBSYSTEM_SLOT( ReplayLaunchSubsystem, Required );
    };
} // namespace sw
