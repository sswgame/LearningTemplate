#include "pch.h"

#include "Game/Samples/Hub/Server/HubProfileStore.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Serialization/BitWriter.h"

#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceReadSetConnection.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

namespace sw
{
    namespace
    {
        struct HubProfileStoreInternal
        {
            /** @brief 진행 하나를 읽는 일입니다. */
            class ReadJob final : public ServiceStoreJob
            {
            public:
                ReadJob( shared_ptr<HubProfileStore::Inbox> pInbox, uint64 accountID )
                    : _pInbox{ std::move( pInbox ) }
                    , _completion{}
                {
                    _completion._accountID = accountID;
                }

                void complete() override { _pInbox->push( std::move( _completion ) ); }

            private:
                void run( ServiceReadSetConnection& connection ) override
                {
                    _completion._result = HubProfileStore::getTable().read( connection, HubProfileStoreInternal::makeRecordKey( _completion._accountID ), _completion._profile, &_completion._version );
                    if ( _completion._result == ServiceStoreResult::Ok && HubProfileStore::encodeRecord( _completion._profile, _completion._bytes ) == false )
                        _completion._result = ServiceStoreResult::Corrupt; // 읽은 값이 선언 범위 밖이다
                }

            private:
                shared_ptr<HubProfileStore::Inbox> _pInbox;
                HubProfileStore::Completion        _completion;
            };

            /** @brief 진행 하나를 판 조건으로 쓰는 일입니다. 결과는 여기서 로그로 남긴다 — 링크가 먼저 내려가도 저장 여부가 남는다. */
            class WriteJob final : public ServiceStoreJob
            {
            public:
                WriteJob( shared_ptr<HubProfileStore::Inbox> pInbox, uint64 accountID, const HubProfile& profile, vector<uint8> bytes, uint64 expectedVersion )
                    : _pInbox{ std::move( pInbox ) }
                    , _completion{}
                    , _expectedVersion{ expectedVersion }
                {
                    _completion._accountID = accountID;
                    _completion._profile   = profile;
                    _completion._bytes     = std::move( bytes );
                    _completion._bWrite    = SW_TRUE;
                }

                void complete() override
                {
                    if ( _completion._result == ServiceStoreResult::Ok )
                    {
                        SW_LOG_INFO_ID( "Hub.ProfileSaved", "[Hub] profile of account %# saved", _completion._accountID );
                    }
                    else if ( isCancelled() == false ) // 종료 중 취소는 저장소가 내려가는 길이다 — 고장과 가른다
                    {
                        SW_LOG_ERROR_ID( "Hub.ProfileSaveFailed", "[Hub] profile of account %# was not saved (store result %#)", _completion._accountID,
                                         static_cast<int32>( _completion._result ) );
                    }
                    _pInbox->push( std::move( _completion ) );
                }

            private:
                void run( ServiceReadSetConnection& connection ) override
                {
                    ServiceTransaction transaction;
                    transaction.put( HubProfileStore::getTable(), HubProfileStoreInternal::makeRecordKey( _completion._accountID ), _completion._profile, _expectedVersion );
                    ServiceCommitResult info;
                    _completion._result  = ServiceCommitRunner::commitOnce( connection, transaction, &info );
                    _completion._version = info._commitVersion;
                }

            private:
                shared_ptr<HubProfileStore::Inbox> _pInbox;
                HubProfileStore::Completion        _completion;
                uint64                             _expectedVersion;
            };

            /** @brief 바닥 레코드를 읽는 일입니다. */
            class GroundReadJob final : public ServiceStoreJob
            {
            public:
                GroundReadJob( shared_ptr<HubProfileStore::Inbox> pInbox, string key )
                    : _pInbox{ std::move( pInbox ) }
                    , _completion{}
                    , _key{ std::move( key ) }
                {
                }

                void complete() override { _pInbox->push( std::move( _completion ) ); }

            private:
                void run( ServiceReadSetConnection& connection ) override
                {
                    _completion._result = HubProfileStore::getGroundTable().read( connection, _key, _completion._record, &_completion._version );
                }

            private:
                shared_ptr<HubProfileStore::Inbox> _pInbox;
                HubProfileStore::GroundCompletion  _completion;
                string                             _key;
            };

            /** @brief 바닥과 계정들의 진행을 한 트랜잭션으로 쓰는 일입니다. 결과는 여기서 로그로 남긴다(`WriteJob` 과 같다). */
            class ExchangeJob final : public ServiceStoreJob
            {
            public:
                ExchangeJob( shared_ptr<HubProfileStore::Inbox> pInbox, HubProfileStore::GroundCompletion completion, string key, uint64 expectedVersion )
                    : _pInbox{ std::move( pInbox ) }
                    , _completion{ std::move( completion ) }
                    , _key{ std::move( key ) }
                    , _expectedVersion{ expectedVersion }
                {
                }

                void complete() override
                {
                    const uint32 accountCount = static_cast<uint32>( _completion._listAccount.size() );
                    if ( _completion._result == ServiceStoreResult::Ok )
                    {
                        SW_LOG_INFO_ID( "Hub.GroundSaved", "[Hub] 바닥의 아이템 %# 개와 계정 %# 개의 진행을 함께 저장했다", static_cast<uint32>( _completion._record._listItem.size() ), accountCount );
                    }
                    else if ( isCancelled() == false ) // 종료 중 취소는 고장이 아니다
                    {
                        SW_LOG_ERROR_ID( "Hub.GroundSaveFailed", "[Hub] 바닥의 아이템과 계정 %# 개의 진행을 저장하지 못했다(저장소 결과 %#) - 저장소의 것으로 되돌린다", accountCount,
                                         static_cast<int32>( _completion._result ) );
                    }
                    _pInbox->push( std::move( _completion ) );
                }

            private:
                void run( ServiceReadSetConnection& connection ) override
                {
                    ServiceTransaction transaction;
                    transaction.put( HubProfileStore::getGroundTable(), _key, _completion._record, _expectedVersion );
                    for ( const HubProfileStore::AccountWrite& write : _completion._listAccount )
                    {
                        transaction.put( HubProfileStore::getTable(), HubProfileStoreInternal::makeRecordKey( write._accountID ), write._profile, write._expectedVersion );
                    }
                    ServiceCommitResult info;
                    _completion._result  = ServiceCommitRunner::commitOnce( connection, transaction, &info );
                    _completion._version = info._commitVersion;
                }

            private:
                shared_ptr<HubProfileStore::Inbox> _pInbox;
                HubProfileStore::GroundCompletion  _completion;
                string                             _key;
                uint64                             _expectedVersion;
            };

            /** @brief 계정 id 의 레코드 키입니다(`a` + 16자 16 진수 — 키 규칙 `[0-9a-z_./-]` 안). */
            static string makeRecordKey( uint64 accountID )
            {
                string key = "a";
                ServiceKeyUtil::appendHex64( key, accountID );
                return key;
            }
        };
    } // namespace

    HubProfileStore::HubProfileStore()
        : _source{}
        , _pInbox{ make_shared<Inbox>() }
        , _mapAccount{}
        , _listCompletionScratch{}
        , _listGroundScratch{}
        , _ground{}
        , _groundUpdate{}
        , _savedCount{ 0 }
        , _skippedSaveCount{ 0 }
        , _pendingJobCount{ 0 }
    {
    }

    const ServiceRecordTable<HubProfile>& HubProfileStore::getTable()
    {
        static const ServiceRecordTable<HubProfile> s_table{ HubProfileStore::kTableName };
        return s_table;
    }

    const ServiceRecordTable<HubGroundRecord>& HubProfileStore::getGroundTable()
    {
        static const ServiceRecordTable<HubGroundRecord> s_table{ HubProfileStore::kGroundTableName };
        return s_table;
    }

    bool HubProfileStore::encodeRecord( const HubProfile& profile, vector<uint8>& outBytes )
    {
        // 진행(레벨 · 코인)은 비밀이 아니다. 견주기 · 대기열이 쓰는 평범한 바이트로 옮긴다
        SecretBytes bytes;
        const bool  bEncoded = getTable().encode( profile, bytes );
        outBytes             = bytes.reveal();
        return bEncoded;
    }

    ServiceStore* HubProfileStore::findBoundStore() const
    {
        return _source.isBound() ? _source()._pStore : nullptr;
    }

    ServiceStore* HubProfileStore::findStoreOrPushFailure( const utf8* pPurpose, uint64 accountID, bool bWrite ) const
    {
        ServiceStore* const pStore = findBoundStore();
        if ( pStore != nullptr )
            return pStore;
        SW_LOG_ERROR_ID( "Hub.ProfileStoreMissing", "[Hub] no profile store for the %# of account %# - the dedicated server's online services (store) are not running", pPurpose,
                         accountID );
        Completion failed;
        failed._accountID = accountID;
        failed._bWrite    = bWrite ? SW_TRUE : SW_FALSE;
        _pInbox->push( std::move( failed ) ); // 다음 `poll` 이 받지 않은 일로 낸다
        return nullptr;
    }

    bool HubProfileStore::waitCompletions( const Deadline& deadline ) const
    {
        ServiceStore* const pStore = findBoundStore();
        if ( pStore == nullptr )
            return false;
        (void)pStore->waitCompletions( deadline );
        return true;
    }

    void HubProfileStore::requestLoad( uint64 accountID )
    {
        AccountState& state = _mapAccount[accountID];
        state._bReleased    = SW_FALSE; // 다시 들어왔다 — 읽기가 기억을 다시 채운다
        if ( state._bWriting || ContainerUtil::contains( _ground._mapQueuedProfile, accountID ) )
        {
            state._bLoadWaiting = SW_TRUE; // 남은 쓰기 뒤에 읽는다 — 끊긴 접속의 저장을 재접속이 읽는다
            return;
        }
        submitRead( accountID );
    }

    void HubProfileStore::submitRead( uint64 accountID )
    {
        ++_pendingJobCount;
        ServiceStore* const pStore = findStoreOrPushFailure( "read", accountID, false );
        if ( pStore == nullptr )
            return;
        pStore->submit( make_unique<HubProfileStoreInternal::ReadJob>( _pInbox, accountID ) );
    }

    bool HubProfileStore::requestSave( uint64 accountID, const HubProfile& profile )
    {
        const auto iter = _mapAccount.find( accountID );
        if ( iter == _mapAccount.end() || iter->second._bKnown == SW_FALSE )
        {
            SW_LOG_ERROR_ID( "Hub.ProfileSaveUnread", "[Hub] profile of account %# was not saved - it was never read, so its stored version is unknown", accountID );
            return false;
        }
        vector<uint8> bytes;
        if ( encodeRecord( profile, bytes ) == false )
        {
            SW_LOG_ERROR_ID( "Hub.ProfileOutOfRange", "[Hub] profile of account %# was not saved - a value is outside its declared range (level %#, coins %#)", accountID,
                             profile._level, profile._coins );
            return false;
        }
        // 기다리는 교환보다 먼저 쓰면 버린 아이템이 없는 진행이나 주운 아이템이 있는 진행이 바닥과 따로 저장된다. 교환에 합친다
        const auto queuedIt = _ground._mapQueuedProfile.find( accountID );
        if ( queuedIt != _ground._mapQueuedProfile.end() )
        {
            queuedIt->second = profile;
            return true;
        }
        AccountState&        state  = iter->second;
        const vector<uint8>& latest = state._bQueued ? state._queuedBytes : state._bWriting ? state._writingBytes
                                                                                            : state._storedBytes;
        // 견주기는 직렬화한 바이트로 한다 — 진행에 칸이 늘어도 `write` 가 싣는 한 놓치지 않는다.
        if ( latest == bytes )
        {
            ++_skippedSaveCount;
            return false;
        }
        if ( state._bWriting )
        {
            state._queuedBytes   = std::move( bytes ); // 앞 쓰기가 끝나면 그 판으로 맡긴다(가장 새 것만)
            state._queuedProfile = profile;
            state._bQueued       = SW_TRUE;
            return true;
        }
        submitWrite( accountID, state, profile, std::move( bytes ) );
        return true;
    }

    void HubProfileStore::submitWrite( uint64 accountID, AccountState& state, const HubProfile& profile, vector<uint8> bytes )
    {
        state._bWriting     = SW_TRUE;
        state._writingBytes = bytes;
        ++_pendingJobCount;
        ServiceStore* const pStore = findStoreOrPushFailure( "save", accountID, true );
        if ( pStore == nullptr )
            return;
        pStore->submit( make_unique<HubProfileStoreInternal::WriteJob>( _pInbox, accountID, profile, std::move( bytes ), state._version ) );
    }

    void HubProfileStore::releaseAccount( uint64 accountID )
    {
        const auto iter = _mapAccount.find( accountID );
        if ( iter == _mapAccount.end() )
            return;
        iter->second._bReleased = SW_TRUE;
        if ( settleAccount( accountID, iter->second ) )
            _mapAccount.erase( iter );
    }

    bool HubProfileStore::settleAccount( uint64 accountID, AccountState& state )
    {
        if ( state._bWriting || ContainerUtil::contains( _ground._mapQueuedProfile, accountID ) )
            return false;
        if ( state._bReleased == SW_TRUE )
            return true; // 기다리던 읽기를 청한 접속도 떠났다(다시 청하면 `requestLoad` 가 표시를 지운다) — 읽지 않고 잊는다
        if ( state._bLoadWaiting )
        {
            state._bLoadWaiting = SW_FALSE;
            submitRead( accountID );
        }
        return false;
    }

    void HubProfileStore::settleAccountByID( uint64 accountID )
    {
        const auto iter = _mapAccount.find( accountID );
        if ( iter != _mapAccount.end() && settleAccount( accountID, iter->second ) )
            _mapAccount.erase( iter );
    }

    bool HubProfileStore::requestGroundLoad()
    {
        const HubServiceStorage storage = _source.isBound() ? _source() : HubServiceStorage{};
        if ( storage._pStore == nullptr || _ground._bBusy == SW_TRUE )
            return false;
        _ground._bBusy = SW_TRUE;
        _ground._key.clear();
        ServiceKeyUtil::appendHex64( _ground._key, storage._serverID );
        ++_pendingJobCount;
        storage._pStore->submit( make_unique<HubProfileStoreInternal::GroundReadJob>( _pInbox, _ground._key ) );
        return true;
    }

    void HubProfileStore::requestExchange( const HubGroundRecord& record, const vector<HubExchangeProfile>& listProfile )
    {
        _ground._queuedRecord = record;
        _ground._bQueued      = SW_TRUE;
        for ( const HubExchangeProfile& entry : listProfile )
        {
            _ground._mapQueuedProfile.insert_or_assign( entry._accountID, entry._profile );
            const auto iter = _mapAccount.find( entry._accountID );
            if ( iter != _mapAccount.end() )
                iter->second._bQueued = SW_FALSE; // 이 교환이 더 새 진행을 쓴다
        }
        submitQueuedExchange();
    }

    void HubProfileStore::submitQueuedExchange()
    {
        if ( _ground._bQueued == SW_FALSE || _ground._bBusy == SW_TRUE )
            return;
        // shortcut: 저장소 왕복 한 번 사이에 가방을 바꾼 계정이 한 트랜잭션의 쓰기 상한(`ServiceTransaction::kMaxWriteCount`)을 넘으면 커밋이 Invalid 로 진다.
        // 그만한 인원의 허브가 생기면 가방이 바뀐 사람 모두가 아니라 버리고 주운 사람만 싣게 좁힌다
        GroundCompletion exchange;
        exchange._bWrite = SW_TRUE;
        exchange._record = _ground._queuedRecord;
        bool bEveryKnown = _ground._bKnown == SW_TRUE;
        for ( const auto& entry : _ground._mapQueuedProfile )
        {
            const auto iter   = _mapAccount.find( entry.first );
            const bool bFound = iter != _mapAccount.end();
            if ( bFound && iter->second._bWriting )
                return; // 그 쓰기가 끝나면 `poll` 이 다시 부른다
            AccountWrite& write = exchange._listAccount.emplace_back();
            write._accountID    = entry.first;
            write._profile      = entry.second;
            const bool bKnown   = bFound && iter->second._bKnown;
            if ( bKnown )
                write._expectedVersion = iter->second._version;
            const bool bWritable = bKnown && encodeRecord( write._profile, write._bytes );
            bEveryKnown          = bEveryKnown && bWritable;
        }
        if ( bEveryKnown == false )
        {
            SW_LOG_ERROR_ID( "Hub.GroundSaveUnread", "[Hub] 바닥의 아이템을 저장하지 않았다 - 바닥이나 바꾼 계정의 저장된 판을 모른다. 저장소의 것으로 되돌린다" );
            failExchange( {} );
            return;
        }
        _ground._bQueued = SW_FALSE;
        _ground._bBusy   = SW_TRUE;
        _ground._mapQueuedProfile.clear();
        for ( const AccountWrite& write : exchange._listAccount )
        {
            AccountState& state = _mapAccount[write._accountID];
            state._bWriting     = SW_TRUE;
            state._writingBytes = write._bytes;
        }
        ++_pendingJobCount;
        if ( ServiceStore* const pStore = findBoundStore() )
            pStore->submit( make_unique<HubProfileStoreInternal::ExchangeJob>( _pInbox, std::move( exchange ), _ground._key, _ground._version ) );
        else
            _pInbox->push( std::move( exchange ) ); // 결과는 처음 값(Unavailable)이다
    }

    void HubProfileStore::failExchange( const vector<uint64>& listAccountID )
    {
        vector<uint64> listFailed = listAccountID;
        for ( const auto& entry : _ground._mapQueuedProfile )
        {
            listFailed.push_back( entry.first ); // 되돌릴 바닥 위에 쌓은 교환이라 함께 진다
        }
        _ground._mapQueuedProfile.clear();
        _ground._bQueued     = SW_FALSE;
        _ground._bKnown      = SW_FALSE;
        _groundUpdate._bLost = SW_TRUE;
        for ( const uint64 accountID : listFailed )
        {
            _groundUpdate._listFailedAccount.push_back( accountID );
            const auto iter = _mapAccount.find( accountID );
            if ( iter == _mapAccount.end() )
                continue;
            iter->second._bKnown  = SW_FALSE;
            iter->second._bQueued = SW_FALSE;
            settleAccountByID( accountID );
        }
    }

    void HubProfileStore::finishGround( GroundCompletion& completion )
    {
        _ground._bBusy = SW_FALSE;
        const bool bOk = completion._result == ServiceStoreResult::Ok;
        if ( completion._bWrite == SW_FALSE )
        {
            if ( bOk == false && completion._result != ServiceStoreResult::NotFound ) // 없음은 처음 서는 서버다
            {
                SW_LOG_ERROR_ID( "Hub.GroundLoadFailed", "[Hub] 바닥의 아이템을 읽지 못했다(저장소 결과 %#) - 읽을 때까지 바닥을 저장하지 못한다", static_cast<int32>( completion._result ) );
                return;
            }
            _ground._bKnown             = SW_TRUE;
            _ground._version            = completion._version;
            _groundUpdate._loadedRecord = std::move( completion._record );
            return;
        }
        vector<uint64> listAccountID;
        for ( AccountWrite& write : completion._listAccount )
        {
            listAccountID.push_back( write._accountID );
            const auto iter = _mapAccount.find( write._accountID );
            if ( iter == _mapAccount.end() )
                continue; // 링크가 다시 서며 기억을 비웠다
            iter->second._bWriting = SW_FALSE;
            if ( bOk == false )
                continue;
            iter->second._storedBytes = std::move( write._bytes );
            iter->second._version     = completion._version;
        }
        if ( bOk == false )
        {
            failExchange( listAccountID );
            return;
        }
        ++_savedCount;
        _ground._version = completion._version;
        for ( const uint64 accountID : listAccountID )
        {
            const auto iter = _mapAccount.find( accountID );
            if ( iter != _mapAccount.end() && iter->second._bQueued )
            {
                iter->second._bQueued = SW_FALSE;
                submitWrite( accountID, iter->second, iter->second._queuedProfile, std::move( iter->second._queuedBytes ) );
                continue;
            }
            settleAccountByID( accountID );
        }
    }

    HubGroundUpdate HubProfileStore::takeGroundUpdate()
    {
        return std::exchange( _groundUpdate, HubGroundUpdate{} );
    }

    void HubProfileStore::poll( vector<HubProfileLoad>& outListLoad )
    {
        _listCompletionScratch.clear();
        _listGroundScratch.clear();
        {
            scoped_lock<mutex> lock{ _pInbox->_mutex };
            _listCompletionScratch.swap( _pInbox->_listCompletion );
            _listGroundScratch.swap( _pInbox->_listGroundCompletion );
        }
        for ( GroundCompletion& completion : _listGroundScratch )
        {
            --_pendingJobCount;
            finishGround( completion );
        }
        for ( Completion& completion : _listCompletionScratch )
        {
            --_pendingJobCount;
            const auto iter = _mapAccount.find( completion._accountID );
            if ( completion._bWrite == SW_TRUE )
            {
                if ( iter == _mapAccount.end() )
                    continue; // 링크가 다시 서며 기억을 비웠다
                AccountState& state = iter->second;
                state._bWriting     = SW_FALSE;
                if ( completion._result == ServiceStoreResult::Ok )
                {
                    ++_savedCount;
                    state._storedBytes = std::move( completion._bytes );
                    state._version     = completion._version;
                }
                else
                {
                    // 적용됐는지 모르거나(Unavailable) 다른 서버가 그새 썼다(Conflict) — 판을 모르므로 이 세션의 쓰기를 멈춘다(덮지 않는다). 다음 접속이 다시 읽는다.
                    state._bKnown  = SW_FALSE;
                    state._bQueued = SW_FALSE;
                }
                if ( state._bQueued )
                {
                    state._bQueued = SW_FALSE;
                    submitWrite( completion._accountID, state, state._queuedProfile, std::move( state._queuedBytes ) );
                    continue;
                }
                if ( settleAccount( completion._accountID, state ) )
                    _mapAccount.erase( iter );
                continue;
            }
            HubProfileLoad load;
            load._accountID = completion._accountID;
            if ( completion._result == ServiceStoreResult::NotFound )
            {
                load._bOk = SW_TRUE; // 새 계정 — 기본 진행
            }
            else if ( completion._result == ServiceStoreResult::Ok )
            {
                load._bOk     = SW_TRUE; // 읽은 일이 표 형식으로 읽었다(깨졌으면 Corrupt 로 온다)
                load._bFound  = SW_TRUE;
                load._profile = completion._profile;
            }
            if ( load._bOk == SW_TRUE && iter != _mapAccount.end() )
            {
                AccountState& state = iter->second;
                state._bKnown       = SW_TRUE;
                state._version      = completion._version; // 없음이면 `kAbsentVersion` — 첫 쓰기는 "없어야 한다" 조건이다
                state._storedBytes  = std::move( completion._bytes );
            }
            if ( load._bOk == SW_FALSE )
            {
                SW_LOG_ERROR_ID( "Hub.ProfileLoadFailed", "[Hub] profile of account %# could not be read (store result %#) - the login is refused so the stored progress is not overwritten",
                                 load._accountID, static_cast<int32>( completion._result ) );
            }
            outListLoad.push_back( load );
        }
        submitQueuedExchange();
    }
} // namespace sw
