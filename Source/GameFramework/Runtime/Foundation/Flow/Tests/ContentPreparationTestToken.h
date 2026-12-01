/**
 * @file ContentPreparationTestToken.h
 * @brief 테스트가 게임 인스턴스 없이 준비 단계 증표(`ContentPreparationToken`)를 받는 입구입니다. 테스트(`/Tests/`)만 include 한다.
 * @details 배포 구성은 테스트를 짓지 않는다. 배포 구성이 짓는 파일이 이 헤더를 include 하면 아래 `#error` 로 멈춘다(`SceneIterationTestAccess.h` 와 같은 꼴).
 */
#pragma once
#include "GameFramework/Runtime/Foundation/Flow/IContentConfiguration.h"

#if defined( SW_SHIPPING )
    #error "ContentPreparationTestToken.h is test-only - product code gets ContentPreparationToken from GameInstance::onPrepareContent"
#endif

namespace sw
{
    /** @struct ContentPreparationTestAccess @brief 테스트용 준비 단계 증표를 냅니다. */
    struct ContentPreparationTestAccess : private KeyIssuer<ContentPreparationToken>
    {
        static ContentPreparationToken getToken() { return issueKey(); }
    };
} // namespace sw
