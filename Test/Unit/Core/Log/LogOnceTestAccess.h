/**
 * @file LogOnceTestAccess.h
 * @brief 테스트가 `LogOnce` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Log/LogOnce.h"

#if defined( SW_SHIPPING )
    #error "LogOnceTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct LogOnceTestAccess @brief `LogOnce` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct LogOnceTestAccess
    {
        static void clearClaims()
        {
            ILogBackend* const   pBackend = Logger::getGlobalBackend();
            LogOnceClaims* const pClaims  = pBackend != nullptr ? pBackend->findOnceClaims() : nullptr;
            if ( pClaims != nullptr )
                pClaims->clear();
        }
    };
} // namespace sw
