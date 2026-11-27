/**
 * @file Engine/CoreSubsystems/MemoryBudgetSubsystem.h
 * @brief 메모리 태그 예산 감시(`MemoryBudgetMonitor`)를 코어 범위에서 세웁니다. 예산 표(엔진 설정의 `_memoryBudget`)를 걸고 프레임 끝마다 검사합니다.
 * @details 코어 범위의 끝(콘텐츠 루트 · 게임이 정해진 뒤)에 서므로 서비스 · 엔진 범위의 생성부터 센다. 프레임 끝의 검사는 엔진 루프가
 *          `onFrameEnd()` 로 부른다(프레임 단계의 일). 크래시 보고 프로세스에서는 예산을 걸지 않는다. 배포본에서는 감시가 아무 일도 하지 않는다.
 * @warning 예산 표는 초기화에서 걸지 않는다. 표가 든 엔진 설정은 엔진 범위(`ConfigSubsystem`)에서 읽힌다. 첫 프레임 끝에 한 번 건다
 *          (예산 검사도 프레임 끝에서만 돈다). 언리얼도 LLM 추적은 기동 초에 켜고 예산은 설정이 선 뒤에 읽는 것으로 알고 있다.
 */
#pragma once
#include "Core/Foundation/Macros.h"
#include "Core/Subsystem/Subsystem.h"

#include "Engine/Profiling/MemoryBudgetMonitor.h"

namespace sw
{
    class CrashHandlerSubsystem;

    /** @class MemoryBudgetSubsystem @brief 메모리 예산 감시 서브시스템입니다. */
    class SW_API MemoryBudgetSubsystem final : public Subsystem
    {
    public:
        /** @brief 서브시스템 이름입니다(다른 선언의 의존 칸이 이 상수를 가리킨다). */
        static constexpr const utf8* kSubsystemName = "MemoryBudget";

        /** @brief @p crashHandler 는 같은 범위의 것이다(크래시 보고 프로세스인지 · 콘텐츠 루트가 섰는지를 본다). */
        explicit MemoryBudgetSubsystem( const CrashHandlerSubsystem& crashHandler );

        MemoryBudgetSubsystem( const MemoryBudgetSubsystem& )            = delete;
        MemoryBudgetSubsystem& operator=( const MemoryBudgetSubsystem& ) = delete;

        /** @brief 세울 것이 없다. 예산 표는 첫 프레임 끝에 건다(위 경고). */
        SubsystemInitResult     initializeSubsystem() override { return SubsystemInitResult::Succeeded; }
        void                    shutdownSubsystem() override {}
        const utf8*             getSubsystemName() const override { return kSubsystemName; }
        span<const utf8* const> getSubsystemDependencies() const override;

        /**
         * @brief 프레임 끝의 예산 검사 · 보고입니다. 엔진 루프가 프레임마다 부릅니다.
         * @details 첫 호출에서 예산 표를 건다. 표는 엔진 설정을 읽을 때 검사했다(틀리면 기동이 이미 멈췄다).
         */
        void onFrameEnd();

    private:
        const CrashHandlerSubsystem& _crashHandler;
        MemoryBudgetMonitor          _monitor;
        uint8                        _bBudgetApplied : 1; ///< 예산 표를 걸었는가(첫 프레임 끝에 한 번)
    };
} // namespace sw
