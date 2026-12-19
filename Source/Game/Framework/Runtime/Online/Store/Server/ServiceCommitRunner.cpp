#include "pch.h"

#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"

#include "Core/Log/Logger.h"

namespace sw
{
    ServiceStoreResult ServiceCommitAttempt::commit( const ServiceTransaction& transaction, ServiceCommitResponse* pOutInfo )
    {
        return ServiceCommitRunner::commitOnce( _readSet, transaction, pOutInfo );
    }

    ServiceStoreResult ServiceCommitAttempt::listRecords( const hashed_string& table, const ServiceListQuery& query, vector<ServiceRecord>& outListRecord )
    {
        return ServiceRecordReader::readPage( _readSet, table, query._keyPrefix, query._cursorKey, query._maxCount, query._order, outListRecord )._result;
    }

    ServiceStoreResult ServiceCommitRunner::commitOnce( IServiceStoreConnection& connection, const ServiceTransaction& transaction, ServiceCommitResponse* pOutInfo )
    {
        return connection.commit( transaction, pOutInfo );
    }

    ServiceStoreResult ServiceCommitRunner::commitWhenFull( IServiceStoreConnection& connection, ServiceTransaction& inoutTransaction, size_t nextWriteCount )
    {
        if ( inoutTransaction.getWrites().size() + nextWriteCount <= static_cast<size_t>( ServiceTransaction::kMaxWriteCount ) )
            return ServiceStoreResult::Ok;
        const ServiceStoreResult committed = commitOnce( connection, inoutTransaction );
        inoutTransaction.clear();
        return committed;
    }

    ServiceStoreResult ServiceCommitRunner::commitRemaining( IServiceStoreConnection& connection, const ServiceTransaction& transaction )
    {
        return transaction.isEmpty() ? ServiceStoreResult::Ok : commitOnce( connection, transaction );
    }

    ServiceStoreResult ServiceCommitRunner::erasePrefix( IServiceStoreConnection& connection, const hashed_string& table, string_view prefix )
    {
        return erasePrefix( connection, table, prefix, []( const ServiceRecord& /*record*/, ServiceTransaction& /*transaction*/ ) {} );
    }

    void ServiceCommitRunner::reportExhausted( const utf8* pName )
    {
        SW_LOG_WARNING_ID( "ServiceStore.ConflictRetriesExhausted", "'%#' conflicted %# times in a row - answered busy, nothing was written", pName, OnlineLimit::kMaxConflictRetry );
    }
} // namespace sw
