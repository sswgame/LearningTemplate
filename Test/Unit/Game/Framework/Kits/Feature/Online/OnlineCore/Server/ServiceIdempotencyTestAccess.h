/**
 * @file ServiceIdempotencyTestAccess.h
 * @brief 테스트가 `ServiceIdempotency` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Base/Duration.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/ServiceIdempotency.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"

#if defined( SW_SHIPPING )
    #error "ServiceIdempotencyTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ServiceIdempotencyTestAccess @brief `ServiceIdempotency` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ServiceIdempotencyTestAccess
    {
        static const ServiceOpaqueTable& getTable() { return ServiceIdempotency::getTable(); }
        static const ServiceIndexTable&  getExpiryTable() { return ServiceIdempotency::getExpiryTable(); }
        static ServiceTTLRule            makeTTLRule( Duration expireAfter ) { return ServiceIdempotency::makeTTLRule( expireAfter ); }
    };
} // namespace sw
