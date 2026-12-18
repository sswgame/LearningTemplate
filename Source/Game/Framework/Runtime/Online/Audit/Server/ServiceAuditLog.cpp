#include "pch.h"

#include "Game/Framework/Runtime/Online/Audit/Server/ServiceAuditLog.h"

#include "Core/Container/EnumArray.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Runtime/Online/Service/OnlineMethodTable.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

namespace sw
{
    template <>
    struct ServiceConflictAnswer<ServiceAuditedWriteResult>
    {
        [[nodiscard]] static ServiceAuditedWriteResult make() { return ServiceAuditedWriteResult::Busy; }
    };
} // namespace sw

namespace sw
{
    namespace
    {
        struct ServiceAuditLogInternal
        {
            static constexpr int32 kMaxInstigatorSize = 128;
            static constexpr int32 kMaxActionSize     = 64;
            static constexpr int32 kMaxSubjectSize    = 128;
        };
    } // namespace
} // namespace sw

namespace sw
{
    const ServiceRecordTable<ServiceAuditEntry>& ServiceAuditLog::getTable()
    {
        static const ServiceRecordTable<ServiceAuditEntry> s_table{ "service_audit" };
        return s_table;
    }

    bool ServiceAuditLog::readTimeMs( const ServiceRecord& record, UnixMilliseconds& outTime )
    {
        string_view subject;
        uint64      uniqueHigh = 0;
        uint64      uniqueLow  = 0;
        return EntryKey::tryParse( record._key, subject, outTime, uniqueHigh, uniqueLow ) && subject.empty() == false;
    }

    const ServiceIndexTable& ServiceAuditLog::getExpiryTable()
    {
        static const ServiceIndexTable s_table{ "service_audit_expiry" };
        return s_table;
    }

    ServiceTTLRule ServiceAuditLog::makeTTLRule( Duration expireAfter )
    {
        ServiceTTLRule rule;
        rule._table           = getTable();
        rule._ttlIndexTable   = getExpiryTable();
        rule._expireAfter     = expireAfter;
        rule._pfnReadTime     = &readTimeMs;
        rule._pBackfillSource = ServiceTTLRule::makeRecordBackfillSource<&readTimeMs>();
        rule._backfillVersion = 0;
        return rule;
    }

    string ServiceAuditLog::makeAccountInstigator( uint64 accountID )
    {
        StringBuilder<constant::buffer::kMax64> instigator;
        instigator.appendFormat( "acct.%#", ServiceKeyUtil::makeHex64( accountID ) );
        return string( instigator.view() );
    }

    string ServiceAuditLog::makeOperatorInstigator( uint64 operatorID )
    {
        if ( operatorID == 0 )
            return string( kSystemInstigator );
        StringBuilder<constant::buffer::kMax64> instigator;
        instigator.appendFormat( "gm.%#", ServiceKeyUtil::makeHex64( operatorID ) );
        return string( instigator.view() );
    }

    bool ServiceAuditLog::isValidEntry( const ServiceAuditEntry& entry )
    {
        const bool bSizes = entry._instigator.empty() == false && entry._instigator.size() <= static_cast<size_t>( ServiceAuditLogInternal::kMaxInstigatorSize ) &&
                            entry._action.size() <= static_cast<size_t>( ServiceAuditLogInternal::kMaxActionSize ) &&
                            entry._subject.size() <= static_cast<size_t>( ServiceAuditLogInternal::kMaxSubjectSize ) &&
                            entry._before.size() <= static_cast<size_t>( ServiceAuditEntry::kMaxStateSize ) &&
                            entry._after.size() <= static_cast<size_t>( ServiceAuditEntry::kMaxStateSize ) &&
                            entry._memo.size() <= static_cast<size_t>( ServiceAuditEntry::kMaxMemoSize );
        if ( bSizes == false || entry._time < UnixMilliseconds{} )
            return false;
        if ( StringUtil::isTokenText( entry._action, ServiceAuditLogInternal::kMaxActionSize, "_." ) == false ) // 길이 상한은 위 bSizes 와 같은 값이다 — 여기서 더 걸리는 것은 빈 글 · 글자뿐
            return false;
        return ServiceTransaction::isValidKey( entry._subject ); // subject 는 키 앞부분이다
    }

    void ServiceAuditLog::stageEntry( ServiceTransaction& inoutTransaction, const ServiceAuditEntry& entry, uint64 uniqueHigh, uint64 uniqueLow )
    {
        if ( isValidEntry( entry ) == false )
        {
            inoutTransaction.markMalformed(); // 트랜잭션 전체가 Invalid
            return;
        }
        const EntryKey key{ entry._subject, entry._time, uniqueHigh, uniqueLow };
        const string   indexKey = ServiceTTLRule::makeTTLIndexKey( entry._time, key.view() );
        if ( ServiceTransaction::isValidKey( indexKey ) == false )
        {
            inoutTransaction.markMalformed(); // 색인에 들지 않는 긴 대상이다 — 쓸기가 못 지우는 줄을 남기지 않는다
            return;
        }
        inoutTransaction.put( getTable(), key.view(), entry, ServiceRecord::kAbsentVersion );
        inoutTransaction.put( getExpiryTable(), indexKey, ServiceRecord::kAnyVersion );
    }

    void ServiceAuditLog::commitRejection( IServiceStoreConnection& connection, const ServiceAuditEntry& requestedEntry )
    {
        ServiceAuditEntry rejected = requestedEntry;
        rejected._action += ".denied";
        const NetIdempotencyKey unique = NetIdempotencyKey::create();
        ServiceTransaction      transaction;
        stageEntry( transaction, rejected, unique.getHigh(), unique.getLow() );
        const ServiceStoreResult committed = ServiceCommitRunner::commitOnce( connection, transaction );
        if ( committed != ServiceStoreResult::Ok )
        {
            SW_LOG_WARNING_ID( "ServiceAuditLog.RejectionNotRecorded", "Denied operator request '%#' on '%#' could not be audited (result %#)", rejected._action, rejected._subject,
                               static_cast<int32>( committed ) );
        }
    }

    ServiceStoreResult ServiceAuditLog::listEntries( IServiceStoreConnection& connection, string_view subjectPrefix, string_view cursor, int32 maxCount,
                                                     vector<ServiceAuditEntry>& outListEntry, string& outNextCursor )
    {
        outNextCursor.clear();
        vector<ServiceRecord>    listRecord;
        const ServiceStoreResult result = ServiceRecordReader::readPage( connection, getTable(), subjectPrefix, cursor, maxCount, SortOrder::Descending, listRecord )._result;
        if ( result != ServiceStoreResult::Ok )
            return result;
        for ( const ServiceRecord& record : listRecord )
        {
            ServiceAuditEntry& entry = outListEntry.emplace_back();
            if ( getTable().decode( record, entry ) == false )
                return ServiceStoreResult::Invalid;
        }
        if ( listRecord.empty() == false && static_cast<int32>( listRecord.size() ) == maxCount )
            outNextCursor = listRecord.back()._key;
        return ServiceStoreResult::Ok;
    }
} // namespace sw

namespace sw
{
    void ServiceAuditedWrite::setOperatorAudit( const ServiceOperator& instigator, string_view action, string_view subject, UnixMilliseconds now, string_view memo )
    {
        _pGuard                 = instigator._pGuard;
        _auditEntry._instigator = ServiceAuditLog::makeOperatorInstigator( instigator._instigatorID );
        _auditEntry._action     = string( action );
        _auditEntry._subject    = string( subject );
        _auditEntry._memo       = string( memo );
        _auditEntry._time       = now;
    }

    ServiceAuditedWriteResult ServiceAuditedWrite::commit( IServiceStoreConnection& connection ) const
    {
        const bool bOneWrite = _change.getWrites().size() == 1 && _change.isWellFormed();
        if ( bOneWrite == false )
        {
            SW_LOG_ERROR_ID( "ServiceAuditLog.WriteNotStaged", "Operator write '%#' does not hold exactly one well-formed write - refused", _auditEntry._action );
            return ServiceAuditedWriteResult::Unavailable;
        }
        const ServiceWrite& change = _change.getWrites()[0];
        if ( _pGuard == nullptr )
        {
            SW_LOG_ERROR_ID( "ServiceAuditLog.WriteWithoutGuard", "Operator write to '%#/%#' has no guard - refused", change._table.c_str(), change._key.c_str() );
            ServiceAuditLog::commitRejection( connection, _auditEntry );
            return ServiceAuditedWriteResult::Forbidden;
        }
        return ServiceCommitRunner::run<ServiceAuditedWriteResult>( connection, "Service.AuditedWrite", [this, &change]( ServiceCommitAttempt& attempt ) -> optional<ServiceAuditedWriteResult>
        {
            const ServiceStoreResult allowed = _pGuard->validateAllowed( attempt );
            if ( allowed == ServiceStoreResult::NotFound )
            {
                ServiceAuditLog::commitRejection( attempt, _auditEntry );
                return ServiceAuditedWriteResult::Forbidden;
            }
            if ( allowed != ServiceStoreResult::Ok )
                return ServiceAuditedWriteResult::Unavailable;
            ServiceRecord            current;
            const ServiceStoreResult readResult = attempt.readRecord( change._table, change._key, current );
            if ( readResult == ServiceStoreResult::Unavailable || readResult == ServiceStoreResult::Invalid )
                return ServiceAuditedWriteResult::Unavailable;
            const bool bErase = change._kind == ServiceWrite::Kind::Erase;
            if ( bErase && readResult == ServiceStoreResult::NotFound )
                return ServiceAuditedWriteResult::NotFound;
            ServiceWrite guarded     = change;
            guarded._expectedVersion = current._version; // 읽은 판을 조건으로 — 그사이 바뀌었으면 다시 한다
            ServiceTransaction transaction;
            transaction.addWrite( guarded );
            ServiceAuditLog::stageEntry( transaction, _auditEntry, _auditUnique.getHigh(), _auditUnique.getLow() );
            const ServiceStoreResult committed = attempt.commit( transaction );
            if ( committed == ServiceStoreResult::Conflict )
                return nullopt;
            return committed == ServiceStoreResult::Ok ? ServiceAuditedWriteResult::Ok : ServiceAuditedWriteResult::Unavailable;
        } );
    }

    uint16 ServiceAuditedWrite::toErrorCode( ServiceAuditedWriteResult result )
    {
        static constexpr auto kArrErrorCode = makeKeyedEnumTable<ServiceAuditedWriteResult, uint16>( {
            {         ServiceAuditedWriteResult::Ok,          OnlineError::kOk},
            {   ServiceAuditedWriteResult::NotFound,    OnlineError::kNotFound},
            {  ServiceAuditedWriteResult::Forbidden,   OnlineError::kForbidden},
            {       ServiceAuditedWriteResult::Busy,        OnlineError::kBusy},
            {ServiceAuditedWriteResult::Unavailable, OnlineError::kUnavailable},
        } );
        return kArrErrorCode[result];
    }
} // namespace sw
