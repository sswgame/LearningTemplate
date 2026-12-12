#include "pch.h"

#include "Game/Framework/Runtime/Online/Report/Server/ServiceReportStore.h"

#include "Core/String/StringUtil.h"

#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"

namespace sw
{
    namespace
    {
        struct ServiceReportInternal
        {
            /** @brief 열린 키의 칸을 그대로 옮긴 닫힌 키입니다. 열린 키 모양이 아니면 빈 글입니다. */
            static string makeClosedKey( string_view openKey )
            {
                UnixMilliseconds created{};
                AccountID        reporterID = kInvalidAccountID;
                uint64           uniqueID   = 0;
                if ( ServiceReportStore::OpenKey::tryParse( openKey, created, reporterID, uniqueID ) == false )
                    return {};
                return ServiceReportStore::ClosedKey{ created, reporterID, uniqueID }.str();
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    const ServiceRecordTable<ServiceReport>& ServiceReportStore::getTable()
    {
        static const ServiceRecordTable<ServiceReport> s_table{ "service_report" };
        return s_table;
    }

    bool ServiceReportStore::readClosedTimeMs( const ServiceRecord& record, UnixMilliseconds& outTime )
    {
        AccountID reporterID = kInvalidAccountID;
        uint64    uniqueID   = 0;
        return ClosedKey::tryParse( record._key, outTime, reporterID, uniqueID );
    }

    const ServiceIndexTable& ServiceReportStore::getExpiryTable()
    {
        static const ServiceIndexTable s_table{ "service_report_expiry" };
        return s_table;
    }

    ServiceTTLRule ServiceReportStore::makeClosedTTLRule( Duration expireAfter )
    {
        ServiceTTLRule rule;
        rule._table           = getTable();
        rule._ttlIndexTable   = getExpiryTable();
        rule._keyPrefix       = ClosedKey::makePrefix();
        rule._expireAfter     = expireAfter;
        rule._pfnReadTime     = &readClosedTimeMs;
        rule._pBackfillSource = ServiceTTLRule::makeRecordBackfillSource<&readClosedTimeMs>();
        rule._backfillVersion = 0;
        return rule;
    }

    bool ServiceReportStore::isValidCode( string_view text, int32 maxSize )
    {
        return StringUtil::isTokenText( text, maxSize, "_." );
    }

    bool ServiceReportStore::isValidReport( const ServiceReport& report )
    {
        const bool bCodesValid = isValidCode( report._category, ServiceReportConstant::kMaxCategorySize ) &&
                                 isValidCode( report._reason, ServiceReportConstant::kMaxReasonSize );
        const bool bHeaderValid = bCodesValid && report._reporterID != kInvalidAccountID && report._created.count() >= 0;
        if ( bHeaderValid == false )
            return false;
        const bool bSizesValid = report._listLine.empty() == false && report._listLine.size() <= static_cast<size_t>( ServiceReportConstant::kMaxLineCount ) &&
                                 report._context.size() <= static_cast<size_t>( ServiceReportConstant::kMaxContextSize ) &&
                                 report._resolutionMemo.size() <= static_cast<size_t>( ServiceReportConstant::kMaxMemoSize );
        return bSizesValid;
    }

    bool ServiceReportStore::stageOpen( ServiceTransaction& inoutTransaction, ServiceReport& inoutReport, uint64 uniqueID )
    {
        if ( isValidReport( inoutReport ) == false )
            return false;
        inoutReport._reportKey      = OpenKey{ inoutReport._created, inoutReport._reporterID, uniqueID }.str();
        inoutReport._status         = ServiceReportStatus::Open;
        inoutReport._resolverID     = kInvalidAccountID;
        inoutReport._resolved       = UnixMilliseconds{};
        inoutReport._resolutionMemo = string{};
        return inoutTransaction.tryPut( getTable(), inoutReport._reportKey, inoutReport, ServiceRecord::kAbsentVersion );
    }

    ServiceStoreResult ServiceReportStore::listReports( IServiceStoreConnection& connection, bool bOpen, string_view cursor, int32 maxCount,
                                                        vector<ServiceReport>& outListReport, string& outNextCursor )
    {
        outNextCursor.clear();
        const string             prefix = bOpen ? OpenKey::makePrefix() : ClosedKey::makePrefix();
        vector<ServiceRecord>    listRecord;
        const ServiceStoreResult result = ServiceRecordReader::readPage( connection, getTable(), prefix, cursor, maxCount, SortOrder::Descending, listRecord )._result;
        if ( result != ServiceStoreResult::Ok )
            return result;
        for ( const ServiceRecord& record : listRecord )
        {
            ServiceReport& report = outListReport.emplace_back();
            if ( getTable().decode( record, report ) == false )
                return ServiceStoreResult::Invalid;
        }
        if ( listRecord.empty() == false && static_cast<int32>( listRecord.size() ) == maxCount )
            outNextCursor = listRecord.back()._key;
        return ServiceStoreResult::Ok;
    }

    ServiceStoreResult ServiceReportStore::stageResolve( IServiceStoreConnection& connection, string_view reportKey, ServiceReportStatus status, AccountID resolverID,
                                                         string_view memo, UnixMilliseconds now, ServiceTransaction& inoutTransaction, ServiceReport& outReport )
    {
        const string closedKey       = ServiceReportInternal::makeClosedKey( reportKey );
        const bool   bInvalidRequest = status == ServiceReportStatus::Open || closedKey.empty() || memo.size() > static_cast<size_t>( ServiceReportConstant::kMaxMemoSize );
        if ( bInvalidRequest || ServiceTransaction::isValidKey( reportKey ) == false )
            return ServiceStoreResult::Invalid;
        ServiceRecord            record;
        const ServiceStoreResult readResult = connection.readRecord( getTable(), reportKey, record );
        if ( readResult != ServiceStoreResult::Ok )
            return readResult;
        ServiceReport report;
        if ( getTable().decode( reportKey, record, report ) == false )
            return ServiceStoreResult::Invalid;
        report._reportKey      = closedKey;
        report._status         = status;
        report._resolverID     = resolverID;
        report._resolved       = now;
        report._resolutionMemo = string( memo );
        inoutTransaction.erase( getTable(), reportKey, record._version ); // 그사이 다른 GM 이 처리했으면 Conflict
        ServiceRecord closedRecord;
        closedRecord._key = closedKey;
        UnixMilliseconds closedTime{};
        if ( readClosedTimeMs( closedRecord, closedTime ) == false )
            return ServiceStoreResult::Invalid; // 열린 키 모양이 틀렸다 - 색인에 넣지 못하는 닫힌 신고는 만들지 않는다
        if ( inoutTransaction.tryPut( getTable(), closedKey, report, ServiceRecord::kAbsentVersion ) == false )
        {
            inoutTransaction.markMalformed(); // 지우기만 커밋되면 신고가 사라진다
            return ServiceStoreResult::Invalid;
        }
        inoutTransaction.put( getExpiryTable(), ServiceTTLRule::makeTTLIndexKey( closedTime, closedKey ), ServiceRecord::kAnyVersion );
        outReport = std::move( report );
        return ServiceStoreResult::Ok;
    }
} // namespace sw
