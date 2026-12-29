#include "pch.h"

#include "Game/Framework/Runtime/Online/Store/Server/ServiceBackfillRecord.h"

#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"

namespace sw
{
    namespace
    {
        bool isVersionDone( const ServiceBackfillRecord& progress, uint32 version )
        {
            return progress._version > version || ( progress._version == version && progress._bDone );
        }

        ServiceStoreResult runProgressPage( IServiceStoreConnection& connection, const ServiceRecordTable<ServiceBackfillRecord>& table, string_view progressKey, uint32 version,
                                            Duration rollout, UnixMilliseconds now, int32 maxCount, ServiceBackfillRecord::IStep& step, ServiceBackfillReport& outReport )
        {
            ServiceBackfillRecord    progress;
            uint64                   progressVersion = ServiceRecord::kAbsentVersion;
            const ServiceStoreResult read            = table.read( connection, progressKey, progress, &progressVersion );
            const bool               bAnswered       = ServiceStoreResultInfo::isReadAnswered( read ) || read == ServiceStoreResult::Corrupt;
            if ( bAnswered == false )
                return read;
            const bool bKnown = read == ServiceStoreResult::Ok; // 깨진 진행은 표가 오류 로그를 남겼다. 처음부터 다시 훑고 읽은 버전 조건으로 덮어쓴다
            if ( bKnown && isVersionDone( progress, version ) )
            {
                outReport._bDone = true;
                return ServiceStoreResult::Ok;
            }
            if ( bKnown == false || progress._version != version )
            {
                progress            = ServiceBackfillRecord{};
                progress._version   = version;
                progress._activated = now;
                progress._passStart = now;
            }
            ServiceTransaction                 transaction;
            ServiceBackfillRecord::IStep::Page page;
            const ServiceStoreResult           ran = step.runPage( connection, progress._cursor, maxCount, transaction, page );
            if ( ran != ServiceStoreResult::Ok )
                return ran;
            if ( page._bHasMore )
            {
                progress._cursor = page._nextCursor;
            }
            else if ( progress._passStart >= progress._activated + rollout )
            {
                progress._cursor.clear();
                progress._bDone = true;
            }
            else
            {
                progress._cursor.clear(); // 창 안에 끝난 바퀴다. 아직 옛 판으로 쓰는 서버가 있을 수 있어 처음부터 다시 돈다
                progress._passStart = now;
            }
            transaction.put( table, progressKey, progress, progressVersion ); // 진행이 없었으면 "없어야 함" 조건이다
            const ServiceStoreResult committed = ServiceCommitRunner::commitOnce( connection, transaction );
            if ( committed != ServiceStoreResult::Ok )
                return committed;
            outReport._scannedCount = page._scannedCount;
            outReport._bRan         = true;
            outReport._bPassEnded   = page._bHasMore == false;
            outReport._bDone        = progress._bDone;
            return ServiceStoreResult::Ok;
        }
    } // namespace

    ServiceStoreResult ServiceBackfillRecord::runPage( IServiceStoreConnection& connection, const ServiceRecordTable<ServiceBackfillRecord>& table, string_view progressKey,
                                                       uint32 version, Duration rollout, UnixMilliseconds now, int32 maxCount, IStep& step,
                                                       ServiceBackfillReport& outReport )
    {
        outReport = ServiceBackfillReport{};
        if ( maxCount <= 0 )
            return ServiceStoreResult::Invalid; // 빈 쪽은 바퀴의 끝으로 읽혀 훑지 않은 판을 닫는다
        // 쪽 하나는 스스로 닫히는 일이다. 앞 일의 읽기를 조건으로 끌고 오지 않고, 커밋 없이 돌아오는 길(끝난 판 · 쪽 실패)의 읽기를 다음 커밋에 넘기지 않는다
        connection.discardReadSet();
        const ServiceStoreResult result = runProgressPage( connection, table, progressKey, version, rollout, now, maxCount, step, outReport );
        connection.discardReadSet();
        return result;
    }

    ServiceStoreResult ServiceBackfillRecord::readDone( IServiceStoreConnection& connection, const ServiceRecordTable<ServiceBackfillRecord>& table, string_view progressKey,
                                                        uint32 version, bool& outbDone )
    {
        outbDone = false;
        ServiceBackfillRecord    progress;
        const ServiceStoreResult read = table.read( connection, progressKey, progress );
        if ( read == ServiceStoreResult::NotFound || read == ServiceStoreResult::Corrupt )
            return ServiceStoreResult::Ok;
        if ( read != ServiceStoreResult::Ok )
            return read;
        outbDone = isVersionDone( progress, version );
        return ServiceStoreResult::Ok;
    }
} // namespace sw
