/**
 * @file AutomationChildDump.h
 * @brief 시한에 걸린 자식 프로세스의 스택을 죽이기 전에 남기는 개발 전용 도우미입니다.
 * @details 예전에는 `Process::requestDump` 로 Core 에 `#if !SW_SHIPPING` 으로 있었다. 부르는 곳이 자동화 실행기(`AutomationPerBackend`) 하나이고
 *          배포 크래시 보고는 자기 덤프(`CrashHandler`)를 쓰므로 Dev DLL 이 갖는다. 자식 핸들 · pid 는 `Process::getNativeHandle` · `getProcessID` 로 받는다.
 */
#pragma once
#include "Core/Base/expected.h"
#include "Core/Container/string.h"

namespace sw
{
    class Process;

    /** @struct AutomationChildDump @brief 파일 머리말 참고. */
    struct AutomationChildDump
    {
        /**
         * @brief 죽이기 전에 자식 @p child 의 모든 스레드 스택을 남깁니다 — 멈춘 자식을 시한으로 죽이는 부모가 부른다(언리얼 Gauntlet 의 시한 덤프 자리).
         * @details Windows 는 자식 핸들로 미니덤프(모든 스레드의 스택 · 스레드 정보)를 @p dumpPath 에 쓴다 — 쓰는 동안 자식의 스레드가 멈추고 다 쓰면 다시 돈다.
         *          POSIX 는 살아 있는 남의 프로세스를 할당 없이 덤프할 길이 없어 자식에게 SIGABRT 를 보내 자식의 크래시 처리기가 제 보고를 쓰게 하고, 끝나기를 잠깐 기다린다
         *          (@p dumpPath 는 쓰지 않는다). 웹은 자식이 없어 거절한다. 어느 쪽이든 자식을 죽이는 것은 부른 쪽의 `terminate` 다.
         * @return 남긴 자리(Windows 는 @p dumpPath, POSIX 는 자식의 크래시 보고)를 적은 글입니다. 띄우지 않았거나 쓰지 못하면 그 까닭입니다.
         */
        [[nodiscard]] static expected<string> request( const Process& child, string_view dumpPath );
    };
} // namespace sw
