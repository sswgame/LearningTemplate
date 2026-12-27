#include "pch.h"

#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"

#include "Game/Framework/Runtime/Online/Service/OnlineLimit.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceBackfillRecord.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"

namespace sw
{
    namespace
    {
        /** @brief TTL 색인 키 `<시각 16진>/<대상 키>` 입니다. 시각이 앞이라 기간이 지난 줄을 범위로 읽는다. */
        struct ServiceTTLIndexKeyLayout
        {
            static constexpr const utf8* kLayout = "%t/%s";
        };
        /** @brief TTL 색인 백필 진행(`service_ttl_backfill`) 키 `<표 이름>/<규칙 접두>` 입니다. 규칙 하나(표 · 접두)에 진행 줄 하나다. */
        struct ServiceTTLBackfillProgressKeyLayout
        {
            static constexpr const utf8* kLayout = "%s/%s";
        };
        using ServiceTTLBackfillProgressKey = ServiceKey<ServiceTTLBackfillProgressKeyLayout>;

        /** @brief TTL 색인 백필의 쪽 하나입니다. 규칙의 표(`_keyPrefix` 아래)를 읽어 레코드마다 색인 줄을 넣는다. */
        class ServiceTTLIndexBackfillStep final : public IServiceBackfillStep
        {
        public:
            explicit ServiceTTLIndexBackfillStep( const ServiceTTLRule& rule )
                : _pRule{ &rule }
                , _indexedCount{ 0 }
            {
            }

            [[nodiscard]] ServiceStoreResult runPage( IServiceStoreConnection& connection, string_view cursor, int32 maxCount, ServiceTransaction& inoutTransaction,
                                                      ServiceBackfillPage& outPage ) override
            {
                _indexedCount = 0;
                vector<ServiceRecord>    listRecord;
                const ServiceStoreResult listed = ServiceRecordReader::readPage( connection, _pRule->_table, _pRule->_keyPrefix, cursor, maxCount, SortOrder::Ascending, listRecord )._result;
                if ( listed != ServiceStoreResult::Ok )
                    return listed;
                vector<string> listIndexKey; // 묶음 색인(우편 캠페인 수령 표식 — 캠페인 하나에 줄 하나)은 여러 레코드가 같은 줄을 낸다. 한 트랜잭션에 같은 키를 두 번 쓰면 커밋이 거절한다
                for ( const ServiceRecord& record : listRecord )
                {
                    string indexKey;
                    if ( _pRule->_pBackfillSource->tryMakeIndexKey( connection, record, indexKey ) == false )
                        continue; // 기준 시각이 아직 없는 레코드(열린 거래 · 열린 신고)다. 시각이 생기는 쓰기가 줄을 넣는다
                    if ( ServiceTransaction::isValidKey( indexKey ) == false )
                    {
                        // 색인 키는 레코드 키보다 17 바이트 길다. 넣으면 이 쪽의 커밋이 Invalid 로 지고 진행이 같은 쪽에 서서, 이 표의 쓸기가 회차마다 백필에서 멈춘다
                        SW_LOG_WARNING_ID( "ServiceTTLRule.BackfillIndexKeyTooLong", "TTL 백필이 '%#' 의 레코드 '%#' 를 건너뛴다: 색인 키가 키 상한을 넘어 이 레코드는 보존 쓸기가 지우지 못한다",
                                           _pRule->_table.c_str(), record._key );
                        continue;
                    }
                    if ( VectorUtil::addUnique( listIndexKey, indexKey ) == false )
                        continue;
                    inoutTransaction.put( _pRule->_ttlIndexTable, indexKey, ServiceRecord::kAnyVersion ); // 버전 조건이 없어 있는 줄은 덮는다(upsert). 몇 바퀴를 돌아도 줄 수는 같다
                    ++_indexedCount;
                }
                outPage._scannedCount = static_cast<int32>( listRecord.size() );
                outPage._bHasMore     = outPage._scannedCount == maxCount;
                if ( listRecord.empty() == false )
                    outPage._nextCursor = listRecord.back()._key;
                return ServiceStoreResult::Ok;
            }

            /** @brief 마지막 쪽이 넣은 색인 줄 수입니다. */
            int32 getIndexedCount() const { return _indexedCount; }

        private:
            const ServiceTTLRule* _pRule;
            int32                 _indexedCount;
        };

        /**
         * @brief @p listCandidate 앞쪽을 지우는 트랜잭션을 짭니다. 지우기 + `_pfnStageErase` 가 쓰기 상한을 넘으면 묶음을 반씩 줄여 다시 짠다(하나 남으면 그대로).
         * @param pIndexEntry 후보를 모두 담았을 때 함께 지울 색인 줄(없으면 null). 줄인 묶음이면 남겨 다음 읽기가 같은 줄에서 잇는다
         * @param outListBatch 담은 후보(앞쪽)
         */
        ServiceStoreResult stageEraseBatch( IServiceStoreConnection& connection, const ServiceTTLRule& rule, const vector<const ServiceRecord*>& listCandidate,
                                            const ServiceRecord* pIndexEntry, ServiceTransaction& outTransaction, vector<const ServiceRecord*>& outListBatch )
        {
            size_t count = listCandidate.size();
            while ( true )
            {
                outTransaction.clear();
                outListBatch.assign( listCandidate.begin(), listCandidate.begin() + static_cast<ptrdiff_t>( count ) );
                for ( const ServiceRecord* pRecord : outListBatch )
                {
                    outTransaction.erase( rule._table, pRecord->_key, pRecord->_version );
                }
                if ( pIndexEntry != nullptr && count == listCandidate.size() )
                    outTransaction.erase( rule._ttlIndexTable, pIndexEntry->_key, pIndexEntry->_version );
                if ( rule._pfnStageErase != nullptr && outListBatch.empty() == false )
                {
                    const ServiceStoreResult staged = rule._pfnStageErase( connection, outListBatch, outTransaction );
                    if ( staged != ServiceStoreResult::Ok )
                        return staged; // 합을 남기지 못하면 지우지 않는다
                }
                if ( static_cast<int32>( outTransaction.getWrites().size() ) <= ServiceTransaction::kMaxWriteCount || count <= 1 )
                    return ServiceStoreResult::Ok;
                count = ( count + 1 ) / 2;
            }
        }

        /** @brief 키 형식이 틀린 색인 줄 @p entry 를 지웁니다. 데이터가 아니라 색인이므로 지워도 잃는 것이 없고, 남기면 앞자리를 막는다. 그사이 바뀐 줄(Conflict)은 Ok 입니다. */
        ServiceStoreResult dropMalformedEntry( IServiceStoreConnection& connection, const hashed_string& indexTable, const ServiceRecord& entry )
        {
            ServiceTransaction drop;
            drop.erase( indexTable, entry._key, entry._version );
            const ServiceStoreResult dropped = ServiceCommitRunner::commitOnce( connection, drop );
            return dropped == ServiceStoreResult::Conflict ? ServiceStoreResult::Ok : dropped;
        }
    } // namespace

    ServiceStoreResult ServiceTTLRule::sweep( IServiceStoreConnection& connection, ServiceTTLRule& inoutRule, UnixMilliseconds now, int32 maxScanCount, int32 maxDeleteCount,
                                              ServiceTTLSweepReport& outReport )
    {
        outReport = ServiceTTLSweepReport{};
        if ( inoutRule.isValid() == false )
            return ServiceStoreResult::Invalid;
        const UnixMilliseconds cutoff = now - inoutRule._expireAfter;
        if ( inoutRule._ttlIndexTable.empty() == false )
        {
            if ( inoutRule._pBackfillSource != nullptr )
            {
                const ServiceStoreResult backfilled = backfillTTLIndex( connection, inoutRule, now, maxScanCount, outReport );
                if ( backfilled != ServiceStoreResult::Ok )
                    return backfilled; // 채우지 못한 줄은 다음 회차가 이어서 넣는다 - 범위 읽기는 그 뒤에 해도 늦지 않다
            }
            return sweepTTLIndex( connection, inoutRule, cutoff, maxScanCount, maxDeleteCount, outReport );
        }
        while ( outReport._scannedCount < maxScanCount && outReport._deletedCount < maxDeleteCount )
        {
            const int32              pageSize = MathUtil::min( kPageSize, maxScanCount - outReport._scannedCount );
            vector<ServiceRecord>    listRecord;
            const ServiceStoreResult listed = ServiceRecordReader::readPage( connection, inoutRule._table, inoutRule._keyPrefix, inoutRule._cursor, pageSize, SortOrder::Ascending, listRecord )._result;
            if ( listed != ServiceStoreResult::Ok )
                return listed;
            if ( listRecord.empty() )
            {
                inoutRule._cursor.clear(); // 끝까지 훑었다. 다음 회차는 처음부터 돈다
                outReport._bWrapped = SW_TRUE;
                break;
            }
            vector<const ServiceRecord*> listExpired;
            const string*                pLastKey = nullptr;
            for ( const ServiceRecord& record : listRecord )
            {
                if ( outReport._deletedCount + static_cast<int32>( listExpired.size() ) >= maxDeleteCount )
                    break; // 상한에 닿았다. 아직 보지 않은 레코드는 커서 뒤에 남겨 다음 회차가 이어서 본다
                ++outReport._scannedCount;
                pLastKey = &record._key;
                UnixMilliseconds recordTime{};
                if ( inoutRule._pfnReadTime( record, recordTime ) && recordTime <= cutoff )
                    listExpired.push_back( &record );
            }
            while ( listExpired.empty() == false )
            {
                ServiceTransaction           transaction;
                vector<const ServiceRecord*> listBatch;
                const ServiceStoreResult     staged = stageEraseBatch( connection, inoutRule, listExpired, nullptr, transaction, listBatch );
                if ( staged != ServiceStoreResult::Ok )
                    return staged; // 커서도 옮기지 않는다
                const ServiceStoreResult committed = ServiceCommitRunner::commitOnce( connection, transaction );
                if ( committed == ServiceStoreResult::Ok )
                    outReport._deletedCount += static_cast<int32>( listBatch.size() );
                else if ( committed != ServiceStoreResult::Conflict )
                    return committed; // 쓰지 못했으면 커서를 옮기지 않는다 - 옮기면 이 레코드들은 테이블을 한 바퀴 돌 때까지 남는다
                // Conflict: 그사이 바뀐 레코드가 있다. 이 묶음은 건너뛰고 다음 바퀴에 다시 본다
                listExpired.erase( listExpired.begin(), listExpired.begin() + static_cast<ptrdiff_t>( listBatch.size() ) );
            }
            if ( pLastKey != nullptr )
                inoutRule._cursor = *pLastKey;
        }
        return ServiceStoreResult::Ok;
    }

    bool ServiceTTLRule::isValid() const
    {
        const bool bBackfillOk = _pBackfillSource == nullptr || ( _ttlIndexTable.empty() == false && _backfillVersion.has_value() && _backfillRollout >= Duration::zero() );
        return _expireAfter > Duration::zero() && ( _pfnReadTime != nullptr || _ttlIndexTable.empty() == false ) && bBackfillOk;
    }

    bool ServiceTTLRule::isSchedulable() const
    {
        return isValid() && _maxScanPerSweep > 0 && _maxDeletePerSweep > 0;
    }

    const ServiceRecordTable<ServiceBackfillRecord>& ServiceTTLRule::getBackfillTable()
    {
        static const ServiceRecordTable<ServiceBackfillRecord> s_table{ "service_ttl_backfill" };
        return s_table;
    }

    ServiceStoreResult ServiceTTLRule::backfillTTLIndex( IServiceStoreConnection& connection, const ServiceTTLRule& rule, UnixMilliseconds now, int32 maxScanCount,
                                                         ServiceTTLSweepReport& inoutReport )
    {
        const optional<ServiceTTLBackfillProgressKey> progressKey = ServiceTTLBackfillProgressKey::tryMake( rule._table.view(), rule._keyPrefix );
        if ( progressKey.has_value() == false )
            return ServiceStoreResult::Invalid; // 표 이름에 '/' 가 들면 다른 규칙의 진행 줄과 겹친다
        ServiceTTLIndexBackfillStep step( rule );
        int32                       scannedCount = 0;
        while ( scannedCount < maxScanCount )
        {
            // 한 트랜잭션에 진행 줄 하나가 함께 들어가므로 쓰기 상한보다 하나 적게 읽는다
            const int32              pageSize = MathUtil::min( ServiceTransaction::kMaxWriteCount - 1, maxScanCount - scannedCount );
            ServiceBackfillReport    report;
            const ServiceStoreResult ran = ServiceBackfillRecord::runPage( connection, getBackfillTable(), progressKey->view(), *rule._backfillVersion, rule._backfillRollout, now, pageSize,
                                                                           step, report );
            if ( ran == ServiceStoreResult::Conflict )
                return ServiceStoreResult::Ok; // 다른 쓸기가 같은 진행을 옮겼다. 다음 회차가 이어 간다
            if ( ran != ServiceStoreResult::Ok || report._bRan == false )
                return ran;
            inoutReport._backfilledCount += step.getIndexedCount();
            scannedCount += report._scannedCount;
            if ( report._bPassEnded )
                return ServiceStoreResult::Ok; // 새 바퀴는 다음 회차부터 돈다. 한 회차에 같은 표를 두 번 훑지 않는다
        }
        return ServiceStoreResult::Ok;
    }

    string ServiceTTLRule::makeTTLIndexKey( UnixMilliseconds time, string_view target )
    {
        return ServiceKey<ServiceTTLIndexKeyLayout>{ time, target }.str();
    }

    bool ServiceTTLRule::parseTTLIndexKey( string_view indexKey, UnixMilliseconds& outTime, string_view& outTarget )
    {
        UnixMilliseconds time{};
        string_view      target;
        if ( ServiceKey<ServiceTTLIndexKeyLayout>::tryParse( indexKey, time, target ) == false || target.empty() )
            return false;
        outTime   = time;
        outTarget = target;
        return true;
    }

    void ServiceTTLRule::readDuePage( IServiceStoreConnection& connection, const ServiceIndexTable& indexTable, UnixMilliseconds now, int32 maxCount, ServiceTTLDuePass& inoutPass,
                                      vector<ServiceRecord>& outListDue )
    {
        if ( inoutPass.hasMore() == false )
            inoutPass._failedCount = 0; // 새 바퀴다
        vector<ServiceRecord>   listEntry;
        const ServiceRecordPage page = ServiceRecordReader::readPage( connection, indexTable, "", inoutPass._cursor, maxCount, SortOrder::Ascending, listEntry );
        inoutPass._cursor            = page._nextCursor;
        if ( page.isOk() == false )
        {
            ++inoutPass._failedCount;
            return;
        }
        for ( ServiceRecord& entry : listEntry )
        {
            UnixMilliseconds time{};
            string_view      target;
            if ( parseTTLIndexKey( entry._key, time, target ) == false )
            {
                if ( dropMalformedEntry( connection, indexTable, entry ) != ServiceStoreResult::Ok )
                    ++inoutPass._failedCount;
                continue;
            }
            if ( time > now )
            {
                inoutPass._cursor.clear(); // 시각 순이다. 여기부터는 아직 기한 전이다
                return;
            }
            outListDue.push_back( std::move( entry ) );
        }
    }

    ServiceStoreResult ServiceTTLRule::sweepTTLIndex( IServiceStoreConnection& connection, const ServiceTTLRule& rule, UnixMilliseconds cutoff, int32 maxScanCount,
                                                      int32 maxDeleteCount, ServiceTTLSweepReport& outReport )
    {
        string cursor; // 회차 안에서만 쓴다 - Conflict 로 남긴 줄을 이번 회차에 다시 보지 않으려는 것이다
        while ( outReport._scannedCount < maxScanCount && outReport._deletedCount < maxDeleteCount )
        {
            const int32              pageSize = MathUtil::min( kPageSize, maxScanCount - outReport._scannedCount );
            vector<ServiceRecord>    listEntry;
            const ServiceStoreResult listed = ServiceRecordReader::readPage( connection, rule._ttlIndexTable, "", cursor, pageSize, SortOrder::Ascending, listEntry )._result;
            if ( listed != ServiceStoreResult::Ok )
                return listed;
            if ( listEntry.empty() )
            {
                outReport._bWrapped = SW_TRUE;
                return ServiceStoreResult::Ok;
            }
            for ( const ServiceRecord& entry : listEntry )
            {
                if ( outReport._deletedCount >= maxDeleteCount )
                    return ServiceStoreResult::Ok;
                UnixMilliseconds entryTime{};
                string_view      target;
                const bool       bParsed = parseTTLIndexKey( entry._key, entryTime, target );
                if ( bParsed && entryTime > cutoff )
                    return ServiceStoreResult::Ok; // 시각 순이다. 여기부터는 아직 기간 안이다
                ++outReport._scannedCount;
                if ( bParsed == false )
                {
                    const ServiceStoreResult dropped = dropMalformedEntry( connection, rule._ttlIndexTable, entry );
                    if ( dropped != ServiceStoreResult::Ok )
                        return dropped;
                    cursor = entry._key;
                    continue;
                }
                bool                     bEntryDone = true;
                const ServiceStoreResult expired    = expireTTLIndexEntry( connection, rule, entry, target, cutoff, outReport, bEntryDone );
                if ( expired != ServiceStoreResult::Ok && expired != ServiceStoreResult::Conflict )
                    return expired; // Conflict 는 다음 회차가 맨 앞에서 다시 본다
                if ( expired == ServiceStoreResult::Ok && bEntryDone == false )
                    break; // 묶음이 한 쪽보다 크다. 커서를 옮기지 않고 같은 줄을 다시 읽어 이어서 지운다(지운 만큼 줄었으므로 끝난다)
                cursor = entry._key;
            }
        }
        return ServiceStoreResult::Ok;
    }

    ServiceStoreResult ServiceTTLRule::expireTTLIndexEntry( IServiceStoreConnection& connection, const ServiceTTLRule& rule, const ServiceRecord& entry,
                                                            string_view target, UnixMilliseconds cutoff, ServiceTTLSweepReport& inoutReport, bool& bOutEntryDone )
    {
        vector<ServiceRecord> listTarget;
        bool                  bEntryDone = true; // 색인 줄도 지울지다
        if ( target.back() == '/' )
        {
            // 접두어 묶음: 한 트랜잭션에 색인 줄 하나가 함께 들어가므로 쓰기 상한보다 하나 적게 읽는다
            constexpr int32          kGroupPageSize = ServiceTransaction::kMaxWriteCount - 1;
            const ServiceStoreResult listed         = ServiceRecordReader::readPage( connection, rule._table, target, "", kGroupPageSize, SortOrder::Ascending, listTarget )._result;
            if ( listed != ServiceStoreResult::Ok )
                return listed;
            const bool bFullPage    = static_cast<int32>( listTarget.size() ) == kGroupPageSize;
            size_t     expiredCount = 0;
            for ( const ServiceRecord& record : listTarget )
            {
                UnixMilliseconds recordTime{};
                const bool       bKept = rule._pfnReadTime != nullptr && ( rule._pfnReadTime( record, recordTime ) == false || recordTime > cutoff );
                if ( bKept )
                    break; // 키 순서가 시각 순서다. 여기부터 남는다(읽지 못하는 것도 남긴다)
                ++expiredCount;
            }
            bEntryDone = expiredCount < listTarget.size() || bFullPage == false;
            listTarget.resize( expiredCount );
        }
        else
        {
            ServiceRecord            record;
            const ServiceStoreResult read = connection.readRecord( rule._table, target, record );
            if ( ServiceStoreResultInfo::isReadAnswered( read ) == false )
                return read;
            if ( read == ServiceStoreResult::Ok )
            {
                record._key = string( target ); // 읽기는 키를 채우지 않는다. 시각 읽기가 키를 볼 수 있다
                UnixMilliseconds recordTime{};
                const bool       bExpired = rule._pfnReadTime == nullptr || ( rule._pfnReadTime( record, recordTime ) && recordTime <= cutoff );
                if ( bExpired )
                    listTarget.push_back( std::move( record ) );
            }
            // 없거나, 다시 써서 시각이 늦춰졌거나(새 색인 줄이 있다), 읽지 못하면 레코드는 두고 이 색인 줄만 지운다
        }
        vector<const ServiceRecord*> listCandidate;
        listCandidate.reserve( listTarget.size() );
        for ( const ServiceRecord& record : listTarget )
        {
            listCandidate.push_back( &record );
        }
        // 묶음 63 개 + 색인 줄이 이미 쓰기 상한이라 `_pfnStageErase` 가 붙이면 묶음이 줄고 색인 줄은 남는다
        ServiceTransaction           transaction;
        vector<const ServiceRecord*> listErased;
        const ServiceStoreResult     staged = stageEraseBatch( connection, rule, listCandidate, bEntryDone ? &entry : nullptr, transaction, listErased );
        if ( staged != ServiceStoreResult::Ok )
            return staged;
        if ( transaction.isEmpty() )
            return ServiceStoreResult::Ok;
        const ServiceStoreResult committed = ServiceCommitRunner::commitOnce( connection, transaction );
        if ( committed == ServiceStoreResult::Ok )
            inoutReport._deletedCount += static_cast<int32>( listErased.size() );
        bOutEntryDone = bEntryDone && listErased.size() == listTarget.size();
        return committed;
    }
} // namespace sw
