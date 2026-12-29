/**
 * @file MemoryServiceStore.h
 * @brief 메모리 서비스 저장소입니다. 테스트와 한 프로세스 개발 서버에 씁니다.
 *        데이터(`MemoryServiceDatabase`, 실패 주입 포함)와 프런트(`MemoryServiceStore`, 완료 큐)가 나뉩니다.
 * @details - 작업은 `submit` 한 스레드에서 바로 `run` 하고 완료는 큐에 쌓는다. 그래서 결정적이다(SQL 구현은 풀 워커에서 돌고, 계약 테스트는 둘을 같은 결과로 본다).
 *          - "서버 재시작" 테스트는 데이터를 남기고 프런트와 서비스를 새로 만든다. "서버 둘" 테스트는 프런트 둘이 데이터 하나를 쓴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/map.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"

#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 주입할 실패입니다. */
    ENUM()
    enum class ServiceStoreFault : uint8
    {
        None = 0,
        RejectCommit,    ///< 적용하지 않고 Unavailable
        LoseCommitReply, ///< 적용하고 Unavailable 을 돌려준다. 응답을 잃은 것과 같다
        RejectRead,      ///< 읽기 · 목록이 Unavailable
    };

    /**
     * @class MemoryServiceDatabase
     * @brief 테이블마다 정렬 맵(키별 바이트와 버전)입니다. 잠금 하나로 모든 호출을 직렬화합니다(프런트 여럿이 같이 쓴다). 그 자체가 동기 연결입니다.
     */
    class SW_GAME_API MemoryServiceDatabase final : public IServiceStoreConnection
    {
    public:
        MemoryServiceDatabase();

        [[nodiscard]] ServiceStoreResult readRecord( const hashed_string& table, string_view key, ServiceRecord& outRecord ) override;
        /** @brief 결과 정보를 받지 않는 커밋입니다. 가상 함수에 기본 인자를 두면 부르는 형식의 값이 쓰여 오버로드로 둔다. 결과 정보가 필요하면 `ServiceCommitRunner::commitOnce` 를 쓴다. */
        [[nodiscard]] ServiceStoreResult commit( const ServiceTransaction& transaction ) { return commit( transaction, nullptr ); }

        /** @brief 해당 종류의 호출을 @p skipCount 번 흘려보낸 뒤 한 번 @p fault 를 일으킵니다(테스트). None 이면 설정해 둔 것을 해제합니다. */
        void   armFault( ServiceStoreFault fault, int32 skipCount = 0 );
        uint64 getCommitCount() const;
        int32  countRecords( const hashed_string& table ) const;
        /** @brief 모든 테이블, 키, 바이트를 정해진 순서로 해시합니다(버전은 뺀다). 실패 주입 전후 "아무것도 바뀌지 않았다" 를 확인합니다. */
        uint64 computeContentHash() const;

    protected:
        // 기반(`IServiceStoreConnection`)이 보호로 둔 쓰기 · 목록 경로라 접근을 맞춘다 — 밖에서는 `ServiceCommitRunner` · `ServiceRecordReader`(기반 참조)로만 부른다
        [[nodiscard]] ServiceStoreResult listRecords( const hashed_string& table, const ServiceListQuery& query, vector<ServiceRecord>& outListRecord ) override;
        [[nodiscard]] ServiceStoreResult commit( const ServiceTransaction& transaction, ServiceCommitResult* pOutInfo ) override;

    private:
        friend class MemoryServiceSnapshot; // 한 잠금 구간에서 표를 복사한다

        struct Entry
        {
            SecretBytes _bytes{}; ///< 레코드 바이트(`ServiceRecord::_bytes`)와 같은 형식 — 덮이거나 지워질 때 지운다
            uint64      _version{ 0 };
        };
        using Table = map<string, Entry>;

        /** @brief 잠금 안에서 부릅니다. 설정해 둔 실패가 @p fault 이고 차례가 됐으면 해제하고 true 입니다. */
        bool         consumeFault( ServiceStoreFault fault ) SW_REQUIRES_LOCK( _mutex );
        const Entry* findEntry( const hashed_string& table, string_view key ) const;
        /** @brief 목록 읽기가 레코드에 담는 것입니다. 범위 조건 재검증의 다이제스트는 키 · 버전만 쓰므로 바이트를 복사하지 않는다. */
        ENUM()
        enum class ListContent : uint8
        {
            Full = 0,
            KeyVersion,
        };
        /** @brief 잠금 안에서 부르는 목록 읽기입니다(`listRecords` 와 커밋의 범위 조건 재검증이 함께 쓴다). */
        void listLocked( const hashed_string& table, const ServiceListQuery& query, ListContent content, vector<ServiceRecord>& outListRecord ) const SW_REQUIRES_LOCK( _mutex );
        /** @brief 잠금 안에서 부릅니다(범위 조건을 `listLocked` 로 다시 읽는다). */
        ServiceStoreResult validate( const ServiceTransaction& transaction, ServiceCommitResult& outInfo ) const SW_REQUIRES_LOCK( _mutex );

    private:
        mutable mutex                       _mutex;
        unordered_map<hashed_string, Table> _mapTable;
        uint64 _commitVersion               SW_GUARDED_BY( _mutex );
        uint64 _commitCount                 SW_GUARDED_BY( _mutex );
        int32 _faultSkipCount               SW_GUARDED_BY( _mutex );
        ServiceStoreFault _armedFault       SW_GUARDED_BY( _mutex );
    };

    /**
     * @class MemoryServiceSnapshot
     * @brief 메모리 데이터의 한 시점 사본입니다. 원본의 잠금 하나 안에서 표를 복사해, 그 뒤 원본에 끼는 커밋을 보지 않습니다(스냅샷 읽기 일 — `ServiceStoreJobMode::SnapshotRead`).
     * @details 읽기만 한다 — 커밋은 `Invalid` 다. 메모리 저장소는 테스트 · 개발용이라 복사 비용을 감수한다.
     */
    class SW_GAME_API MemoryServiceSnapshot final : public IServiceStoreConnection
    {
    public:
        explicit MemoryServiceSnapshot( const MemoryServiceDatabase& source );

        [[nodiscard]] ServiceStoreResult readRecord( const hashed_string& table, string_view key, ServiceRecord& outRecord ) override;

    protected:
        [[nodiscard]] ServiceStoreResult listRecords( const hashed_string& table, const ServiceListQuery& query, vector<ServiceRecord>& outListRecord ) override;

        /** @brief 스냅샷은 읽기 전용이다 — 늘 `Invalid` 이고 아무것도 쓰지 않는다. */
        [[nodiscard]] ServiceStoreResult commit( const ServiceTransaction& transaction, ServiceCommitResult* pOutInfo ) override;

    private:
        MemoryServiceDatabase _copy; ///< 원본 표의 사본 — 읽기는 이것의 잠금만 잡는다
    };

    /**
     * @class MemoryServiceStore
     * @brief 메모리 데이터의 프런트입니다. `submit` 이 즉시 `run` 하고 완료는 `pollCompletions` 까지 쌓는다.
     */
    class SW_GAME_API MemoryServiceStore final : public ServiceStore
    {
    public:
        /** @brief @p pDatabase 는 빌려 쓴다(앞보다 오래 산다). */
        explicit MemoryServiceStore( MemoryServiceDatabase* pDatabase );
        ~MemoryServiceStore() override;

        void  submit( unique_ptr<ServiceStoreJob> job ) override;
        int32 pollCompletions() override;
        int32 getPendingCount() const override;
        void  shutdown() override;

        MemoryServiceDatabase& getDatabase() { return *_pDatabase; }

    private:
        mutable mutex                                      _mutex; ///< 완료 큐를 보호한다. `submit` 은 아무 스레드에서나 부른다
        vector<unique_ptr<ServiceStoreJob>> _listCompleted SW_GUARDED_BY( _mutex );
        MemoryServiceDatabase*                             _pDatabase;
        uint8 _bShutdown                                   SW_GUARDED_BY( _mutex );
    };
} // namespace sw
