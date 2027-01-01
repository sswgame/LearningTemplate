#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/ServiceIdempotency.h"

#include "Core/Serialization/ByteReader.h"
#include "Core/Time/Duration.h"

#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerKit.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"

namespace sw
{
    namespace
    {
        /** @brief 멱등 기록(`service_idempotency`) 키 `<주인 계정 16진>/<범위>/<키 위 16진><키 아래 16진>` 입니다. 범위는 다른 표의 키(`<보드>/<기간>/<계정>`)일 수 있어 '/' 를 담는 경로 칸이다. */
        constexpr utf8 kServiceIdempotencyKeyLayout[] = "%x/%p/%x%x";
        using ServiceIdempotencyKey                   = ServiceKey<kServiceIdempotencyKeyLayout>;

        struct ServiceIdempotencyInternal
        {
            static constexpr size_t kHashSize   = sizeof( uint64 );
            static constexpr size_t kTimeSize   = sizeof( int64 );
            static constexpr size_t kHeaderSize = kHashSize + kTimeSize;
            static constexpr int32  kRemovePage = ServiceTransaction::kMaxWriteCount / 2; ///< 기록 하나에 지우기 둘(기록 · 색인 줄)

            static ServiceIdempotencyKey makeKey( const ServiceIdempotency::IdempotentRequest& request )
            {
                return ServiceIdempotencyKey{ request._ownerID, request._scope, request._key.getHigh(), request._key.getLow() };
            }

            /** @brief 기록의 쓴 시각을 읽습니다(TTL 쓸기 · 탈퇴 정리). 값이 짧아 시각이 없으면 false 이고 그 기록은 쓸기가 지우지 않습니다. */
            static bool readWrittenTime( const ServiceRecord& record, UnixMilliseconds& outTime )
            {
                using Internal                   = ServiceIdempotencyInternal;
                const vector<uint8>& storedBytes = ServiceOpaqueTable::getBytes( record ).reveal();
                if ( storedBytes.size() < Internal::kHeaderSize )
                    return false;
                ByteReader reader( storedBytes.data(), storedBytes.size() );
                const bool bSkipped = reader.skipBytes( Internal::kHashSize );
                outTime             = UnixMilliseconds{ reader.readInt64() };
                return bSkipped;
            }
        };
    } // namespace

    const ServiceOpaqueTable& ServiceIdempotency::getTable()
    {
        static const ServiceOpaqueTable s_table{ "service_idempotency" };
        return s_table;
    }

    const ServiceIndexTable& ServiceIdempotency::getExpiryTable()
    {
        static const ServiceIndexTable s_table{ "service_idempotency_expiry" };
        return s_table;
    }

    ServiceStoreResult ServiceIdempotency::findReply( IServiceStoreConnection& connection, const IdempotentRequest& request, vector<uint8>& outReplyBytes )
    {
        using Internal = ServiceIdempotencyInternal;
        ServiceRecord            record;
        const ServiceStoreResult result = connection.readRecord( getTable(), Internal::makeKey( request ).view(), record );
        if ( result != ServiceStoreResult::Ok )
            return result;
        const SecretBytes    stored      = ServiceOpaqueTable::takeBytes( record );
        const vector<uint8>& storedBytes = stored.reveal();
        if ( storedBytes.size() < Internal::kHeaderSize )
            return ServiceStoreResult::Invalid; // 지문 없는 기록은 어느 요청의 것인지 모른다
        ByteReader reader( storedBytes.data(), storedBytes.size() );
        if ( reader.readUint64() != request._requestHash )
            return ServiceStoreResult::Invalid;
        outReplyBytes.assign( storedBytes.begin() + Internal::kHeaderSize, storedBytes.end() ); // 답 바이트는 그 키트의 응답 형식이다. 여기서는 뜻을 읽지 않는다
        return ServiceStoreResult::Ok;
    }

    ServiceStoreResult ServiceIdempotency::commit( ServiceCommitAttempt& attempt, ServiceTransaction& inoutTransaction, const IdempotentRequest& request, UnixMilliseconds now,
                                                   vector<uint8> replyBytes )
    {
        vector<uint8> storedBytes;
        ByteWriter    writer( storedBytes );
        writer.reserve( ServiceIdempotencyInternal::kHeaderSize + replyBytes.size() );
        writer.writeUint64( request._requestHash );
        writer.writeInt64( now.count() );
        writer.writeBytes( replyBytes.data(), replyBytes.size() );
        const ServiceIdempotencyKey key = ServiceIdempotencyInternal::makeKey( request );
        inoutTransaction.put( getTable(), key.view(), SecretBytes( storedBytes.data(), storedBytes.size() ), ServiceRecord::kAbsentVersion );
        inoutTransaction.put( getExpiryTable(), ServiceTTLRule::makeTTLIndexKey( now, key.view() ), ServiceRecord::kAnyVersion );
        const ServiceStoreResult committed = attempt.commit( inoutTransaction );
        if ( committed != ServiceStoreResult::Unavailable )
            return committed;
        vector<uint8> foundBytes;
        if ( findReply( attempt, request, foundBytes ) != ServiceStoreResult::Ok )
            return ServiceStoreResult::Unavailable;
        // 답이 다르면 같은 요청을 다른 서버가 먼저 커밋한 것이다. 이번 답(다시 굴린 결과 등)은 적용되지 않았으므로 충돌로 돌려 다음 시도가 저장된 답을 읽게 한다
        return foundBytes == replyBytes ? ServiceStoreResult::Ok : ServiceStoreResult::Conflict;
    }

    ServiceStoreResult ServiceIdempotency::deleteAccount( IServiceStoreConnection& connection, AccountID accountID )
    {
        const string prefix = ServiceIdempotencyKey::makePrefix( accountID );
        while ( true )
        {
            vector<ServiceRecord>    listRecord;
            const ServiceStoreResult listed =
                ServiceRecordReader::readPage( connection, getTable(), prefix, "", ServiceIdempotencyInternal::kRemovePage, SortOrder::Ascending, listRecord )._result;
            if ( listed != ServiceStoreResult::Ok || listRecord.empty() )
                return listed;
            ServiceTransaction transaction;
            for ( const ServiceRecord& record : listRecord )
            {
                transaction.erase( getTable(), record._key, record._version );
                UnixMilliseconds written{};
                if ( ServiceIdempotencyInternal::readWrittenTime( record, written ) ) // 시각 없는 깨진 기록은 색인 줄을 모른다. 남은 줄은 쓸기가 기록 없음을 보고 지운다
                    transaction.erase( getExpiryTable(), ServiceTTLRule::makeTTLIndexKey( written, record._key ) );
            }
            const ServiceStoreResult committed = ServiceCommitRunner::commitOnce( connection, transaction );
            if ( committed != ServiceStoreResult::Ok )
                return committed;
        }
    }

    ServiceTTLRule ServiceIdempotency::makeTTLRule( Duration expireAfter )
    {
        ServiceTTLRule rule;
        rule._table         = getTable();
        rule._ttlIndexTable = getExpiryTable();
        rule._expireAfter   = expireAfter;
        rule._pfnReadTime   = &ServiceIdempotencyInternal::readWrittenTime; // 지운 뒤 같은 키로 다시 쓴 기록은 새 시각이라 낡은 색인 줄만 지운다
        return rule;
    }

    expected<void> ServiceIdempotency::addTTLRule( OnlineServerKitContext& context, const OnlineServerKitEntry& entry )
    {
        const ServiceTTLConfig& retention = context._pConfig->_ledgerRetention;
        return IOnlineServerKit::addSharedTTLRule( context, entry, makeTTLRule( retention.getExpireAfter() ), retention );
    }
} // namespace sw
