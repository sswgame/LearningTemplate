#include "pch.h"

#include "Game/Framework/Runtime/Online/Store/Server/ServiceReadSetConnection.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"

#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"

namespace sw
{
    ServiceReadSetConnection::ServiceReadSetConnection( IServiceStoreConnection& inner, ServiceStoreCommitContext* pContext )
        : _inner{ inner }
        , _listRead{}
        , _listRangeRead{}
        , _pContext{ pContext }
    {
    }

    void ServiceReadSetConnection::discardReadSet()
    {
        _listRead.clear();
        _listRangeRead.clear();
        _inner.discardReadSet();
    }

    ServiceStoreResult ServiceReadSetConnection::readRecord( const hashed_string& table, string_view key, ServiceRecord& outRecord )
    {
        const ServiceStoreResult read = _inner.readRecord( table, key, outRecord );
        if ( ServiceStoreResultInfo::isReadAnswered( read ) == false )
            return read; // 읽지 못한 것은 판단에 쓰이지 않는다 — 부르는 쪽이 실패로 끝낸다
        const uint64 version = read == ServiceStoreResult::Ok ? outRecord._version : ServiceRecord::kAbsentVersion;
        ReadEntry*   pEntry  = findRead( table, key );
        if ( pEntry != nullptr )
            pEntry->_version = version;
        else
            _listRead.push_back( ReadEntry{ table, string( key ), version } );
        return read;
    }

    ServiceStoreResult ServiceReadSetConnection::listRecords( const hashed_string& table, const ServiceListQuery& query, vector<ServiceRecord>& outListRecord )
    {
        // 안쪽 연결의 보호 멤버는 기반 참조로 부를 수 없다 — 같은 입구로 넘긴다
        const size_t             first = outListRecord.size();
        const ServiceStoreResult read  = ServiceRecordReader::readPage( _inner, table, query._keyPrefix, query._cursorKey, query._maxCount, query._order, outListRecord )._result;
        if ( read != ServiceStoreResult::Ok )
            return read; // 읽지 못한 것은 판단에 쓰이지 않는다
        const ServiceWrite::Range range{ string( query._cursorKey ), ServiceTransaction::computeRangeDigest( outListRecord, first ), query._maxCount, query._order };
        for ( RangeEntry& entry : _listRangeRead )
        {
            if ( entry.isSameQuery( table, query._keyPrefix, range ) )
            {
                entry._range._digest = range._digest;
                return read;
            }
        }
        _listRangeRead.push_back( RangeEntry{ table, string( query._keyPrefix ), range } );
        return read;
    }

    ServiceReadSetConnection::ReadEntry* ServiceReadSetConnection::findRead( const hashed_string& table, string_view key )
    {
        return VectorUtil::findIf( _listRead, [&]( const ReadEntry& entry )
        { return entry._table == table && entry._key == key; } );
    }

    ServiceStoreResult ServiceReadSetConnection::commit( const ServiceTransaction& transaction, ServiceCommitResult* pOutInfo )
    {
        const vector<ServiceWrite>& listWrite = transaction.getWrites();
        ServiceTransaction          conditioned;
        if ( transaction.isMalformed() )
            conditioned.markMalformed(); // 사본도 커밋하지 못한다 — 쓰지 못한 값이 빈 값으로 들어가지 않는다
        for ( const ServiceWrite& write : listWrite )
        {
            ServiceWrite           copy  = write;
            const bool             bKey  = write._type != ServiceWrite::Type::RequireRange;
            const ReadEntry* const pRead = bKey && write._expectedVersion == ServiceRecord::kAnyVersion ? findRead( write._table, write._key ) : nullptr;
            if ( pRead != nullptr )
                copy._expectedVersion = pRead->_version; // 읽고 덮어쓰는 쓰기 — 그사이 남이 바꿨으면 다시 읽는다
            conditioned.addWrite( std::move( copy ) );
        }
        for ( const ReadEntry& entry : _listRead )
        {
            bool bWritten = false;
            for ( const ServiceWrite& write : listWrite )
            {
                bWritten = bWritten || ( write._type != ServiceWrite::Type::RequireRange && write._table == entry._table && write._key == entry._key );
            }
            if ( bWritten == false )
                conditioned.requireVersion( entry._table, entry._key, entry._version );
        }
        for ( const RangeEntry& entry : _listRangeRead )
        {
            // 안쪽 포장(시도마다 새로 둔 읽기 집합)이 이미 같은 범위를 걸었으면 겹쳐 걸지 않는다
            bool bConditioned = false;
            for ( const ServiceWrite& write : listWrite )
            {
                bConditioned = bConditioned || ( write._type == ServiceWrite::Type::RequireRange && entry.isSameQuery( write._table, write._key, write._range ) );
            }
            if ( bConditioned == false )
                conditioned.requireRange( entry._table, ServiceListQuery{ entry._keyPrefix, entry._range._cursorKey, entry._range._maxCount, entry._range._order }, entry._range._digest );
        }
        _listRead.clear();
        _listRangeRead.clear();
        if ( _pContext != nullptr )
        {
            const int32 maxRecordBytes = _pContext->_maxRecordBytes.load( std::memory_order_relaxed );
            for ( const ServiceWrite& write : listWrite )
            {
                const size_t byteCount = accessBytes( write ).size();
                if ( byteCount <= static_cast<size_t>( maxRecordBytes ) )
                    continue;
                SW_LOG_ERROR_ID( "ServiceStore.RecordOverLimit", "표 %# 의 레코드 '%#'(%# 바이트)가 서버 설정 _limit._maxRecordBytes %# 를 넘는다 - 커밋하지 않는다", write._table.c_str(), write._key, static_cast<uint64>( byteCount ), maxRecordBytes );
                return ServiceStoreResult::Invalid;
            }
        }
        ServiceCommitResult      info;
        const ServiceStoreResult committed = ServiceCommitRunner::commitOnce( _inner, conditioned, &info );
        if ( _pContext != nullptr )
        {
            _pContext->_stats._commitCount.fetch_add( 1, std::memory_order_relaxed );
            if ( committed == ServiceStoreResult::Conflict )
                _pContext->_stats._conflictCount.fetch_add( 1, std::memory_order_relaxed );
        }
        if ( pOutInfo != nullptr )
        {
            *pOutInfo = info;
            // 덧붙인 조건이 어긋났으면 부르는 쪽의 트랜잭션에는 그 번호가 없다 — 알 수 없음(-1)으로 준다
            if ( info._conflictIndex >= static_cast<int32>( listWrite.size() ) )
                pOutInfo->_conflictIndex = constant::InvalidIndex::kInt32;
        }
        return committed;
    }
} // namespace sw
