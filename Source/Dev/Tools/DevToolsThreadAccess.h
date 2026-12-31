/**
 * @file DevToolsThreadAccess.h
 * @brief 개발 도구 층의 스레드 주인이 스레드 열쇠(`ThreadCreationKey`)를 받는 곳입니다.
 * @details Core 의 열쇠는 이 형식을 모르고 `PassKeyAccess<ThreadCreationKey>` 만 친구로 받는다. 개발 도구의 어느 클래스가 스레드를 만드는지는 아래 친구 목록이 정한다
 *          (`EditorThreadAccess` 와 같은 꼴).
 */
#pragma once
#include "Core/Concurrency/thread.h"

namespace sw
{
    class WindowsFileWatcher;
    class LinuxFileWatcher;
    class ModuleCompiler;
    class AutomationHangWatchdog;
    class AutomationPerBackend;
    class OutputCleanupSubsystem;
    class ServerPoseOverlaySubsystem;
    struct CrashInjector;

    /** @struct DevToolsThreadAccess @brief 아래 개발 도구 주인에게만 스레드 열쇠를 냅니다. */
    struct DevToolsThreadAccess : private PassKeyAccess<ThreadCreationKey>
    {
    private:
        friend class WindowsFileWatcher;         // ReadDirectoryChangesW 대기
        friend class LinuxFileWatcher;           // inotify 읽기 대기
        friend class ModuleCompiler;             // 빌드 프로세스가 끝나기를 분 단위로 기다린다
        friend class AutomationHangWatchdog;     // 멈춘 시나리오 감시. 게임 스레드 · 작업 풀이 멈춘 때에도 깨어 있어야 한다
        friend class AutomationPerBackend;       // 자식 프로세스 출력 파이프의 막히는 읽기
        friend class OutputCleanupSubsystem;     // 오래된 저장 파일 지우기. 디스크 훑기가 기동을 막지 않게 하고, 멈춤 요청을 받는다
        friend class ServerPoseOverlaySubsystem; // 서버 디버그 채널의 소켓 붙기 · 답을 요청 시한까지 기다린다
        friend struct CrashInjector;             // 새 스레드의 스택 오버플로 주입. `sw::thread` 진입점의 크래시 스택 준비를 태운다

        static ThreadCreationKey getKey() { return makeKey(); }
    };
} // namespace sw
