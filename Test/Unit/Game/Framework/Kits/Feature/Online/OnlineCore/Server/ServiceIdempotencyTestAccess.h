/**
 * @file ServiceIdempotencyTestAccess.h
 * @brief 테스트가 `ServiceIdempotency` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Time/Duration.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/ServiceIdempotency.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "ServiceIdempotencyTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ServiceIdempotencyTestAccess @brief `ServiceIdempotency` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ServiceIdempotencyTestAccess
    {
        static constexpr const utf8* kGetTable = "getTable";
        static constexpr const utf8* kGetExpiryTable = "getExpiryTable";
        static constexpr const utf8* kMakeTTLRule = "makeTTLRule";

        static const ServiceOpaqueTable& getTable() { return test::ReflectedMethod<const ServiceOpaqueTable&()>::callStatic<ServiceIdempotency>( kGetTable ); }
        static const ServiceIndexTable&  getExpiryTable() { return test::ReflectedMethod<const ServiceIndexTable&()>::callStatic<ServiceIdempotency>( kGetExpiryTable ); }
        static ServiceTTLRule            makeTTLRule( Duration expireAfter ) { return test::ReflectedMethod<ServiceTTLRule( Duration )>::callStatic<ServiceIdempotency>( kMakeTTLRule, expireAfter ); }
    };
} // namespace sw
