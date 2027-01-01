/**
 * @file ServiceStoreEntryTestUtil.h
 * @brief 저장 함수를 저장소 입구(`ServiceStoreJob::execute`)로 돌리는 테스트 도구와, 커밋을 정한 만큼 실패시키는 연결입니다. 서비스가 쓰는 길과 같은 읽기 집합 포장을 거친다.
 * @details 저장 함수가 손으로 `requireVersion` 을 걸지 않으므로(입구가 읽은 레코드를 커밋 조건으로 붙인다), "읽기와 커밋 사이" 경쟁 테스트는 이 길로 돌아야 실제 서비스와 같다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceReadSetConnection.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

#include <utility>

namespace sw
{
    /** @brief 테스트가 표 형식을 거치지 않고 바이트를 쓰고 읽는 길입니다(깨진 레코드를 만들어 손상 처리를 본다). 배포 코드에는 이 형식이 없다. */
    struct SW_GAME_API ServiceStoreTestAccess
    {
        static constexpr const utf8* kWriteBytesField = "_bytes";

        static void putBytes( ServiceTransaction& inoutTransaction, const hashed_string& table, string_view key, vector<uint8> bytes,
                              uint64 expectedVersion = ServiceRecord::kAnyVersion )
        {
            inoutTransaction.put( ServiceOpaqueTable( table.c_str() ), key, SecretBytes( bytes.data(), bytes.size() ), expectedVersion ); // 뜻을 읽지 않는 바이트 표 — 표 형식을 거치지 않는다
        }
        static const vector<uint8>& getBytes( const ServiceRecord& record ) { return ServiceOpaqueTable::getBytes( record ).reveal(); }
        /** @brief 쓰기의 바이트입니다(개발 구성 칸 `PROPERTY( NoSave )` 로 읽는다). */
        static const vector<uint8>& getBytes( const ServiceWrite& write ) { return test::ReflectedFieldRead::readReference<SecretBytes>( write, kWriteBytesField ).reveal(); }

        /** @brief 목록 한 쪽을 읽습니다. 보호 멤버 `listRecords` 대신 기반 참조로 `ServiceRecordReader` 를 거친다. */
        [[nodiscard]] static ServiceStoreResult listRecords( IServiceStoreConnection& connection, const hashed_string& table, const ServiceListQuery& query,
                                                             vector<ServiceRecord>& outListRecord )
        {
            return ServiceRecordReader::readPage( connection, table, query._keyPrefix, query._cursorKey, query._maxCount, query._order, outListRecord )._result;
        }
    };

    /** @brief 앞 @p _conflictCount 번의 커밋은 쓰지 않고 `Conflict`, 그 뒤 @p _lostReplyCount 번은 쓰고도 `Unavailable`(응답을 잃었다)을 돌려주는 연결입니다. @p _unreadableTable 표의 낱개 읽기도 `Unavailable` 입니다. */
    class UnreliableStoreConnection final : public IServiceStoreConnection
    {
    public:
        hashed_string _unreadableTable{};
        int32         _conflictCount{ 0 };
        int32         _lostReplyCount{ 0 };
        int32         _commitCount{ 0 }; ///< 지금까지 받은 커밋 수

        explicit UnreliableStoreConnection( IServiceStoreConnection& inner )
            : _inner{ inner }
        {
        }

        [[nodiscard]] ServiceStoreResult readRecord( const hashed_string& table, string_view key, ServiceRecord& outRecord ) override
        {
            return table == _unreadableTable ? ServiceStoreResult::Unavailable : _inner.readRecord( table, key, outRecord );
        }

    protected:
        [[nodiscard]] ServiceStoreResult commit( const ServiceTransaction& transaction, ServiceCommitResult* pOutInfo ) override
        {
            ++_commitCount;
            if ( _conflictCount > 0 )
            {
                --_conflictCount;
                return ServiceStoreResult::Conflict; // SQL 직렬화 실패처럼 어긋난 쓰기 번호를 모른다(-1)
            }
            const ServiceStoreResult committed = ServiceCommitRunner::commitOnce( _inner, transaction, pOutInfo );
            if ( _lostReplyCount == 0 )
                return committed;
            --_lostReplyCount;
            return ServiceStoreResult::Unavailable;
        }
        [[nodiscard]] ServiceStoreResult listRecords( const hashed_string& table, const ServiceListQuery& query, vector<ServiceRecord>& outListRecord ) override
        {
            return ServiceStoreTestAccess::listRecords( _inner, table, query, outListRecord );
        }

    private:
        IServiceStoreConnection& _inner;
    };

    /** @brief 함수 하나를 저장 일로 감쌉니다. 완료는 쓰지 않습니다. */
    template <typename TFunction>
    class ServiceStoreEntryTestJob final : public ServiceStoreJob
    {
    public:
        explicit ServiceStoreEntryTestJob( TFunction function )
            : _function{ std::move( function ) }
        {
        }

        void complete() override {}

    private:
        void run( ServiceReadSetConnection& connection ) override { _function( connection ); }

    private:
        TFunction _function;
    };

    /** @brief @p function( 연결 ) 을 @p connection 위의 저장소 입구로 한 번 돌립니다. */
    struct ServiceStoreEntryTestUtil
    {
        template <typename TFunction>
        static void run( IServiceStoreConnection& connection, TFunction function )
        {
            ServiceStoreEntryTestJob<TFunction> job( std::move( function ) );
            ServiceStoreCommitContext           context; // 이 도구는 커밋 수를 보지 않는다 — 입구 계약만 따른다
            job.execute( connection, context );
        }
    };
} // namespace sw
