/**
 * @file EditorThreadAccess.h
 * @brief 에디터 층의 스레드 주인이 스레드 열쇠(`ThreadCreationKey`)를 받는 곳입니다.
 * @details Core 의 열쇠는 이 형식을 모르고 `PassKeyAccess<ThreadCreationKey>` 만 친구로 받는다. 에디터의 어느 클래스가 스레드를 만드는지는 아래 친구 목록이 정한다.
 *          에디터 주인을 더하거나 뺄 때 Core 헤더를 고치지 않는다(`ThreadTestAccess` 와 같은 꼴, 언리얼 `FRunnableThread::Create` 는 주인을 가리지 않는다).
 */
#pragma once
#include "Core/Concurrency/thread.h"

namespace sw::editor
{
    class EditorExternalToolJob;
    class EditorNetPlaySessionSubsystem;
    class WindowSwapChainBuilder;
} // namespace sw::editor

namespace sw
{
    class FileDialog;

    /** @struct EditorThreadAccess @brief 아래 에디터 주인에게만 스레드 열쇠를 냅니다. */
    struct EditorThreadAccess : private PassKeyAccess<ThreadCreationKey>
    {
    private:
        friend class FileDialog;                            // OS 파일 대화 상자가 닫힐 때까지 막는다
        friend class editor::EditorExternalToolJob;         // 외부 도구 프로세스가 끝나기를 기다린다
        friend class editor::EditorNetPlaySessionSubsystem; // 자식 프로세스 출력 파이프의 막히는 읽기 — 프로세스마다 하나
        friend class editor::WindowSwapChainBuilder;        // OS 가 새 창의 스왑체인을 만드는 동안 막힌다(수십 ms)

        static ThreadCreationKey getKey() { return makeKey(); }
    };
} // namespace sw
