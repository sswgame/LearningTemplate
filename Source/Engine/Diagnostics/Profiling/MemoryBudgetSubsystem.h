/**
 * @file MemoryBudgetSubsystem.h
 * @brief 메모리 태그 예산(엔진 설정의 `_memoryBudget`) · 프레임마다의 예산 검사 · 보고(개발 명령 `memory.report`) · FrameProfilerSubsystem 카운터입니다.
 * @details 상용 엔진의 같은 자리는 언리얼 LLM 의 태그별 예산(`LLM` 트래커 + 플랫폼 .ini 예산)과 `stat llm`, 유니티 Memory Profiler 의 카테고리 표입니다.
 *          태그 · 계수는 Core 의 `MemoryProfiler` 가 들고, 이 서브시스템은 엔진 쪽 일(데이터 읽기 · 프레임 경계 · 로그 · 프로파일러 카운터)만 합니다.
 *          코어 범위의 끝(콘텐츠 루트 · 게임이 정해진 뒤)에 서므로 서비스 · 엔진 범위의 생성부터 센다. 배포본에는 프로파일러가 없어 아무 일도 하지 않는다.
 * @warning 예산 표는 초기화에서 걸지 않는다. 표가 든 엔진 설정은 엔진 범위(`ConfigSubsystem`)에서 읽힌다. 첫 프레임 끝에 한 번 건다
 *          (예산 검사도 프레임 끝에서만 돈다). 언리얼도 LLM 추적은 기동 초에 켜고 예산은 설정이 선 뒤에 읽는 것으로 알고 있다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/array.h"
#include "Core/Memory/MemoryTag.h"
#include "Core/Subsystem/Subsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct MemoryBudgetSettings;

    class CrashHandlerSubsystem;
    class MemoryProfiler;

    /**
     * @class MemoryBudgetSubsystem
     * @brief 예산 표를 프로파일러에 걸고, 프레임 끝마다 넘은 태그를 경고하고, 요청이 오면 태그 표를 남기는 서브시스템입니다.
     */
    REFLECT( DevReflect )
    class SW_API MemoryBudgetSubsystem final : public Subsystem
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 서브시스템 이름입니다(다른 선언의 의존 칸이 이 상수를 가리킨다). */
        SW_SUBSYSTEM_NAME( "MemoryBudget", MemoryTag::EngineMisc );

        /** @brief @p crashHandler 는 같은 범위의 것이다(크래시 보고 프로세스인지를 본다 — 그 프로세스는 예산을 걸지 않는다). */
        explicit MemoryBudgetSubsystem( const CrashHandlerSubsystem& crashHandler );

        MemoryBudgetSubsystem( const MemoryBudgetSubsystem& )            = delete;
        MemoryBudgetSubsystem& operator=( const MemoryBudgetSubsystem& ) = delete;

        /** @brief 세울 것이 없다. 예산 표는 첫 프레임 끝에 건다(위 경고). */
        SubsystemInitResult     initializeSubsystem() override { return SubsystemInitResult::Succeeded; }
        span<const utf8* const> getSubsystemDependencies() const override;

        /**
         * @brief 프레임 끝의 예산 검사(새로 넘은 태그 경고)와 FrameProfilerSubsystem 카운터입니다. 엔진 루프가 프레임마다 부릅니다.
         * @details 첫 호출에서 예산 표를 건다. 표는 엔진 설정을 읽을 때 검사했다(틀리면 기동이 이미 멈췄다). 추적이 꺼져 있으면 예산 검사는 하지 않는다(값이 움직이지 않는다).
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
        /** @brief 검사한 예산 표를 @p profiler 에 겁니다. */
        FUNCTION( TestCallable )
        static void applyBudget( const MemoryBudgetSettings& budget, MemoryProfiler& profiler );

    private:
        const CrashHandlerSubsystem& _crashHandler;
        /** @brief 태그마다 FrameProfilerSubsystem 슬롯입니다(처음 쓸 때 등록). 예산 없는 태그는 쓰지 않는다(슬롯 수에 한도가 있다). */
        array<uint32, kMemoryTagCount> _arrTagCounterSlot;
        uint32                         _liveCounterSlot;
        uint8                          _bBudgetApplied : 1; ///< 예산 표를 걸었는가(첫 프레임 끝에 한 번)
    };
} // namespace sw
