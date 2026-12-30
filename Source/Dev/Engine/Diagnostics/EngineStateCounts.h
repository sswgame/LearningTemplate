/**
 * @file EngineStateCounts.h
 * @brief 테스트 케이스 · 시나리오가 끝난 뒤 엔진 서비스에 남은 것(구독 · 정지 요청)을 세는 개발 도구의 함수입니다. 런타임은 이 수를 쓰지 않아 getter 를 두지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

namespace sw
{
    class EventDispatcherSubsystem;
    class GameTimeScaleSubsystem;

    /** @struct EngineStateCounts @brief 엔진 서비스에 남은 것의 수입니다. */
    struct SW_DEV_ENGINE_API EngineStateCounts
    {
        /** @brief 모든 채널의 구독 수입니다. 버스 잠금을 잡고 세므로 @p dispatcher 는 const 가 아니다. */
        [[nodiscard]] static size_t countSubscribers( EventDispatcherSubsystem& dispatcher );
        /** @brief 지금 걸린 정지 요청 수입니다(듣지 않는 요청도 센다). */
        [[nodiscard]] static uint32 countPauseRequests( const GameTimeScaleSubsystem& timeScale );
    };
} // namespace sw
