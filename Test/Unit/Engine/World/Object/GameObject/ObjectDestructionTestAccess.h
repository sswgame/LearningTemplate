/**
 * @file ObjectDestructionTestAccess.h
 * @brief 테스트가 즉시 해체 열쇠(`ObjectDestructionKey`)를 받는 곳입니다. 테스트(`Test/`)만 include 한다.
 * @details 배포 구성은 테스트를 짓지 않는다 — 배포 구성이 짓는 파일이 이 헤더를 include 하면 아래 `#error` 로 멈춘다(제품 코드가 테스트 열쇠를 꺼내지 못하게).
 */
#pragma once
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#if defined( SW_SHIPPING )
    #error "ObjectDestructionTestAccess.h is test-only - product code requests destruction and lets the frame tear objects down"
#endif

namespace sw
{
    /** @struct ObjectDestructionTestAccess @brief 테스트용 해체 열쇠를 냅니다. */
    struct ObjectDestructionTestAccess : private PassKeyAccess<ObjectDestructionKey>
    {
        static ObjectDestructionKey getKey() { return makeKey(); }
    };
} // namespace sw
