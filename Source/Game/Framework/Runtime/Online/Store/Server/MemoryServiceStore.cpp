#include "pch.h"

#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/LogRecord.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include <algorithm>

namespace sw
{
    /**
     * @class MemoryServiceSnapshot
     * @brief 메모리 데이터의 한 시점 사본입니다. 원본의 잠금 하나 안에서 표를 복사해, 그 뒤 원본에 끼는 커밋을 보지 않습니다(스냅샷 읽기 일 — `ServiceStoreJobMode::SnapshotRead`).
     * @details 읽기만 한다 — 커밋은 `Invalid` 다. 메모리 저장소는 테스트 · 개발용이라 복사 비용을 감수한다.
     */
    class MemoryServiceSnapshot final : public IServiceStoreConnection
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

    namespace
    {
        struct MemoryServiceStoreInternal
        {
            static bool isVersionMatched( uint64 expectedVersion, uint64 currentVersion )
            {
                return expectedVersion == ServiceRecord::kAnyVersion || expectedVersion == currentVersion;
            }

            /** @brief 종료하는 중인 앞의 연결 — 모든 호출이 Unavailable 입니다. */
            class ClosedConnection final : public IServiceStoreConnection
            {
            public:
                ServiceStoreResult readRecord( const hashed_string& /*table*/, string_view /*key*/, ServiceRecord& outRecord ) override
                {
                    outRecord = ServiceRecord{};
                    return ServiceStoreResult::Unavailable;
                }

            protected:
                ServiceStoreResult listRecords( const hashed_string& /*table*/, const ServiceListQuery& /*query*/, vector<ServiceRecord>& /*outListRecord*/ ) override
                {
                    return ServiceStoreResult::Unavailable;
                }
                ServiceStoreResult commit( const ServiceTransaction& /*transaction*/, ServiceCommitResult* /*pOutInfo*/ ) override
                {
                    return ServiceStoreResult::Unavailable;
                }
            };
        };
    } // namespace

    MemoryServiceDatabase::MemoryServiceDatabase()
        : _mutex{}
        , _mapTable{}
        , _commitVersion{ 0 }
        , _commitCount{ 0 }
        , _faultSkipCount{ 0 }
        , _armedFault{ ServiceStoreFault::None }
    {
    }

    ServiceStoreResult MemoryServiceDatabase::readRecord( const hashed_string& table, string_view key, ServiceRecord& outRecord )
    {
        accessBytes( outRecord ).secureZero();
        outRecord._key.clear();
        outRecord._version = ServiceRecord::kAbsentVersion;
        if ( table.empty() || ServiceTransaction::isValidKey( key ) == false )
            return ServiceStoreResult::Invalid;
        ScopedLock<mutex> lock{ _mutex };
        if ( consumeFault( ServiceStoreFault::RejectRead ) )
            return ServiceStoreResult::Unavailable;
        const Entry* pEntry = findEntry( table, key );
        if ( pEntry == nullptr )
            return ServiceStoreResult::NotFound;
        accessBytes( outRecord ) = pEntry->_bytes;
        outRecord._version       = pEntry->_version;
        return ServiceStoreResult::Ok;
    }

    ServiceStoreResult MemoryServiceDatabase::listRecords( const hashed_string& table, const ServiceListQuery& query, vector<ServiceRecord>& outListRecord )
    {
        if ( table.empty() || query.isWellFormed() == false )
            return ServiceStoreResult::Invalid;
        ScopedLock<mutex> lock{ _mutex };
        if ( consumeFault( ServiceStoreFault::RejectRead ) )
            return ServiceStoreResult::Unavailable;
        listLocked( table, query, ListContent::Full, outListRecord );
        return ServiceStoreResult::Ok;
    }

    void MemoryServiceDatabase::listLocked( const hashed_string& table, const ServiceListQuery& query, ListContent content, vector<ServiceRecord>& outListRecord ) const
    {
        const auto tableIt = _mapTable.find( table );
        if ( tableIt == _mapTable.end() )
            return;
        const string_view keyPrefix  = query._keyPrefix;
        const string_view cursorKey  = query._cursorKey;
        const int32       maxCount   = query._maxCount;
        const Table&      entries    = tableIt->second;
        int32             addedCount = 0;
        const auto        append     = [&]( const Table::value_type& item )
        {
            ServiceRecord& record = outListRecord.emplace_back();
            record._key           = item.first;
            if ( content == ListContent::Full )
                accessBytes( record ) = item.second._bytes;
            record._version = item.second._version;
            ++addedCount;
        };
        if ( query._order == SortOrder::Ascending )
        {
            // 커서가 접두어 범위 아래면 커서 없음과 같다(SQL 의 `rkey >= 접두어 AND rkey > 커서` 와 같은 뜻). 범위 위면 빈 결과다
            const bool bFromPrefix = cursorKey.empty() || cursorKey < keyPrefix;
            auto       it          = bFromPrefix ? entries.lower_bound( keyPrefix ) : entries.upper_bound( cursorKey );
            for ( ; it != entries.end() && addedCount < maxCount; ++it )
            {
                if ( StringUtil::startsWith( it->first, keyPrefix ) == false )
                    break;
                append( *it );
            }
            return;
        }
        // 내림차순 — 커서 바로 앞(커서가 없거나 범위 끝 위면 접두어 범위 끝)에서 거꾸로 순회한다. SQL 구현과 같은 상한이다(키는 ASCII 라 범위 끝과 같은 키는 없다).
        const string upperKey = ServiceKeyUtil::makeDescendingUpperBound( keyPrefix, cursorKey );
        auto         it       = entries.lower_bound( string_view{ upperKey } );
        while ( it != entries.begin() && addedCount < maxCount )
        {
            --it;
            if ( StringUtil::startsWith( it->first, keyPrefix ) == false )
                break; // 범위 끝 아래에서 접두어가 아니면 접두어보다 작다
            append( *it );
        }
    }

    ServiceStoreResult MemoryServiceDatabase::commit( const ServiceTransaction& transaction, ServiceCommitResult* pOutInfo )
    {
        ServiceCommitResult      info;
        ScopedLock<mutex>        lock{ _mutex };
        const ServiceStoreResult validateResult = validate( transaction, info );
        if ( validateResult != ServiceStoreResult::Ok )
        {
            if ( pOutInfo != nullptr )
                *pOutInfo = info;
            return validateResult;
        }
        if ( consumeFault( ServiceStoreFault::RejectCommit ) )
            return ServiceStoreResult::Unavailable;
        ++_commitVersion;
        ++_commitCount;
        for ( const ServiceWrite& write : transaction.getWrites() )
        {
            switch ( write._type )
            {
                case ServiceWrite::Type::Put:
                {
                    Entry& entry   = _mapTable[write._table][write._key];
                    entry._bytes   = accessBytes( write );
                    entry._version = _commitVersion;
                    break;
                }
                case ServiceWrite::Type::Erase:
                {
                    const auto tableIt = _mapTable.find( write._table );
                    if ( tableIt != _mapTable.end() )
                        tableIt->second.erase( write._key );
                    break;
                }
                case ServiceWrite::Type::Require:
                case ServiceWrite::Type::RequireRange:
                {
                    break;
                }
            }
        }
        info._commitVersion = _commitVersion;
        if ( pOutInfo != nullptr )
            *pOutInfo = info;
        if ( consumeFault( ServiceStoreFault::LoseCommitReply ) )
            return ServiceStoreResult::Unavailable;
        return ServiceStoreResult::Ok;
    }

    void MemoryServiceDatabase::armFault( ServiceStoreFault fault, int32 skipCount )
    {
        ScopedLock<mutex> lock{ _mutex };
        _armedFault     = fault;
        _faultSkipCount = MathUtil::max( skipCount, 0 );
    }

    uint64 MemoryServiceDatabase::getCommitCount() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _commitCount;
    }

    int32 MemoryServiceDatabase::countRecords( const hashed_string& table ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        const auto        tableIt = _mapTable.find( table );
        return tableIt == _mapTable.end() ? 0 : static_cast<int32>( tableIt->second.size() );
    }

    uint64 MemoryServiceDatabase::computeContentHash() const
    {
        ScopedLock<mutex>     lock{ _mutex };
        vector<hashed_string> listTable;
        listTable.reserve( _mapTable.size() );
        for ( const auto& [table, entries] : _mapTable )
        {
            if ( entries.empty() == false )
                listTable.push_back( table );
        }
        VectorUtil::sort( listTable, HashedStringLexicalLess{} );
        // 칸마다 길이를 앞에 둔다. 이어 붙이기만 하면 키 "ab" + 값 "c" 와 키 "a" + 값 "bc" 가 같은 해시가 된다.
        Hasher hasher;
        for ( const hashed_string& table : listTable )
        {
            hasher.add( table );
            for ( const auto& [key, entry] : _mapTable.find( table )->second )
            {
                hasher.add( key, TextCase::Exact );
                hasher.add( static_cast<uint64>( entry._bytes.size() ) );
                hasher.add( entry._bytes.reveal().data(), entry._bytes.size() );
            }
        }
        return hasher.finish();
    }

    bool MemoryServiceDatabase::consumeFault( ServiceStoreFault fault )
    {
        if ( _armedFault != fault )
            return false;
        if ( _faultSkipCount > 0 )
        {
            --_faultSkipCount;
            return false;
        }
        _armedFault = ServiceStoreFault::None;
        return true;
    }

    const MemoryServiceDatabase::Entry* MemoryServiceDatabase::findEntry( const hashed_string& table, string_view key ) const
    {
        const auto tableIt = _mapTable.find( table );
        if ( tableIt == _mapTable.end() )
            return nullptr;
        const auto entryIt = tableIt->second.find( key );
        return entryIt == tableIt->second.end() ? nullptr : &entryIt->second;
    }

    ServiceStoreResult MemoryServiceDatabase::validate( const ServiceTransaction& transaction, ServiceCommitResult& outInfo ) const
    {
        if ( transaction.isWellFormed() == false )
            return ServiceStoreResult::Invalid;
        const vector<ServiceWrite>& listWrite = transaction.getWrites();
        for ( size_t writeIndex = 0; writeIndex < listWrite.size(); ++writeIndex )
        {
            const ServiceWrite& write = listWrite[writeIndex];
            if ( write._type == ServiceWrite::Type::RequireRange )
            {
                // 쓰기를 적용하기 전에 잠금 안에서 범위를 다시 읽는다 — 이 트랜잭션의 쓰기는 견줄 대상이 아니다
                vector<ServiceRecord> listRecord;
                listLocked( write._table, ServiceListQuery{ write._key, write._range._cursorKey, write._range._maxCount, write._range._order }, ListContent::KeyVersion, listRecord );
                if ( ServiceTransaction::computeRangeDigest( listRecord, 0 ) != write._range._digest )
                {
                    outInfo._conflictIndex = static_cast<int32>( writeIndex );
                    return ServiceStoreResult::Conflict;
                }
                continue;
            }
            const Entry* pEntry         = findEntry( write._table, write._key );
            const uint64 currentVersion = pEntry == nullptr ? ServiceRecord::kAbsentVersion : pEntry->_version;
            if ( MemoryServiceStoreInternal::isVersionMatched( write._expectedVersion, currentVersion ) == false )
            {
                outInfo._conflictIndex = static_cast<int32>( writeIndex );
                return ServiceStoreResult::Conflict;
            }
        }
        return ServiceStoreResult::Ok;
    }

    MemoryServiceSnapshot::MemoryServiceSnapshot( const MemoryServiceDatabase& source )
        : _copy{}
    {
        ScopedLock<mutex> lock{ source._mutex };
        ScopedLock<mutex> copyLock{ _copy._mutex }; // 사본은 아직 아무도 보지 않지만 잠금 규칙(`SW_GUARDED_BY`)을 지킨다
        _copy._mapTable      = source._mapTable;
        _copy._commitVersion = source._commitVersion;
    }

    ServiceStoreResult MemoryServiceSnapshot::readRecord( const hashed_string& table, string_view key, ServiceRecord& outRecord )
    {
        return _copy.readRecord( table, key, outRecord );
    }

    ServiceStoreResult MemoryServiceSnapshot::listRecords( const hashed_string& table, const ServiceListQuery& query, vector<ServiceRecord>& outListRecord )
    {
        return _copy.listRecords( table, query, outListRecord );
    }

    ServiceStoreResult MemoryServiceSnapshot::commit( const ServiceTransaction& /*transaction*/, ServiceCommitResult* /*pOutInfo*/ )
    {
        return ServiceStoreResult::Invalid;
    }

    MemoryServiceStore::MemoryServiceStore( MemoryServiceDatabase* pDatabase )
        : _mutex{}
        , _listCompleted{}
        , _pDatabase{ pDatabase }
        , _bShutdown{ SW_FALSE }
    {
    }

    MemoryServiceStore::~MemoryServiceStore()
    {
        // 회수하지 않은 일은 complete 없이 버린다 — 서비스가 먼저 종료해 complete 가 가리킬 곳이 없다(SQL 구현도 같다).
        ScopedLock<mutex> lock{ _mutex };
        _listCompleted.clear();
    }

    void MemoryServiceStore::submit( unique_ptr<ServiceStoreJob> job )
    {
        bool bShutdown = false;
        {
            ScopedLock<mutex> lock{ _mutex };
            bShutdown = _bShutdown == SW_TRUE;
        }
        job->setLogContext( LogContext::getCurrent() );
        {
            ScopedLogContext scope( job->getLogContext() );
            if ( bShutdown )
            {
                MemoryServiceStoreInternal::ClosedConnection closed;
                job->markCancelled(); // 종료 때문에 실행하지 못한 일이다 — 저장소 고장과 가른다
                job->execute( closed, _commitStats );
            }
            else if ( job->isSnapshotRead() )
            {
                MemoryServiceSnapshot snapshot( *_pDatabase ); // 한 잠금 구간의 사본 — 일이 도는 동안 끼는 커밋을 보지 않는다
                job->execute( snapshot, _commitStats );
            }
            else
            {
                job->execute( *_pDatabase, _commitStats );
            }
        }
        ScopedLock<mutex> lock{ _mutex };
        _listCompleted.push_back( std::move( job ) );
    }

    int32 MemoryServiceStore::pollCompletions()
    {
        // complete 안에서 새 일을 맡길 수 있다 — 꺼낸 목록을 따로 돌고, 새로 쌓인 것은 다음 poll 이 회수한다(SQL 구현과 같은 순서 약속).
        vector<unique_ptr<ServiceStoreJob>> listReady;
        {
            ScopedLock<mutex> lock{ _mutex };
            listReady.swap( _listCompleted );
        }
        for ( unique_ptr<ServiceStoreJob>& job : listReady )
        {
            ScopedLogContext scope( job->getLogContext() ); // 문맥 없는 스레드에서 거둬도 맡긴 요청의 꼬리표로
            job->complete();
        }
        return static_cast<int32>( listReady.size() );
    }

    int32 MemoryServiceStore::getPendingCount() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return static_cast<int32>( _listCompleted.size() );
    }

    void MemoryServiceStore::shutdown()
    {
        ScopedLock<mutex> lock{ _mutex };
        _bShutdown = SW_TRUE;
    }
} // namespace sw
