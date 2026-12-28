/**
 * @file Core/Diagnostics/ShutdownPhaseLog.h
 * @brief 종료 단계가 끝날 때마다 바로 남기는 로그 한 줄(`Shutdown.PhaseEnded`)입니다. RHI · 서브시스템 목록 · 모듈 리로드 매니저의 종료가 같은 줄을 씁니다.
 * @details 끝에 모아 적는 요약은 도중에 강제로 끝난 프로세스에 남지 않는다. 단계의 시간은 앞 줄과의 시각 차이이고, 마지막 줄이 멈춘 자리를 말한다.
 *          Info 로 남긴다 — Trace 는 검사 구성에만 컴파일돼, 시한에 끝난 Release 자식의 로그에 남지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

namespace sw
{
    /** @brief 종료 단계 로그의 입구입니다. */
    struct SW_API ShutdownPhaseLog
    {
        /** @brief @p pOwnerName 의 종료 단계 @p pPhaseName 이 끝났음을 남깁니다. `SubsystemCollection::ShutdownStepFunction` 으로도 겁니다. */
        static void write( const utf8* pOwnerName, const utf8* pPhaseName );
    };
} // namespace sw
