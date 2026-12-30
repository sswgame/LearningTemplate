/**
 * @file MemoryTagReport.h
 * @brief 메모리 태그 표를 로그로 남깁니다. `-gv_profileFrames` 보고(`FrameProfileSessionSubsystem`)와 개발 명령 `memory.report` 가 같은 표를 씁니다.
 * @details 예산은 엔진의 `MemoryBudgetSubsystem` 이 걸고 태그 · 계수는 `MemoryProfiler` 가 든다. 여기는 읽어서 적기만 한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

namespace sw
{
    class MemoryProfiler;

    /** @struct MemoryTagReport @brief 메모리 태그 표 보고입니다. */
    struct SW_DEV_TOOLS_API MemoryTagReport
    {
        /** @brief 태그 표를 로그로 남깁니다 — 살아 있는 바이트 · 블록, 최고치, 예산과 그 비율. 살아 있는 바이트가 큰 순서, 0 인 태그는 건너뜁니다. */
        static void log( const MemoryProfiler& profiler, const utf8* pTitle );
    };
} // namespace sw
