/**
 * @file MemoryProfilerTestAccess.h
 * @brief 할당기에 걸린 메모리 프로파일러를 Core 테스트에 엽니다. Core 테스트는 엔진의 서비스 범위(`engine::findSubsystem`)를 보지 못한다.
 */
#pragma once
#include "Core/Diagnostics/MemoryProfiler.h"

namespace sw
{
    /** @struct MemoryProfilerTestAccess @brief 파일 머리말 참고. */
    struct MemoryProfilerTestAccess
    {
        static MemoryProfiler* findActive() { return MemoryProfiler::findActive(); }
    };
} // namespace sw
