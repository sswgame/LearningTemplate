/**
 * @file MemoryBudgetMonitor.h
 * @brief 메모리 태그 예산(데이터) · 프레임마다의 예산 검사 · 보고(개발 명령 `memory.report`) · FrameProfilerSubsystem 카운터입니다.
 * @details 상용 엔진의 같은 자리는 언리얼 LLM 의 태그별 예산(`LLM` 트래커 + 플랫폼 .ini 예산)과 `stat llm`, 유니티 Memory Profiler 의 카테고리 표입니다.
 *          태그 · 계수는 Core 의 `MemoryProfiler` 가 들고, 이 타입은 엔진 쪽 일(데이터 읽기 · 프레임 경계 · 로그 · 프로파일러 카운터)만 합니다.
 *          배포본에는 프로파일러가 없어 아무 일도 하지 않습니다.
 */
#pragma once
#include "Core/Container/array.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Foundation/expected.h"
#include "Core/Memory/MemoryTag.h"

namespace sw
{
    class MemoryProfiler;
    struct MemoryBudgetSettings;

    /**
     * @class MemoryBudgetMonitor
     * @brief 예산 표를 프로파일러에 걸고, 프레임 끝마다 넘은 태그를 경고하고, 요청이 오면 태그 표를 남깁니다. `Engine` 가 하나를 듭니다.
     */
    class SW_API MemoryBudgetMonitor
    {
    public:
        /** @brief 프레임 카운터 이름을 처음 등록할 때(이름 풀이 자란다)의 할당 태그입니다 — 메인 루프에는 태그가 없다. */
        static constexpr MemoryTag kMemoryTag = MemoryTag::EngineMisc;

        MemoryBudgetMonitor();

        /**
         * @brief 예산 JSON(엔진 설정의 `_memoryBudget` 섹션 모양)을 읽어 @p profiler 에 겁니다. 모양: `{ "_listBudget": [ { "_tag": "Texture", "_megabytes": 512 }, … ] }`.
         * @details 모르는 키 · 모르는 태그 이름 · 같은 태그 두 번 · 0 이하 크기는 오류입니다(조용히 넘기지 않는다). 실패하면 아무 예산도 바꾸지 않습니다.
         * @param outError 실패 이유(어느 항목이 왜)
         */
        [[nodiscard]] static expected<void> applyBudgetJSON( string_view jsonText, MemoryProfiler& profiler );
        /** @brief 엔진 설정의 예산 표(`EngineConfig::_memoryBudget`, 읽을 때 검사했다)를 활성 프로파일러에 겁니다. 프로파일러가 없으면(배포본) 아무것도 하지 않습니다. */
        static void applyEngineBudget();
        /** @brief 검사한 예산 표를 @p profiler 에 겁니다. */
        static void applyBudget( const MemoryBudgetSettings& budget, MemoryProfiler& profiler );

        /**
         * @brief 프레임 끝에 한 번 부릅니다 — 예산 검사(새로 넘은 태그 경고), FrameProfilerSubsystem 카운터.
         * @details 프로파일러가 없으면(배포본) 바로 돌아옵니다. 추적이 꺼져 있으면 예산 검사도 하지 않습니다(값이 움직이지 않는다).
         */
        void onFrameEnd();

        /**
         * @brief 태그 표를 로그로 남깁니다 — 살아 있는 바이트 · 블록, 최고치, 예산과 그 비율. 살아 있는 바이트가 큰 순서, 0 인 태그는 건너뜁니다.
         * @details `-gv_profileFrames` 보고(`FrameProfileSessionSubsystem`)와 개발 명령 `memory.report` 가 같은 표를 씁니다.
         */
        static void logMemoryReport( const MemoryProfiler& profiler, const utf8* pTitle );

    private:
        /** @brief 이번 프레임의 살아 있는 KB 를 FrameProfilerSubsystem 카운터로 더합니다(전체 한 줄 + 예산이 있는 태그마다 한 줄). */
        void addFrameProfilerCounters( const MemoryProfiler& profiler );

    private:
        /** @brief 태그마다 FrameProfilerSubsystem 슬롯입니다(처음 쓸 때 등록). 예산 없는 태그는 쓰지 않는다 — 슬롯은 64 개뿐이다. */
        array<uint32, kMemoryTagCount> _arrTagCounterSlot;
        uint32                         _liveCounterSlot;
    };
} // namespace sw
