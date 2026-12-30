/**
 * @file Core/Diagnostics/SubsystemTimingReport.h
 * @brief 서브시스템 목록의 기동 시간 재기와 종료 단계 줄(`ShutdownPhaseLog`)을 켭니다(개발 구성만).
 * @details Subsystem 층은 Log 아래라 `SubsystemCollection` 은 로그를 남기지 못하고, 위 층이 종료 단계를 듣는 함수를 건다. 거는 자리를 여기 하나로 모아
 *          배포본은 재지도 듣지도 않는다 — 줄이 Info 라 배포본에서는 컴파일되지 않는다. 언리얼의 `LogInit` 시간 · stat 처럼 개발 구성의 진단이다.
 *          Core 진단에 둔다 — Core 형식(서브시스템 목록 · 종료 단계 줄)만 쓰고 엔진 루프 · 에디터 기동이 같은 줄을 남긴다. 언리얼 `FScopedBootTiming` 도 Core 다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

namespace sw
{
    class SubsystemCollection;

    /** @brief 서브시스템 시간 진단의 입구입니다(엔진 서비스 · 기동 단계 · 에디터 기동 단계 · 에디터 범위). */
    struct SW_API SubsystemTimingReport
    {
        /**
         * @brief @p collection 이 기동 시간을 재고, 종료 때 서브시스템 단계마다 @p pOwnerName 으로 한 줄을 남기게 합니다.
         * @details @p pOwnerName 은 목록이 사는 동안 유효해야 합니다(문자열 리터럴). 배포본은 아무것도 하지 않습니다(초기화 시간 목록이 빈다).
         */
        static void enableTiming( SubsystemCollection& collection, const utf8* pOwnerName );
    };
} // namespace sw
