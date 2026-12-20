/**
 * @file LoginLogicTestAccess.h
 * @brief 로그인 서비스 안을 보는 테스트 창구입니다(`LoginLogic` 의 `friend`).
 */
#pragma once
#include "Core/Base/Duration.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginLogic.h"

namespace sw
{
    struct LoginLogicTestAccess
    {
        /** @brief 도는 비밀번호 해시가 끝나거나 @p timeout 이 지날 때까지 잡니다(작업 풀 일을 돕지 않는다). 완료는 다음 `update` 가 잇는다. */
        static bool waitForPasswordHashes( LoginLogic& logic, Duration timeout ) { return logic._hashQueue.waitForRunning( timeout ); }
    };
} // namespace sw
