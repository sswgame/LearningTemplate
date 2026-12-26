/**
 * @file LoggerSubsystem.h
 * @brief 기본 로그 백엔드(`AsyncLogBackend`)를 세웁니다. 코어 범위에서 이름 풀 · 명령줄 다음 — 이 뒤의 모든 서브시스템은 로그를 남길 수 있다.
 * @details 로거가 범위의 맨 앞(진단 도구 · 이름 풀 다음)에 서므로 초기화 · 종료의 로그는 모두 남는다. 다만 정렬 오류(선언 오타 · 순환)는 어느 초기화보다
 *          먼저 나므로 로거가 없다 — 부른 쪽(호스트)이 표준 오류로 낸다.
 *          명령줄이 로거보다 먼저 서는 까닭은 로그 파일(`-log-file`)이 명령줄로 정해지기 때문이다. 그 사이에 남은 줄(모르는 인자 경고 등)은 `Logger` 가 쌓아 두었다가
 *          백엔드가 등록될 때 넘긴다(언리얼 FOutputDeviceRedirector 의 backlog). 로거를 서브시스템으로 둔 것은 그 구간을 좁힐 뿐 없애지는 않는다.
 *          종료에서 로거 스레드를 세우고(그 스레드도 메모리를 풀며 메모리 프로파일러를 부른다), 객체는 소멸자에서 놓는다 — 그 사이의 로그는 출력에 바로 쓰인다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Memory/Memory.h"
#include "Core/Subsystem/Subsystem.h"

namespace sw
{
    class AsyncLogBackend;
    class CommandLineSubsystem;

    /** @class LoggerSubsystem @brief 로거 서브시스템입니다. */
    class SW_API LoggerSubsystem final : public Subsystem
    {
    public:
        /** @brief 서브시스템 이름입니다(다른 선언의 의존 칸이 이 상수를 가리킨다). */
        SW_SUBSYSTEM_NAME( "Logger", MemoryTag::EngineMisc );

        /** @param commandLine 로거보다 먼저 선다 — 해석된 `-log-file` 로 파일 장치를 연다. */
        explicit LoggerSubsystem( const CommandLineSubsystem& commandLine );
        ~LoggerSubsystem() override;

        LoggerSubsystem( const LoggerSubsystem& )            = delete;
        LoggerSubsystem& operator=( const LoggerSubsystem& ) = delete;

        SubsystemInitResult initializeSubsystem() override;
        /** @brief 로거 스레드를 세웁니다(객체는 소멸자까지 남는다). */
        void                    shutdownSubsystem() override;
        span<const utf8* const> getSubsystemDependencies() const override;

        /**
         * @brief 줄마다 JSON 한 줄을 표준 출력에 쓰는 장치를 달고 콘솔 장치를 끕니다(컨테이너 · 로그 수집기용, 운영 설정 `_bJSONLogs`). 두 번 불러도 한 번입니다.
         * @return 켰으면 true. 백엔드가 아직 서지 않았거나 장치를 달 수 없으면 false 입니다 — 부른 쪽이 알려야 합니다.
         */
        bool enableJSONLinesOutput();

    private:
        const CommandLineSubsystem& _commandLine;
        unique_ptr<AsyncLogBackend> _logger; ///< 처음 서고 범위의 끝에 사라진다
    };
} // namespace sw
