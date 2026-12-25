/**
 * @file ThreadTestAccess.h
 * @brief 테스트와 테스트 실행기가 스레드를 만드는 열쇠(`ThreadCreationKey`)를 받는 곳입니다.
 * @details 단위 테스트는 경합을 일부러 만들려고 스레드를 띄운다. 제품 코드의 스레드 주인 목록은 `Core/Concurrency/thread.h` 의 `ThreadCreationKey` 친구(Core)와 층마다 `*ThreadAccess`(`PassKeyAccess<ThreadCreationKey>`)의 친구다.
 *          이 헤더는 테스트(`Test/`)만 include 한다. 배포 구성은 `Test/` 를 훑지도 include 경로에 두지도 않아(SourceTree.cmake) 제품 소스가 include 하면 찾지 못하고 멈춘다.
 *          아래 `#error` 는 include 경로를 손으로 더한 배포 구성까지 막는다.
 */
#pragma once
#include "Core/Concurrency/thread.h"

#if defined( SW_SHIPPING )
    #error "ThreadTestAccess.h is test-only - product threads take ThreadCreationKey from their owner class (friend list in Core/Concurrency/thread.h)"
#endif

namespace sw
{
    /** @struct ThreadTestAccess @brief 테스트용 스레드 열쇠를 냅니다. */
    struct SW_API ThreadTestAccess : private PassKeyAccess<ThreadCreationKey>
    {
        static ThreadCreationKey getKey() { return makeKey(); }
    };
} // namespace sw
