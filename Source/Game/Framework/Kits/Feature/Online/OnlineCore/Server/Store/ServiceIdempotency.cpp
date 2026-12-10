#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/Store/ServiceIdempotency.h"

#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"

#include <cstring>

namespace sw
{
    namespace
    {
        /** @brief 멱등 기록(`service_idempotency`) 키 `<범위>/<키 위 16진><키 아래 16진>` 입니다. 범위는 다른 표의 키(`<보드>/<기간>/<계정>`)라 '/' 를 담는 경로 칸이다. */
        struct ServiceIdempotencyKeyShape
        {
            static constexpr const utf8* kLayout = "%p/%x%x";
        };
        using ServiceIdempotencyKey = ServiceKey<ServiceIdempotencyKeyShape>;
    } // namespace

    const ServiceOpaqueTable& ServiceIdempotency::getTable()
    {
        static const ServiceOpaqueTable s_table{ "service_idempotency" };
        return s_table;
    }

    ServiceStoreResult ServiceIdempotency::findReply( IServiceStoreConnection& connection, string_view scope, uint64 keyHigh, uint64 keyLow, uint64 requestHash,
                                                      vector<uint8>& outReplyBytes )
    {
        ServiceRecord            record;
        const ServiceStoreResult result = connection.readRecord( getTable(), ServiceIdempotencyKey{ scope, keyHigh, keyLow }.view(), record );
        if ( result != ServiceStoreResult::Ok )
            return result;
        const SecretBytes    stored      = ServiceOpaqueTable::takeBytes( record );
        const vector<uint8>& storedBytes = stored.reveal();
        uint64               storedHash  = 0;
        if ( storedBytes.size() < sizeof( storedHash ) )
            return ServiceStoreResult::Invalid; // 지문 없는 기록은 어느 요청의 것인지 모른다
        std::memcpy( &storedHash, storedBytes.data(), sizeof( storedHash ) );
        if ( storedHash != requestHash )
            return ServiceStoreResult::Invalid;
        outReplyBytes.assign( storedBytes.begin() + sizeof( storedHash ), storedBytes.end() ); // 답 바이트는 그 키트의 응답 형식이다. 여기서는 뜻을 읽지 않는다
        return ServiceStoreResult::Ok;
    }

    ServiceStoreResult ServiceIdempotency::commit( ServiceCommitAttempt& attempt, ServiceTransaction& inoutTransaction, string_view scope, uint64 keyHigh, uint64 keyLow,
                                                   uint64 requestHash, vector<uint8> replyBytes )
    {
        vector<uint8> storedBytes( sizeof( requestHash ) );
        std::memcpy( storedBytes.data(), &requestHash, sizeof( requestHash ) );
        storedBytes.insert( storedBytes.end(), replyBytes.begin(), replyBytes.end() );
        inoutTransaction.put( getTable(), ServiceIdempotencyKey{ scope, keyHigh, keyLow }.view(), SecretBytes( storedBytes.data(), storedBytes.size() ),
                              ServiceRecord::kAbsentVersion );
        const ServiceStoreResult committed = attempt.commit( inoutTransaction );
        if ( committed != ServiceStoreResult::Unavailable )
            return committed;
        vector<uint8> foundBytes;
        return findReply( attempt, scope, keyHigh, keyLow, requestHash, foundBytes ) == ServiceStoreResult::Ok ? ServiceStoreResult::Ok : ServiceStoreResult::Unavailable;
    }
} // namespace sw
