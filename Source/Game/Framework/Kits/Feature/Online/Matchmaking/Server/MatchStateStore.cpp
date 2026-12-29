#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchStateStore.h"

#include "Core/Log/Logger.h"
#include "Core/Serialization/ByteReader.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchServerRoster.h"
#include "Game/Framework/Runtime/Online/Service/OnlineLimit.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

namespace sw
{
    namespace
    {
        struct MatchStateStoreInternal
        {
            static constexpr size_t kHeaderSize = sizeof( uint32 ) + sizeof( uint64 ); ///< 형식 판 + 순번

            static const ServiceOpaqueTable& getTable()
            {
                static const ServiceOpaqueTable kTable{ MatchStateStore::kTableName };
                return kTable;
            }

            /** @brief 레코드를 읽어 순번과 게임 바이트를 나눕니다. 형식이 다르면 false 입니다. */
            static bool decode( const vector<uint8>& bytes, uint64& outSequence, vector<uint8>& outPayload )
            {
                ByteReader   reader( bytes.data(), bytes.size() );
                const uint32 version = reader.readUint32();
                outSequence          = reader.readUint64();
                if ( reader.hasFailed() || version != MatchStateStore::kRecordVersion )
                    return false;
                outPayload.assign( bytes.begin() + kHeaderSize, bytes.end() );
                return true;
            }

            /** @brief 지난 상태를 읽는 일입니다. */
            class ReadJob final : public ServiceStoreJob
            {
            public:
                ReadJob( shared_ptr<MatchStateStore::Shared> pShared, string key, uint64 oldestSequence )
                    : _pShared{ std::move( pShared ) }
                    , _key{ std::move( key ) }
                    , _payload{}
                    , _oldestSequence{ oldestSequence }
                    , _sequence{ 0 }
                {
                }

                void complete() override
                {
                    scoped_lock<mutex> lock{ _pShared->_mutex };
                    if ( _pShared->_bLoaded == false )
                        _pShared->_loaded = std::move( _payload ); // 읽는 사이에 맡긴 쓰기가 있으면 그것이 더 새 값이다
                    _pShared->_loadedSequence = _sequence;
                    _pShared->_bLoaded        = true;
                    --_pShared->_pendingCount;
                }

            private:
                void run( ServiceReadSetConnection& connection ) override
                {
                    ServiceRecord            record;
                    const ServiceStoreResult result = connection.readRecord( getTable().getName(), _key, record );
                    if ( result == ServiceStoreResult::NotFound )
                        return;
                    if ( result != ServiceStoreResult::Ok )
                    {
                        SW_LOG_ERROR_ID( "MatchStateStore.ReadFailed", "경기 상태를 읽지 못해 새 경기로 시작합니다 (저장소 결과 %#)", static_cast<int32>( result ) );
                        return;
                    }
                    const SecretBytes stored = ServiceOpaqueTable::takeBytes( record );
                    if ( decode( stored.reveal(), _sequence, _payload ) == false )
                    {
                        SW_LOG_ERROR_ID( "MatchStateStore.Corrupt", "저장한 경기 상태의 형식이 달라 버립니다" );
                        _payload.clear();
                        return;
                    }
                    if ( _sequence < _oldestSequence )
                        _payload.clear(); // 수명이 지난 상태다
                }

            private:
                shared_ptr<MatchStateStore::Shared> _pShared;
                string                              _key;
                vector<uint8>                       _payload;
                uint64                              _oldestSequence;
                uint64                              _sequence;
            };

            /** @brief 상태 하나를 순번 조건으로 쓰는 일입니다. */
            class WriteJob final : public ServiceStoreJob
            {
            public:
                WriteJob( shared_ptr<MatchStateStore::Shared> pShared, string key, vector<uint8> record, uint64 sequence )
                    : _pShared{ std::move( pShared ) }
                    , _key{ std::move( key ) }
                    , _record{ std::move( record ) }
                    , _sequence{ sequence }
                    , _result{ ServiceStoreResult::Ok }
                {
                }

                void complete() override
                {
                    if ( _result != ServiceStoreResult::Ok )
                        SW_LOG_ERROR_ID( "MatchStateStore.WriteFailed", "경기 상태를 저장하지 못했습니다 (저장소 결과 %#)", static_cast<int32>( _result ) );
                    scoped_lock<mutex> lock{ _pShared->_mutex };
                    --_pShared->_pendingCount;
                }

            private:
                void run( ServiceReadSetConnection& connection ) override
                {
                    for ( int32 attemptIndex = 0; attemptIndex < OnlineLimit::kMaxConflictRetry; ++attemptIndex )
                    {
                        ServiceRecord            stored;
                        const ServiceStoreResult read = connection.readRecord( getTable().getName(), _key, stored );
                        if ( read != ServiceStoreResult::Ok && read != ServiceStoreResult::NotFound )
                        {
                            _result = read;
                            return;
                        }
                        const uint64      version  = stored._version;
                        const SecretBytes bytes    = ServiceOpaqueTable::takeBytes( stored );
                        uint64            sequence = 0;
                        vector<uint8>     payload;
                        const bool        bNewerStored = decode( bytes.reveal(), sequence, payload ) && sequence >= _sequence;
                        if ( bNewerStored )
                        {
                            _result = ServiceStoreResult::Ok; // 뒤에 맡긴 쓰기가 먼저 끝났다
                            return;
                        }
                        ServiceTransaction transaction;
                        transaction.put( getTable(), _key, SecretBytes( _record.data(), _record.size() ), version );
                        _result = ServiceCommitRunner::commitOnce( connection, transaction );
                        if ( _result != ServiceStoreResult::Conflict )
                            return;
                    }
                }

            private:
                shared_ptr<MatchStateStore::Shared> _pShared;
                string                              _key;
                vector<uint8>                       _record;
                uint64                              _sequence;
                ServiceStoreResult                  _result;
            };
        };
    } // namespace

    MatchStateStore::MatchStateStore()
        : _pShared{ make_shared<Shared>() }
        , _policy{}
        , _key{}
        , _pStore{ nullptr }
        , _pAgent{ nullptr }
        , _lastSequence{ 0 }
    {
    }

    void MatchStateStore::initialize( ServiceStore* pStore, uint64 serverID, const MatchStateSettings& policy, const MatchServerRoster* pAgent )
    {
        SW_ASSERT( pStore != nullptr );
        _pStore = pStore;
        _pAgent = pAgent;
        _policy = policy;
        _key    = ServiceKeyUtil::makeHex64( serverID );
    }

    void MatchStateStore::startLoading( UnixMilliseconds now )
    {
        SW_ASSERT( _pStore != nullptr );
        const int64  oldest         = now.count() - _policy._lifetime.toMilliseconds();
        const uint64 oldestSequence = oldest > 0 ? static_cast<uint64>( oldest ) : 0;
        {
            scoped_lock<mutex> lock{ _pShared->_mutex };
            ++_pShared->_pendingCount;
        }
        _pStore->submit( make_unique<MatchStateStoreInternal::ReadJob>( _pShared, _key, oldestSequence ) );
    }

    int32 MatchStateStore::getPendingCount() const
    {
        scoped_lock<mutex> lock{ _pShared->_mutex };
        return _pShared->_pendingCount;
    }

    bool MatchStateStore::tryGetLoaded( vector<uint8>& outBytes ) const
    {
        scoped_lock<mutex> lock{ _pShared->_mutex };
        if ( _pShared->_bLoaded == false )
            return false;
        outBytes = _pShared->_loaded;
        return true;
    }

    void MatchStateStore::save( const vector<uint8>& bytes, UnixMilliseconds now )
    {
        if ( bytes.size() > static_cast<size_t>( _policy._maxBytes ) )
        {
            SW_LOG_ERROR_ID( "MatchStateStore.TooLarge", "경기 상태 %# B 가 상한 %# B 를 넘어 저장하지 않습니다", bytes.size(), _policy._maxBytes );
            return;
        }
        submitWrite( bytes, now );
    }

    void MatchStateStore::remove( UnixMilliseconds now )
    {
        submitWrite( vector<uint8>{}, now );
    }

    void MatchStateStore::flush()
    {
        if ( _pStore == nullptr )
            return;
        _pStore->flushUntilIdle( [this]
        { return getPendingCount() == 0; }, []
        { return 0; } );
    }

    uint64 MatchStateStore::findMatchID( AccountID accountID ) const
    {
        const MatchServerRoster::PlayerSlot* const pSeat = _pAgent != nullptr ? _pAgent->findSeat( accountID ) : nullptr;
        return pSeat != nullptr ? pSeat->_matchID : 0;
    }

    void MatchStateStore::submitWrite( vector<uint8> bytes, UnixMilliseconds now )
    {
        if ( _pStore == nullptr )
            return;
        uint64 loadedSequence = 0;
        {
            scoped_lock<mutex> lock{ _pShared->_mutex };
            loadedSequence     = _pShared->_loadedSequence;
            _pShared->_loaded  = bytes; // 같은 프로세스에서 월드를 다시 열면 기동 때 읽은 값이 아니라 지금 저장한 값을 본다
            _pShared->_bLoaded = true;
            ++_pShared->_pendingCount;
        }
        // 순번은 쓴 시각이되 늘 앞의 것보다 크다(같은 밀리초의 두 번 · 뒤로 간 시계)
        const uint64 floor    = _lastSequence > loadedSequence ? _lastSequence : loadedSequence;
        const uint64 nowCount = static_cast<uint64>( now.count() );
        _lastSequence         = nowCount > floor ? nowCount : floor + 1;

        vector<uint8> record;
        record.reserve( MatchStateStoreInternal::kHeaderSize + bytes.size() );
        ByteWriter writer( record );
        writer.writeUint32( kRecordVersion );
        writer.writeUint64( _lastSequence );
        writer.writeBytes( bytes.data(), bytes.size() );
        _pStore->submit( make_unique<MatchStateStoreInternal::WriteJob>( _pShared, _key, std::move( record ), _lastSequence ) );
    }
} // namespace sw
