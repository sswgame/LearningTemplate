/**
 * @file CrashHandlerProcessHook.h
 * @brief 크래시 처리기의 OS 훅(예외 필터 · 시그널 처리기)입니다 — 플랫폼 파일(`Windows/WindowsCrashHandler.cpp` · `Posix/PosixCrashHandler.cpp`)이 구현합니다.
 * @details 크래시 모듈 안쪽 전용입니다. OS 는 훅을 프로세스에 하나만 두므로 이 상태(이전 필터 · 보고 스레드)만 프로세스 전역이고, 보고할 처리기는
 *          `CrashHandler::_s_pInstalled` 로 찾는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

namespace sw
{
    class CrashHandler;

    /** @struct CrashHandlerProcessHook @brief OS 훅입니다. 처음 처리기가 설치될 때 걸고 마지막이 풀릴 때 뗍니다. */
    struct CrashHandlerProcessHook
    {
        /** @brief 보고가 시한 안에 한 걸음도 나아가지 않아 버리고 끝낼 때 stderr 에 바로 쓰는 줄입니다(두 플랫폼이 같은 글을 쓴다. 크래시 테스트가 이 글을 찾는다). */
        static constexpr utf8 kReportStalledMessage[] = "\n[CrashHandler] crash report made no progress before its deadline - exiting without it\n";

        /** @brief 훅을 겁니다(심볼 · 보고 스레드 · 덤프 함수를 미리 준비한다 — 크래시 순간에 로드 · 할당하지 않게). */
        static void install();
        /** @brief 훅을 떼고 이전 처리기를 되돌립니다. */
        static void uninstall();
        /** @brief OS 진입점이 보고를 맡길 가장 안쪽 처리기입니다(`CrashHandler::_s_pInstalled`). 없으면 nullptr — 할당 · 잠금 없이 읽는다. */
        static CrashHandler* findInstalled();
        /**
         * @brief 이 스레드가 크래시를 보고할 차례를 잡습니다. 잡았으면 true 이고, 보고를 마치면 `releaseReport` 를 부릅니다. 할당 · 잠금이 없어 시그널 안에서 불러도 된다.
         * @details 같은 스레드가 보고하다 또 죽었으면 바로 false 다. 다른 스레드가 보고 중이면 그 보고가 끝날 때까지 기다린 뒤 false 다.
         *          기다리는 한 걸음(10 ms 이내)은 플랫폼이 준다. POSIX 는 시그널 안이라 async-signal-safe 한 `nanosleep` 이고,
         *          Windows 는 차례가 놓일 때 깨는 대기다(`isReportClaimed` 를 보고 잠든다).
         */
        static bool tryClaimReport( uint64 selfThreadID, void ( *pfnWaitStep )() );
        /** @brief `tryClaimReport` 로 잡은 차례를 놓습니다. */
        static void releaseReport();
        /** @brief 누가 보고 차례를 쥐고 있으면 true 입니다. 플랫폼의 기다리는 걸음이 잠들기 전에 본다 — 할당 · 잠금이 없다. */
        static bool isReportClaimed();
        /** @brief 행 보고의 플랫폼 몫입니다(Windows 는 스냅샷 미니덤프 — 모든 스레드의 스택, POSIX 는 없음). */
        static void writeHangDump( CrashHandler& handler );
    };
} // namespace sw
