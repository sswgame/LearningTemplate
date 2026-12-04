#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/Store/ServiceIdempotency.h"

#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"

namespace sw
{
    namespace
    {
        /** @brief 멱등 기록(`service_idempotency`) 키 `<범위>/<키 위 16진><키 아래 16진>` 입니다. */
        struct ServiceIdempotencyKeyShape
        {
            static constexpr const utf8* kLayout = "%s/%x%x";
        };
        using ServiceIdempotencyKey = ServiceKey<ServiceIdempotencyKeyShape>;
    } // namespace

    const ServiceOpaqueTable& ServiceIdempotency::getTable()
    {
        static const ServiceOpaqueTable s_table{ "service_idempotency" };
        return s_table;
    }

    ServiceStoreResult ServiceIdempotency::findReply( IServiceStoreConnection& connection, string_view scope, uint64 keyHigh, uint64 keyLow, vector<uint8>& outReplyBytes )
    {
        ServiceRecord            record;
        const ServiceStoreResult result = connection.readRecord( getTable(), ServiceIdempotencyKey{ scope, keyHigh, keyLow }.view(), record );
        if ( result == ServiceStoreResult::Ok )
            outReplyBytes = ServiceOpaqueTable::takeBytes( record ); // 답 바이트는 그 키트의 응답 형식이다 — 여기서는 뜻을 읽지 않는다
        return result;
    }

    ServiceStoreResult ServiceIdempotency::commit( ServiceCommitAttempt& attempt, ServiceTransaction& inoutTransaction, string_view scope, uint64 keyHigh, uint64 keyLow,
                                                   vector<uint8> replyBytes )
    {
        inoutTransaction.put( getTable(), ServiceIdempotencyKey{ scope, keyHigh, keyLow }.view(), std::move( replyBytes ), ServiceRecord::kAbsentVersion );
        const ServiceStoreResult committed = attempt.commit( inoutTransaction );
        if ( committed != ServiceStoreResult::Unavailable )
            return committed;
        vector<uint8> storedBytes;
        return findReply( attempt, scope, keyHigh, keyLow, storedBytes ) == ServiceStoreResult::Ok ? ServiceStoreResult::Ok : ServiceStoreResult::Unavailable;
    }
} // namespace sw
