#include "pch.h"

#include "Game/Framework/Runtime/Online/Store/Server/ServiceBackfillRecord.h"

#include "Core/Serialization/ByteReader.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct ServiceBackfillInternal
        {
            /**
             * @brief 옛 꼴 진행 줄의 `_state` 칸(지운 열거 Running/Done)을 `_bDone` 으로 옮기고 모르는 칸 목록에서 뺍니다.
             * @details 열거를 지운 빌드는 그 칸을 모르는 칸으로 들고 다시 쓸 때 그대로 싣는다. 두면 끝난 판도 `_bDone` 이 거짓으로 읽혀 백필이 한 바퀴 더 돈다.
             *          값은 열거자 이름 해시 하나다(`ValueSerializer` 의 열거 바이너리). 칸을 빼 두면 다음 쓰기는 새 꼴로만 쓴다.
             */
            static void applyLegacyState( ServiceBackfillRecord& inoutProgress )
            {
                vector<SchemaOrphanValue>& listField = inoutProgress._unknownProperties._listField;
                const uint32               stateHash = hashed_string( "_state" ).getHash();
                const auto                 itState   = std::find_if( listField.begin(), listField.end(), [&]( const SchemaOrphanValue& field )
                                  { return field._nameHash == stateHash; } );
                if ( itState == listField.end() )
                    return;
                ByteReader   reader( itState->_binary.reveal().data(), itState->_binary.size() );
                const uint32 valueHash = reader.readUint32();
                if ( reader.hasFailed() == false && valueHash == hashed_string( "Done" ).getHash() )
                    inoutProgress._bDone = true;
                listField.erase( itState );
            }

            static bool isVersionDone( const ServiceBackfillRecord& progress, uint32 version )
            {
                return progress._version > version || ( progress._version == version && progress._bDone );
            }
        };
    } // namespace

    ServiceStoreResult ServiceBackfillRecord::runPage( IServiceStoreConnection& connection, const ServiceRecordTable<ServiceBackfillRecord>& table, string_view progressKey,
                                                       uint32 version, Duration rollout, UnixMilliseconds now, int32 maxCount, IServiceBackfillStep& step,
                                                       ServiceBackfillReport& outReport )
    {
        using Internal = ServiceBackfillInternal;
        outReport      = ServiceBackfillReport{};
        if ( maxCount <= 0 )
            return ServiceStoreResult::Invalid; // 빈 쪽은 바퀴의 끝으로 읽혀 훑지 않은 판을 닫는다
        ServiceBackfillRecord    progress;
        uint64                   progressVersion = ServiceRecord::kAbsentVersion;
        const ServiceStoreResult read            = table.read( connection, progressKey, progress, &progressVersion );
        const bool               bAnswered       = read == ServiceStoreResult::Ok || read == ServiceStoreResult::NotFound || read == ServiceStoreResult::Corrupt;
        if ( bAnswered == false )
            return read;
        const bool bKnown = read == ServiceStoreResult::Ok; // 깨진 진행은 표가 오류 로그를 남겼다. 처음부터 다시 훑고 읽은 버전 조건으로 덮어쓴다
        if ( bKnown )
            Internal::applyLegacyState( progress );
        if ( bKnown && Internal::isVersionDone( progress, version ) )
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
        ServiceTransaction       transaction;
        ServiceBackfillPage      page;
        const ServiceStoreResult ran = step.runPage( connection, progress._cursor, maxCount, transaction, page );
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

    ServiceStoreResult ServiceBackfillRecord::readDone( IServiceStoreConnection& connection, const ServiceRecordTable<ServiceBackfillRecord>& table, string_view progressKey,
                                                        uint32 version, bool& outbDone )
    {
        using Internal = ServiceBackfillInternal;
        outbDone       = false;
        ServiceBackfillRecord    progress;
        const ServiceStoreResult read = table.read( connection, progressKey, progress );
        if ( read == ServiceStoreResult::NotFound || read == ServiceStoreResult::Corrupt )
            return ServiceStoreResult::Ok;
        if ( read != ServiceStoreResult::Ok )
            return read;
        Internal::applyLegacyState( progress );
        outbDone = Internal::isVersionDone( progress, version );
        return ServiceStoreResult::Ok;
    }
} // namespace sw
