/**
 * @file ServiceReportStoreTestAccess.h
 * @brief 테스트가 `ServiceReportStore` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Time/TimePointFwd.h"

#include "Game/Framework/Runtime/Online/Report/Server/ServiceReportStore.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "ServiceReportStoreTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ServiceReportStoreTestAccess @brief `ServiceReportStore` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ServiceReportStoreTestAccess
    {
        static constexpr const utf8* kGetTable = "getTable";
        static constexpr const utf8* kReadClosedTimeMs = "readClosedTimeMs";
        static constexpr const utf8* kGetExpiryTable = "getExpiryTable";
        static constexpr const utf8* kIsValidReport = "isValidReport";

        static const ServiceRecordTable<ServiceReport>& getTable() { return test::ReflectedMethod<const ServiceRecordTable<ServiceReport>&()>::callStatic<ServiceReportStore>( kGetTable ); }
        static bool                                     readClosedTimeMs( const ServiceRecord& record, UnixMilliseconds& outTime ) { return test::ReflectedMethod<bool( const ServiceRecord&, UnixMilliseconds& )>::callStatic<ServiceReportStore>( kReadClosedTimeMs, record, outTime ); }
        static const ServiceIndexTable&                 getExpiryTable() { return test::ReflectedMethod<const ServiceIndexTable&()>::callStatic<ServiceReportStore>( kGetExpiryTable ); }
        static bool                                     isValidReport( const ServiceReport& report ) { return test::ReflectedMethod<bool( const ServiceReport& )>::callStatic<ServiceReportStore>( kIsValidReport, report ); }
    };
} // namespace sw
