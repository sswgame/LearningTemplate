/**
 * @file ServiceReportStoreTestAccess.h
 * @brief 테스트가 `ServiceReportStore` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Time/TimePointFwd.h"

#include "Game/Framework/Runtime/Online/Report/Server/ServiceReportStore.h"

#if defined( SW_SHIPPING )
    #error "ServiceReportStoreTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ServiceReportStoreTestAccess @brief `ServiceReportStore` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ServiceReportStoreTestAccess
    {
        static const ServiceRecordTable<ServiceReport>& getTable() { return ServiceReportStore::getTable(); }
        static bool                                     readClosedTimeMs( const ServiceRecord& record, UnixMilliseconds& outTime ) { return ServiceReportStore::readClosedTimeMs( record, outTime ); }
        static const ServiceIndexTable&                 getExpiryTable() { return ServiceReportStore::getExpiryTable(); }
        static bool                                     isValidReport( const ServiceReport& report ) { return ServiceReportStore::isValidReport( report ); }
    };
} // namespace sw
