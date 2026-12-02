/**
 * @file ReplayLaunchSubsystem.h
 * @brief 명령줄의 리플레이 요청(`-replay` · `-replayRecord` · `-replayExit`)을 첫 씬에서 한 번 읽어 둔 값입니다(서비스 범위 서브시스템).
 * @details 명령줄은 호스트만 보므로(`CommandLine` 칸이 HostOnly) 게임의 리플레이 세션(`ReplaySubsystem`)은 이 값을 읽고, 첫 씬이 서면 요청을 건다.
 *          서로 어긋난 인자(재생과 기록을 함께, 재생 없이 `-replayExit`)는 읽을 때 거절하고 세션이 프로세스를 끝낸다. 파일 내용(잘림 · 판 · 크기)은 읽는 쪽(`ReplayFile::readFile`)이 본다.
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

        SubsystemInitResult initializeSubsystem() override { return SubsystemInitResult::Succeeded; }
        /**
         * @brief 명령줄을 읽어 요청을 채웁니다. 어긋난 인자(재생과 기록을 함께, 재생 없이 `-replayExit`)면 오류를 남기고 false 입니다.
         * @details 게임의 리플레이 세션이 첫 씬에서 한 번 부른다. 기동 단계에는 명령줄 칸이 아직 범위에 걸리지 않아 그때 읽으면 요청이 말없이 비었다
         *          (언리얼도 `-demorec` 을 게임 인스턴스가 시작할 때 읽는다).
         */
        [[nodiscard]] bool readCommandLine();
        void               shutdownSubsystem() override {}
        const utf8*        getSubsystemName() const override { return kSubsystemName; }

        /** @brief 틀 리플레이 파일입니다. 요청이 없으면 빈 경로입니다. */
        const AbsolutePath& getPlayPath() const { return _playPath; }
        /** @brief 기록해 쓸 리플레이 파일입니다. 요청이 없으면 빈 경로입니다. */
        const AbsolutePath& getRecordPath() const { return _recordPath; }
        /** @brief 재생이 끝나면 프로세스를 끝낸다(`-replayExit`). */
        bool shouldExitAfterPlay() const { return _bExitAfterPlay; }
        /** @brief 기록이 이 틱 수를 돌면 파일을 쓰고 끝낸다(`-replayRecordTicks`). 0 이면 게임이 끝날 때 쓴다. */
        uint32 getRecordTickLimit() const { return _recordTickLimit; }

    private:
        AbsolutePath _playPath;
        AbsolutePath _recordPath;
        uint32       _recordTickLimit;
        uint8        _bExitAfterPlay : 1;

        SW_SUBSYSTEM_SLOT( ReplayLaunchSubsystem, Required );
    };
} // namespace sw
