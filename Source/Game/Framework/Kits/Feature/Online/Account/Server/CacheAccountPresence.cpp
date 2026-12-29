#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/CacheAccountPresence.h"

#include "Core/Hash/Hash.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountTypes.h"
#include "Game/Framework/Runtime/Online/Bus/ServerBus.h"
#include "Game/Framework/Runtime/Online/Cache/Server/CacheRecordTable.h"
#include "Game/Framework/Runtime/Online/Scheduler/Server/ServicePeriodicJob.h"
#include "Game/Framework/Runtime/Online/Service/Server/OnlineServiceHost.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 이름으로 찾는 접속 기록(키 `presence.name:<소문자 이름>`)입니다. 다시 만들 수 있는 캐시다. */
    REFLECT()
    struct CacheAccountPresenceNameRecord
    {
        REFLECT_BODY();
        PROPERTY()
        uint64 _accountID{ 0 };
        PROPERTY()
        uint64 _serverID{ 0 };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bGuest{ SW_FALSE };
        PROPERTY( MaxCount = LoginConstant::kMaxDisplayNameSize )
        string _displayName{};
    };

    namespace
    {
        /** @brief 접속 상태의 서버 버스 주제입니다. 내보내는 클래스의 정적 멤버로 두지 않습니다(지연 로드 모듈은 데이터를 가져올 수 없습니다). */
        struct CacheAccountPresenceBus
        {
            static constexpr ServerBusTopicFamily<OnlinePushRelay> kPushTopic{ "push." }; ///< 뒤에 서버 16진. 그 서버에 접속한 계정에게 가는 알림 중계이다
        };

        /** @brief 계정 → 접속 서버 기록 `presence:<계정 16진>` 입니다. */
        struct PresenceAccountKeyLayout
        {
            static constexpr const utf8* kLayout = "presence:%x";
        };
        /** @brief 표시 이름 → 계정 기록 `presence.name:<이름 해시 16진>` 입니다. 이름은 키 규칙(`[0-9a-z_.:/-]`) 밖의 글자를 가질 수 있어 대소문자를 무시한 해시로 적고, 값에 실린 이름으로 다시 견준다. */
        struct PresenceNameKeyLayout
        {
            static constexpr const utf8* kLayout = "presence.name:%x";
        };
        using PresenceAccountKey = ServiceKey<PresenceAccountKeyLayout>;
        using PresenceNameKey    = ServiceKey<PresenceNameKeyLayout>;

        struct CacheAccountPresenceInternal
        {
            /**
             * @brief 틱마다 다시 기록을 맡기는 계정 수의 상한입니다. 계정당 비교 후 쓰기 둘과 이름 레코드 인코딩이라 연결 상한(4096)을 한 틱에 맡기면 1 ms 를 넘는다.
             *        4096 개가 비는 데 16 틱이면 되어 주기(기본 30 초)와 시한(기본 60 초)의 차이 안에 든다.
             */
            static constexpr size_t kRefreshBatchSize = 256;

            static PresenceNameKey makeNameKey( string_view displayName )
            {
                return PresenceNameKey{ static_cast<uint64>( Hash::compute( displayName.data(), displayName.size(), TextCase::IgnoreCase ) ) };
            }
        };
    } // namespace

    CacheAccountPresence::CacheAccountPresence()
        : _lookupTable{}
        , _mapAccountToIdentity{}
        , _listDeferredLookup{}
        , _listRefreshPending{}
        , _settings{}
        , _pHost{ nullptr }
        , _pRelayLog{ nullptr }
        , _serverID{ 0 }
        , _lookupIDAllocator{}
        , _nextRefresh{ 0 }
    {
    }

    CacheAccountPresence::~CacheAccountPresence() = default;

    void CacheAccountPresence::attach( OnlineServiceHost* pHost, const OnlinePushRelayLog& relayLog )
    {
        if ( pHost == nullptr || pHost->getServerBus() == nullptr )
            return; // 서버가 한 대이므로 이 프로세스의 계정 디렉터리로 충분하다
        _pHost      = pHost;
        _pRelayLog  = &relayLog;
        _replyOwner = pHost->getCacheRouter().createReplySubscription();
        _serverID   = pHost->getServerBus()->getServerID();
        for ( const auto& [accountID, identity] : _mapAccountToIdentity )
        {
            writeAccountEntries( identity, false );
        }
    }

    void CacheAccountPresence::shutdown()
    {
        detach();
        _mapAccountToIdentity.clear();
    }

    void CacheAccountPresence::detach()
    {
        _replyOwner.reset(); // 라우터에 맡긴 요청의 답이 이 객체를 부르지 않게 한다
        _pHost = nullptr;
        _lookupTable.discardAll();
        _listDeferredLookup.clear();
        _listRefreshPending.clear();
    }

    void CacheAccountPresence::releaseSubscription( uint64 ownerID )
    {
        _lookupTable.discardOwnedBy( ownerID ); // 캐시 응답은 그대로 받아서 버린다
    }

    void CacheAccountPresence::recordOnline( const AccountIdentity& identity )
    {
        const auto identityIt          = _mapAccountToIdentity.find( identity._accountID );
        const bool bDisplayNameChanged = identityIt != _mapAccountToIdentity.end() && identityIt->second._displayName != identity._displayName && _pHost != nullptr;
        if ( bDisplayNameChanged )
        {
            // 표시 이름이 바뀌었으면(연동) 이전 이름의 기록을 지운다. 내 것일 때만 지운다.
            const AccountIdentity& previous = identityIt->second;
            _pHost->getCacheRouter().submit( CacheRequest::makeCompareAndErase( CacheAccountPresenceInternal::makeNameKey( previous._displayName ).view(), makeNameValue( previous ) ) );
        }
        _mapAccountToIdentity[identity._accountID] = identity;
        if ( _pHost != nullptr )
            writeAccountEntries( identity, false );
    }

    void CacheAccountPresence::recordOffline( AccountID accountID )
    {
        const auto identityIt = _mapAccountToIdentity.find( accountID );
        if ( identityIt == _mapAccountToIdentity.end() )
            return;
        const AccountIdentity identity = std::move( identityIt->second );
        _mapAccountToIdentity.erase( identityIt );
        if ( _pHost == nullptr )
            return;
        // 내 것일 때만 지운다. 같은 계정이 다른 서버에 새로 접속했으면 그쪽 기록이 남는다.
        CacheStoreRouter& router = _pHost->getCacheRouter();
        router.submit( CacheRequest::makeCompareAndErase( PresenceAccountKey{ accountID }.view(), makeServerValue() ) );
        router.submit( CacheRequest::makeCompareAndErase( CacheAccountPresenceInternal::makeNameKey( identity._displayName ).view(), makeNameValue( identity ) ) );
    }

    void CacheAccountPresence::update( UnixMilliseconds now )
    {
        deliverDeferred();
        if ( _pHost == nullptr )
            return;
        if ( ServicePeriodicJob::isPeriodDue( now, _nextRefresh, _settings._refreshInterval ) )
        {
            _nextRefresh = now + _settings._refreshInterval;
            _listRefreshPending.clear();
            _listRefreshPending.reserve( _mapAccountToIdentity.size() );
            for ( const auto& [accountID, identity] : _mapAccountToIdentity )
            {
                _listRefreshPending.push_back( accountID );
            }
        }
        size_t budget = CacheAccountPresenceInternal::kRefreshBatchSize;
        while ( budget > 0 && _listRefreshPending.empty() == false )
        {
            const AccountID accountID = _listRefreshPending.back();
            _listRefreshPending.pop_back();
            const auto identityIt = _mapAccountToIdentity.find( accountID ); // 줄 선 뒤에 떠난 계정은 건너뛴다
            if ( identityIt == _mapAccountToIdentity.end() )
                continue;
            writeAccountEntries( identityIt->second, true );
            --budget;
        }
    }

    bool CacheAccountPresence::handlePushMessage( const ServerBus& bus, const ServerBusMessage& message )
    {
        if ( _pHost == nullptr || message.getTopic() != makePushTopic( _serverID ) )
            return false;
        OnlinePushRelay relay;
        if ( CacheAccountPresenceBus::kPushTopic.read( bus, message, relay ) == ServerBusReadResult::Read )
            deliverRelay( relay ); // 못 읽으면 읽기가 로그와 카운터를 남겼다
        return true;
    }

    string CacheAccountPresence::makePushTopic( uint64 serverID )
    {
        return CacheAccountPresenceBus::kPushTopic.makeTopic( ServiceKeyUtil::makeHex64( serverID ) );
    }

    uint64 CacheAccountPresence::openLookup( const AccountPresenceDelegate& onFound, const Subscription& owner )
    {
        const uint64 ownerID = _subscriptions.findIssued( owner );
        if ( ownerID == 0 )
        {
            SW_LOG_ERROR_ID( "CacheAccountPresence.CacheAccountPresenceFindWithoutLive", "CacheAccountPresence: find without a live find owner of this presence - nothing is submitted" );
            return 0;
        }
        const uint64 lookupID = _lookupIDAllocator.allocate();
        (void)_lookupTable.track( lookupID, ownerID, [onFound]( const AccountPresenceResult& result )
        {
            if ( onFound.isBound() )
                onFound( result );
        } ); // 번호는 방금 냈다
        return lookupID;
    }

    template <typename TComplete>
    void CacheAccountPresence::submitCache( const CacheRequest& request, TComplete&& complete )
    {
        _pHost->getCacheRouter().submit( request, _replyOwner, std::forward<TComplete>( complete ) );
    }

    uint64 CacheAccountPresence::submitFindByDisplayName( string_view displayName, const AccountPresenceDelegate& onFound, const Subscription& owner )
    {
        const uint64 lookupID = openLookup( onFound, owner );
        if ( lookupID == 0 )
            return 0;
        if ( _pHost == nullptr )
        {
            _listDeferredLookup.push_back( AccountPresenceResult{ AccountIdentity{}, lookupID, 0, ReadResult::Invalid } ); // 캐시에 붙지 않아 접속 여부를 모른다
            return lookupID;
        }
        submitCache( CacheRequest::makeGet( CacheAccountPresenceInternal::makeNameKey( displayName ).view() ), [this, lookupID, nameKey = StringUtil::toLower( displayName )]( const CacheReply& reply )
        { finishFindName( lookupID, nameKey, reply ); } );
        return lookupID;
    }

    uint64 CacheAccountPresence::submitFindByAccount( AccountID accountID, const AccountPresenceDelegate& onFound, const Subscription& owner )
    {
        const uint64 lookupID = openLookup( onFound, owner );
        if ( lookupID == 0 )
            return 0;
        if ( _pHost == nullptr || accountID == kInvalidAccountID )
        {
            // 없는 계정은 접속해 있지 않다. 캐시에 붙지 않았으면 접속 여부를 모른다
            const ReadResult read = accountID == kInvalidAccountID ? ReadResult::Missing : ReadResult::Invalid;
            _listDeferredLookup.push_back( AccountPresenceResult{ AccountIdentity{}, lookupID, 0, read } );
            return lookupID;
        }
        submitCache( CacheRequest::makeGet( PresenceAccountKey{ accountID }.view() ), [this, lookupID, accountID]( const CacheReply& reply )
        { finishFindAccount( lookupID, accountID, reply ); } );
        return lookupID;
    }

    bool CacheAccountPresence::relayRemotePush( const OnlinePushRelay& relay )
    {
        if ( _pHost == nullptr )
            return false;
        submitCache( CacheRequest::makeGet( PresenceAccountKey{ relay._accountID }.view() ), [this, relay]( const CacheReply& reply )
        { finishPush( relay, reply ); } );
        return true;
    }

    void CacheAccountPresence::deliverRelay( const OnlinePushRelay& relay )
    {
        uint16    type = 0;
        BitWriter body;
        if ( relay.convert( type, body, *_pRelayLog ) )                                  // 중계는 붙은 뒤(`attach`)에만 온다
            (void)_pHost->sendPushFrom( relay._senderID, relay._accountID, type, body ); // 그사이 떠났으면 버린다. 배달은 최대 한 번이다. 보낸 계정을 막았으면 이 서버가 거른다
    }

    void CacheAccountPresence::writeAccountEntries( const AccountIdentity& identity, bool bRefresh )
    {
        const CacheValue         serverBytes = makeServerValue();
        const CacheValue         nameBytes   = makeNameValue( identity );
        const PresenceAccountKey accountKey{ identity._accountID };
        const PresenceNameKey    nameKey = CacheAccountPresenceInternal::makeNameKey( identity._displayName );
        if ( bRefresh == false )
        {
            // 새로 접속했으므로 다른 서버의 이전 기록을 덮는다. 새 로그인이 이긴다.
            CacheStoreRouter& router = _pHost->getCacheRouter();
            router.submit( CacheRequest::makeSet( accountKey.view(), serverBytes, _settings._ttl ) );
            router.submit( CacheRequest::makeSet( nameKey.view(), nameBytes, _settings._ttl ) );
            return;
        }
        // 비교가 어긋나면(키가 없거나 다른 서버의 값이다) "없을 때만" 다시 기록해서 다른 서버의 값은 덮지 않는다.
        submitCache( CacheRequest::makeCompareAndSet( accountKey.view(), serverBytes, serverBytes, _settings._ttl ), [this, accountID = identity._accountID]( const CacheReply& reply )
        {
            const AccountIdentity* pIdentity = findLostEntry( accountID, reply );
            if ( pIdentity != nullptr )
                _pHost->getCacheRouter().submit( CacheRequest::makeSet( PresenceAccountKey{ pIdentity->_accountID }.view(), makeServerValue(), _settings._ttl, CacheCondition::IfAbsent ) );
        } );
        submitCache( CacheRequest::makeCompareAndSet( nameKey.view(), nameBytes, nameBytes, _settings._ttl ), [this, accountID = identity._accountID]( const CacheReply& reply )
        {
            const AccountIdentity* pIdentity = findLostEntry( accountID, reply );
            if ( pIdentity != nullptr )
                _pHost->getCacheRouter().submit( CacheRequest::makeSet( CacheAccountPresenceInternal::makeNameKey( pIdentity->_displayName ).view(), makeNameValue( *pIdentity ), _settings._ttl, CacheCondition::IfAbsent ) );
        } );
    }

    void CacheAccountPresence::finishFindName( uint64 lookupID, const string& nameKey, const CacheReply& reply )
    {
        // 캐시 장애 · 깨진 값은 Invalid 로 답한다. "접속 안 함" 으로 접으면 부르는 쪽이 상대 없음으로 답한다
        const ReadResult               absent = reply._result == ServiceStoreResult::NotFound ? ReadResult::Missing : ReadResult::Invalid;
        AccountPresenceResult          found{ AccountIdentity{}, lookupID, 0, absent };
        CacheAccountPresenceNameRecord record;
        if ( reply._result == ServiceStoreResult::Ok && CacheRecordTable<CacheAccountPresenceNameRecord>{}.decode( reply, record ) )
        {
            found._read = ReadResult::Missing; // 해시는 같지만 다른 이름이면 없는 것으로 본다
            if ( StringUtil::toLower( record._displayName.c_str() ) == nameKey )
            {
                AccountIdentity identity;
                identity._accountID   = record._accountID;
                identity._bGuest      = record._bGuest;
                identity._displayName = std::move( record._displayName );
                found                 = AccountPresenceResult{ std::move( identity ), lookupID, record._serverID, ReadResult::Read };
            }
        }
        (void)_lookupTable.answer( lookupID, found ); // 모르는 번호는 주인이 몫을 놓은 찾기다
    }

    void CacheAccountPresence::finishFindAccount( uint64 lookupID, AccountID accountID, const CacheReply& reply )
    {
        // 캐시 장애 · 깨진 값은 Invalid 로 답한다. "접속 안 함" 으로 접으면 귓속말 · 초대가 상대 없음으로 끝나고 매칭 유예가 파티에서 뺀다
        const ReadResult      absent = reply._result == ServiceStoreResult::NotFound ? ReadResult::Missing : ReadResult::Invalid;
        AccountPresenceResult found{ AccountIdentity{}, lookupID, 0, absent };
        uint64                serverID = 0;
        if ( CacheValue::readID( reply, serverID ) )
        {
            found._identity._accountID = accountID;
            found._serverID            = serverID;
            found._read                = ReadResult::Read;
        }
        (void)_lookupTable.answer( lookupID, found ); // 모르는 번호는 주인이 몫을 놓은 찾기다
    }

    void CacheAccountPresence::deliverDeferred()
    {
        // 델리게이트 안에서 다시 찾기를 맡길 수 있다. 그래서 지금 목록을 분리한 뒤 답한다.
        const vector<AccountPresenceResult> listLookup = std::move( _listDeferredLookup );
        _listDeferredLookup.clear();
        for ( const AccountPresenceResult& result : listLookup )
        {
            (void)_lookupTable.answer( result._requestID, result ); // 모르는 번호는 주인이 몫을 놓은 찾기다
        }
    }

    void CacheAccountPresence::finishPush( const OnlinePushRelay& relay, const CacheReply& reply )
    {
        uint64     serverID          = 0;
        const bool bDropNotification = CacheValue::readID( reply, serverID ) == false || _pHost == nullptr;
        if ( bDropNotification )
            return; // 접속해 있지 않으므로 알림은 버린다. 다시 접속하면 저장소에서 다시 읽는다
        if ( serverID == _serverID )
        {
            deliverRelay( relay ); // 그사이 이 서버로 옮겨 왔다
            return;
        }
        (void)CacheAccountPresenceBus::kPushTopic.publish( *_pHost->getServerBus(), ServiceKeyUtil::makeHex64( serverID ), relay ); // 실패는 발행이 로그로 남겼다
    }

    const AccountIdentity* CacheAccountPresence::findLostEntry( AccountID accountID, const CacheReply& reply ) const
    {
        const bool bMissingOrMoved = reply._result == ServiceStoreResult::NotFound || reply._result == ServiceStoreResult::Conflict;
        if ( bMissingOrMoved == false || _pHost == nullptr )
            return nullptr; // Ok 이므로 시한을 늘린 것이다
        const auto identityIt = _mapAccountToIdentity.find( accountID );
        return identityIt != _mapAccountToIdentity.end() ? &identityIt->second : nullptr;
    }

    CacheValue CacheAccountPresence::makeServerValue() const
    {
        return CacheValue::makeID( _serverID );
    }

    CacheValue CacheAccountPresence::makeNameValue( const AccountIdentity& identity ) const
    {
        CacheAccountPresenceNameRecord record;
        record._accountID   = identity._accountID;
        record._serverID    = _serverID;
        record._bGuest      = identity._bGuest;
        record._displayName = identity._displayName;
        CacheValue value;
        (void)CacheRecordTable<CacheAccountPresenceNameRecord>{}.tryMakeValue( record, value ); // 이름 규칙 밖이면 표가 오류 로그를 남기고 빈 값 — 찾기가 없는 것으로 읽는다
        return value;
    }
} // namespace sw

#include "CacheAccountPresence.cpp.gen.inl"
