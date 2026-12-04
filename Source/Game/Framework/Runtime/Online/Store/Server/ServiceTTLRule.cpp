#include "pch.h"

#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"

#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/Serialization/ByteReader.h"

#include "Game/Framework/Runtime/Online/Service/OnlineLimit.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        /** @brief TTL 색인 키 `<시각 16진>/<대상 키>` 입니다. 시각이 앞이라 기간이 지난 줄을 범위로 읽는다. */
        struct ServiceTTLIndexKeyShape
        {
            static constexpr const utf8* kLayout = "%t/%s";
        };

        struct ServiceTTLRuleInternal
        {
            using BackfillProgress = ServiceTTLBackfillRecord;

            /**
             * @brief 옛 꼴 진행 줄의 `_state` 칸(지운 열거 Running/Done)을 `_bDone` 으로 옮기고 모르는 칸 목록에서 뺍니다.
             * @details 열거를 지운 빌드는 그 칸을 모르는 칸으로 들고 다시 쓸 때 그대로 싣는다. 두면 끝난 판도 `_bDone` 이 거짓으로 읽혀 백필이 한 바퀴 더 돈다.
             *          값은 열거자 이름 해시 하나다(`ValueSerializer` 의 열거 바이너리). 칸을 빼 두면 다음 쓰기는 새 꼴로만 쓴다.
             */
            static void applyLegacyState( BackfillProgress& inoutProgress )
            {
                vector<SchemaOrphanValue>& listField = inoutProgress._unknownProperties._listField;
                const uint32               stateHash = hashed_string( "_state" ).getHash();
                const auto                 itState   = std::find_if( listField.begin(), listField.end(), [&]( const SchemaOrphanValue& field )
                                  { return field._nameHash == stateHash; } );
                if ( itState == listField.end() )
                    return;
                ByteReader   reader( itState->_listBinary.data(), itState->_listBinary.size() );
                const uint32 valueHash = reader.readUint32();
                if ( reader.hasFailed() == false && valueHash == hashed_string( "Done" ).getHash() )
                    inoutProgress._bDone = true;
                listField.erase( itState );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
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
            size_t begin = 0;
            while ( begin < listExpired.size() )
            {
                size_t             count = listExpired.size() - begin;
                ServiceTransaction transaction;
                while ( true )
                {
                    transaction.clear();
                    const vector<const ServiceRecord*> listBatch( listExpired.begin() + static_cast<ptrdiff_t>( begin ),
                                                                  listExpired.begin() + static_cast<ptrdiff_t>( begin + count ) );
                    for ( const ServiceRecord* pRecord : listBatch )
                    {
                        transaction.erase( inoutRule._table, pRecord->_key, pRecord->_version );
                    }
                    if ( inoutRule._pfnStageErase != nullptr )
                    {
                        const ServiceStoreResult staged = inoutRule._pfnStageErase( connection, listBatch, transaction );
                        if ( staged != ServiceStoreResult::Ok )
                            return staged; // 합을 남기지 못하면 지우지 않는다 - 커서도 옮기지 않는다
                    }
                    if ( static_cast<int32>( transaction.getWrites().size() ) <= ServiceTransaction::kMaxWriteCount || count == 1 )
                        break;
                    count = ( count + 1 ) / 2; // 함께 넣는 쓰기가 상한을 넘었다. 묶음을 줄여 다시 짠다
                }
                const ServiceStoreResult committed = ServiceCommitRunner::commitOnce( connection, transaction );
                if ( committed == ServiceStoreResult::Ok )
                    outReport._deletedCount += static_cast<int32>( count );
                else if ( committed != ServiceStoreResult::Conflict )
                    return committed; // 쓰지 못했으면 커서를 옮기지 않는다 - 옮기면 이 레코드들은 테이블을 한 바퀴 돌 때까지 남는다
                // Conflict: 그사이 바뀐 레코드가 있다. 이 묶음은 건너뛰고 다음 바퀴에 다시 본다
                begin += count;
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

    const ServiceRecordTable<ServiceTTLBackfillRecord>& ServiceTTLRule::getBackfillTable()
    {
        static const ServiceRecordTable<ServiceTTLBackfillRecord> s_table{ "service_ttl_backfill" };
        return s_table;
    }

    ServiceStoreResult ServiceTTLRule::backfillTTLIndex( IServiceStoreConnection& connection, const ServiceTTLRule& rule, UnixMilliseconds now, int32 maxScanCount,
                                                         ServiceTTLSweepReport& inoutReport )
    {
        using Internal = ServiceTTLRuleInternal;
        StringBuilder<constant::buffer::kMax128> progressKeyBuilder;
        progressKeyBuilder.appendFormat( "%#/%#", rule._table.view(), rule._keyPrefix );
        string progressKey( progressKeyBuilder.view() );
        int32  scannedCount = 0;
        while ( scannedCount < maxScanCount )
        {
            Internal::BackfillProgress progress;
            uint64                     progressVersion = ServiceRecord::kAbsentVersion;
            const ServiceStoreResult   read            = getBackfillTable().read( connection, progressKey, progress, &progressVersion );
            if ( read != ServiceStoreResult::Ok && read != ServiceStoreResult::NotFound && read != ServiceStoreResult::Corrupt )
                return read;
            const bool bKnown = read == ServiceStoreResult::Ok; // 깨진 진행(표가 오류 로그를 남긴다)은 처음부터 다시 훑는다 — 겹쳐 넣어도 같은 줄이다
            if ( bKnown )
                Internal::applyLegacyState( progress );
            if ( bKnown && progress._version >= *rule._backfillVersion && progress._bDone )
                return ServiceStoreResult::Ok; // 이 판은 끝났다
            if ( bKnown == false || progress._version < *rule._backfillVersion )
            {
                // 처음이거나 판이 올랐다(모르는 값도 처음부터 다시 훑는다 - 겹쳐 넣어도 같은 줄이다)
                progress            = Internal::BackfillProgress{};
                progress._version   = *rule._backfillVersion;
                progress._activated = now;
                progress._passStart = now;
            }
            // 한 트랜잭션에 진행 줄 하나가 함께 들어가므로 쓰기 상한보다 하나 적게 읽는다
            const int32              pageSize = MathUtil::min( ServiceTransaction::kMaxWriteCount - 1, maxScanCount - scannedCount );
            vector<ServiceRecord>    listRecord;
            const ServiceStoreResult listed = ServiceRecordReader::readPage( connection, rule._table, rule._keyPrefix, progress._cursor, pageSize, SortOrder::Ascending, listRecord )._result;
            if ( listed != ServiceStoreResult::Ok )
                return listed;
            ServiceTransaction transaction;
            int32              indexedCount = 0;
            vector<string>     listIndexKey; // 묶음 색인(우편 캠페인 수령 표식 — 캠페인 하나에 줄 하나)은 여러 레코드가 같은 줄을 낸다. 한 트랜잭션에 같은 키를 두 번 쓰면 커밋이 거절한다
            for ( const ServiceRecord& record : listRecord )
            {
                string indexKey;
                if ( rule._pBackfillSource->makeIndexKey( connection, record, indexKey ) == false )
                    continue; // 기준 시각이 아직 없는 레코드(열린 거래 · 열린 신고)다. 시각이 생기는 쓰기가 줄을 넣는다
                if ( std::find( listIndexKey.begin(), listIndexKey.end(), indexKey ) != listIndexKey.end() )
                    continue;
                transaction.put( rule._ttlIndexTable, indexKey, ServiceRecord::kAnyVersion ); // 버전 조건이 없어 있는 줄은 덮는다(upsert). 몇 바퀴를 돌아도 줄 수는 같다
                listIndexKey.push_back( std::move( indexKey ) );
                ++indexedCount;
            }
            scannedCount += static_cast<int32>( listRecord.size() );
            const bool bPassEnded = static_cast<int32>( listRecord.size() ) < pageSize;
            bool       bNewPass   = false;
            if ( bPassEnded == false )
            {
                progress._cursor = listRecord.back()._key;
            }
            else if ( progress._passStart >= progress._activated + rule._backfillRollout )
            {
                progress._bDone = true; // 배포 창이 지난 뒤 시작한 바퀴다 - 옛 판 서버가 쓴 레코드까지 주웠다
            }
            else
            {
                progress._cursor.clear(); // 창 안에 끝난 바퀴다. 아직 옛 판으로 쓰는 서버가 있을 수 있어 처음부터 다시 돈다
                progress._passStart = now;
                bNewPass            = true;
            }
            transaction.put( getBackfillTable(), progressKey, progress, progressVersion ); // 없으면 "없어야 함"이다
            const ServiceStoreResult committed = ServiceCommitRunner::commitOnce( connection, transaction );
            if ( committed == ServiceStoreResult::Conflict )
                return ServiceStoreResult::Ok; // 다른 쓸기가 같은 진행을 옮겼다. 다음 회차가 이어 간다
            if ( committed != ServiceStoreResult::Ok )
                return committed;
            inoutReport._backfilledCount += indexedCount;
            if ( bPassEnded || bNewPass )
                return ServiceStoreResult::Ok; // 새 바퀴는 다음 회차부터 돈다 - 한 회차에 같은 표를 두 번 훑지 않는다
        }
        return ServiceStoreResult::Ok;
    }

    string ServiceTTLRule::makeTTLIndexKey( UnixMilliseconds time, string_view target )
    {
        return ServiceKey<ServiceTTLIndexKeyShape>{ time, target }.str();
    }

    bool ServiceTTLRule::parseTTLIndexKey( string_view indexKey, UnixMilliseconds& outTime, string_view& outTarget )
    {
        const size_t width  = static_cast<size_t>( ServiceKeyUtil::kHexWidth );
        uint64       timeMs = 0;
        if ( indexKey.size() <= width + 1 || indexKey[width] != '/' || ServiceKeyUtil::parseHex64( indexKey.substr( 0, width ), timeMs ) == false )
            return false;
        outTime   = UnixMilliseconds{ static_cast<int64>( timeMs ) };
        outTarget = indexKey.substr( width + 1 );
        return true;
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
                const string previous = cursor;
                cursor                = entry._key;
                if ( bParsed == false )
                {
                    // 색인 형식이 틀린 줄이다. 데이터가 아니라 색인이므로 지워도 잃는 것이 없고, 남기면 앞자리를 막는다
                    ServiceTransaction drop;
                    drop.erase( rule._ttlIndexTable, entry._key, entry._version );
                    const ServiceStoreResult dropped = ServiceCommitRunner::commitOnce( connection, drop );
                    if ( dropped != ServiceStoreResult::Ok && dropped != ServiceStoreResult::Conflict )
                        return dropped;
                    continue;
                }
                bool                     bEntryDone = true;
                const ServiceStoreResult expired    = expireTTLIndexEntry( connection, rule, entry, target, cutoff, outReport, bEntryDone );
                if ( expired != ServiceStoreResult::Ok && expired != ServiceStoreResult::Conflict )
                    return expired; // Conflict 는 다음 회차가 맨 앞에서 다시 본다
                if ( expired == ServiceStoreResult::Ok && bEntryDone == false )
                {
                    cursor = previous; // 묶음이 한 쪽보다 크다. 같은 줄을 다시 읽어 이어서 지운다(지운 만큼 줄었으므로 끝난다)
                    break;
                }
            }
        }
        return ServiceStoreResult::Ok;
    }

    ServiceStoreResult ServiceTTLRule::expireTTLIndexEntry( IServiceStoreConnection& connection, const ServiceTTLRule& rule, const ServiceRecord& entry,
                                                            string_view target, UnixMilliseconds cutoff, ServiceTTLSweepReport& inoutReport, bool& outbEntryDone )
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
                if ( rule._pfnReadTime != nullptr && ( rule._pfnReadTime( record, recordTime ) == false || recordTime > cutoff ) )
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
            if ( read != ServiceStoreResult::Ok && read != ServiceStoreResult::NotFound )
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
        ServiceTransaction           transaction;
        vector<const ServiceRecord*> listErased;
        for ( const ServiceRecord& record : listTarget )
        {
            transaction.erase( rule._table, record._key, record._version );
            listErased.push_back( &record );
        }
        if ( bEntryDone )
            transaction.erase( rule._ttlIndexTable, entry._key, entry._version );
        if ( rule._pfnStageErase != nullptr && listErased.empty() == false )
        {
            const ServiceStoreResult staged = rule._pfnStageErase( connection, listErased, transaction );
            if ( staged != ServiceStoreResult::Ok )
                return staged;
        }
        if ( transaction.isEmpty() )
            return ServiceStoreResult::Ok;
        const ServiceStoreResult committed = ServiceCommitRunner::commitOnce( connection, transaction );
        if ( committed == ServiceStoreResult::Ok )
            inoutReport._deletedCount += static_cast<int32>( listErased.size() );
        outbEntryDone = bEntryDone;
        return committed;
    }
} // namespace sw
