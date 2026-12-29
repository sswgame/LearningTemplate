/**
 * @file ServiceMailStoreTestAccess.h
 * @brief 테스트가 `ServiceMailStore` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Time/TimePointFwd.h"

#include "Game/Framework/Runtime/Online/Mail/Server/ServiceMailStore.h"

#if defined( SW_SHIPPING )
    #error "ServiceMailStoreTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ServiceMailStoreTestAccess @brief `ServiceMailStore` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ServiceMailStoreTestAccess
    {
        static ServiceMailExpiryAction getDefaultExpiryAction( const LedgerHolder& fundingHolder ) { return ServiceMailStore::getDefaultExpiryAction( fundingHolder ); }
        static bool                    readSentTimeMs( const ServiceRecord& record, UnixMilliseconds& outTime ) { return ServiceMailStore::readSentTimeMs( record, outTime ); }
        static bool                    isValidMessage( const ServiceMailMessage& message ) { return ServiceMailStore::isValidMessage( message ); }
    };
} // namespace sw
