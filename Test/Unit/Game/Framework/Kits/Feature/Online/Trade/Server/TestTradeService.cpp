// TradeServiceTest — 거래 바인딩(패킷 → 거래 서비스 → 응답 · 알림): 깨진 몸 · 모르는 메서드 · 로그인 안 한 요청, 위조 값(남의 거래, 범위 밖 수량), 상대 찾기(이 서버 · 접속 상태 관리자 · 없음),
// 정산 응답과 알림의 잔액, 떠난 계정, 다른 서버로 넘기는 알림, 기능 플래그, 저장소 실패. 진짜 `TradeLogic`(메모리 저장소 + 원장)를 루프백 호스트에 올린다 — 로그인은 테스트 로그인이고,
// 디렉터리 · 접속 상태는 가짜다. 상태 기계 표는 TradeStateMachineTest, 저장 규칙은 TradeLogicTest 가 본다. 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Core/String/StringUtil.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/AccountPresence.h"
#include "Game/Framework/Kits/Feature/Online/Trade/Runtime/TradeProtocol.h"
#include "Game/Framework/Kits/Feature/Online/Trade/Server/TradeLogic.h"
#include "Game/Framework/Kits/Feature/Online/Trade/Server/TradeService.h"
#include "Game/Framework/Kits/Feature/Online/Trade/Server/TradeStateMachine.h"
#include "Game/Framework/Runtime/Online/Audit/Server/ServiceAuditLog.h"
#include "Game/Framework/Runtime/Online/Config/Server/RemoteConfig.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountDirectory.h"
#include "Game/Framework/Runtime/Online/Ledger/Server/LedgerStore.h"
#include "Game/Framework/Runtime/Online/Service/OnlineServiceClient.h"
#include "Game/Framework/Runtime/Online/Service/Server/OnlineServiceHost.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Kits/Feature/Online/Trade/Server/TradeTestPolicy.h"
#include "Unit/Game/Framework/Runtime/Online/Audit/Server/ServiceOperatorTestUtil.h"
#include "Unit/Game/Framework/Runtime/Online/Ledger/OpenLedgerPolicy.h"
#include "Unit/Game/Framework/Runtime/Online/Ledger/Server/LedgerTestUtil.h"
#include "Unit/Game/Framework/Runtime/Online/Service/Server/OnlineTestFixture.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/MemoryServiceDatabaseTestAccess.h"

SW_TEST_FILE_BEGIN( TestTradeService )

using namespace sw;

namespace
{
    constexpr UnixMilliseconds kNow{ 1700000000000ll };
    constexpr AccountID        kAlice     = 11;
    constexpr AccountID        kBob       = 12;
    constexpr AccountID        kCarol     = 13;
    constexpr AccountID        kRemote    = 14; ///< 디렉터리에는 있지만 이 서버에 연결이 없는 계정(다른 서버)
    constexpr uint64           kServerID  = 1;
    constexpr int32            kAliceSlot = 0;
    constexpr int32            kBobSlot   = 1;
    constexpr int32            kCarolSlot = 2;

    /** @brief 표시 이름 → 계정의 가짜 디렉터리입니다. */
    class FakeTradeDirectory final : public IAccountDirectory
    {
    public:
        void add( string_view name, AccountID accountID )
        {
            AccountIdentity& identity = _listIdentity.emplace_back();
            identity._displayName     = string( name );
            identity._accountID       = accountID;
        }

        [[nodiscard]] bool tryGetIdentity( AccountID accountID, AccountIdentity& outIdentity ) const override
        {
            for ( const AccountIdentity& identity : _listIdentity )
            {
                if ( identity._accountID != accountID )
                    continue;
                outIdentity = identity;
                return true;
            }
            return false;
        }
        [[nodiscard]] bool tryGetIdentityByDisplayName( string_view displayName, AccountIdentity& outIdentity ) const override
        {
            for ( const AccountIdentity& identity : _listIdentity )
            {
                if ( identity._displayName != displayName )
                    continue;
                outIdentity = identity;
                return true;
            }
            return false;
        }
        bool isAccountOnline( AccountID accountID ) const override
        {
            AccountIdentity identity;
            return tryGetIdentity( accountID, identity );
        }

    private:
        vector<AccountIdentity> _listIdentity{};
    };

    /** @brief 찾기를 들고 있다가 테스트가 답하는 가짜 접속 상태 관리자입니다. 원격 알림은 받는 계정만 적습니다. */
    class FakeTradePresence final : public AccountPresence
    {
    public:
        vector<AccountID> _listRelayedAccount{};

        uint64 submitFindByDisplayName( string_view displayName, const AccountPresenceDelegate& onFound, const Subscription& owner ) override
        {
            (void)displayName;
            (void)owner;
            const uint64 requestID = ++_lastRequestID;
            _listFind.push_back( PendingFind{ onFound, requestID } );
            return requestID;
        }
        uint64 submitFindByAccount( AccountID accountID, const AccountPresenceDelegate& onFound, const Subscription& owner ) override
        {
            (void)accountID;
            return submitFindByDisplayName( "", onFound, owner );
        }
        bool relayRemotePush( const OnlinePushRelay& relay ) override
        {
            _listRelayedAccount.push_back( relay._accountID );
            return true;
        }

        size_t getPendingCount() const { return _listFind.size(); }

        /** @brief 맨 앞 찾기에 @p accountID 로 답합니다(0 이면 접속해 있지 않음). */
        void answerFront( AccountID accountID ) { answerFrontWith( accountID, accountID == kInvalidAccountID ? ReadResult::Missing : ReadResult::Read ); }
        /** @brief 맨 앞 찾기를 실패(캐시 장애)로 답합니다. */
        void failFront() { answerFrontWith( kInvalidAccountID, ReadResult::Invalid ); }

    protected:
        void releaseSubscription( uint64 id ) override { (void)id; }

    private:
        struct PendingFind
        {
            AccountPresenceDelegate _onFound;
            uint64                  _requestID;
        };

    private:
        void answerFrontWith( AccountID accountID, ReadResult read )
        {
            const PendingFind find = _listFind.front();
            _listFind.erase( _listFind.begin() );
            AccountPresenceResult result;
            result._requestID           = find._requestID;
            result._identity._accountID = accountID;
            result._read                = read;
            find._onFound( result );
        }

    private:
        vector<PendingFind> _listFind{};
        uint64              _lastRequestID{ 0 };
    };

    /** @brief 클라이언트 쪽 거래 알림을 받아 적습니다. 키트 클라이언트 대신 맨 요청을 보내므로 영역만 맞춘다. */
    class TradePushSink final : public OnlineClientService
    {
    public:
        vector<uint16>            _listType{};
        vector<TradeNotification> _listReply{};

        const OnlineProtocolEntry& getProtocol() const override { return TradeProtocol::kOnlineEntry; }
        void onClientAccountChanged( OnlineServiceClient& /*client*/ ) override {}
        void                       onServicePush( uint16 type, BitReader& body ) override
        {
            TradeNotification reply;
            SW_EXPECT_TRUE( TradeProtocol::MessageTypes::read( body, reply ) == LayoutReadResult::Ok );
            _listType.push_back( type );
            _listReply.push_back( std::move( reply ) );
        }
    };

    /** @brief 맨 요청의 답입니다. 몸은 콜백 뒤에도 쓰게 복사한다. */
    struct TradeResponseSink
    {
        vector<uint8> _bodyBytes{};
        int32         _count{ 0 };
        uint16        _errorCode{ OnlineError::kOk };
        uint8         _bOk : 1;

        TradeResponseSink()
            : _bOk{ SW_FALSE }
        {
        }

        void onResponse( const OnlineServiceClient::Response& response )
        {
            ++_count;
            _errorCode = response._errorCode;
            _bOk       = response.isOk() ? SW_TRUE : SW_FALSE;
            _bodyBytes.assign( response._pBody, response._pBody + response._bodySize );
        }

        /** @brief 성공 응답의 몸을 읽습니다. */
        TradeReply readReply() const
        {
            TradeReply reply;
            BitReader  reader( _bodyBytes.data(), static_cast<int32>( _bodyBytes.size() ) );
            SW_EXPECT_TRUE( _bOk == SW_TRUE );
            SW_EXPECT_TRUE( TradeProtocol::MessageTypes::read( reader, reply ) == LayoutReadResult::Ok );
            return reply;
        }
    };

    /**
     * @brief 거래 서비스 + 바인딩 + 루프백 서버 + 세 계정의 연결입니다.
     * @details 키트 조립과 같은 차례로 내린다: 서비스(신청 창이 호스트의 캐시 라우터를 쓴다) → 서버 → 거래 로직(남은 저장소 완료를 받는다).
     */
    struct TradeServiceFixture
    {
        test::TradeTestPolicy               _policy{};
        RemoteConfig                        _remoteConfig{};
        TradeLogic                          _tradeLogic{};
        FakeTradeDirectory                  _directory{};
        FakeTradePresence                   _presence{};
        TradeService                        _tradeService{};
        TradePushSink                       _arrSink[3]{};
        TradeResponseSink                   _response{};
        unique_ptr<test::OnlineTestFixture> _pRig{};

        /** @brief @p bWithPresence 면 서버 여러 대의 모양이다(상대를 접속 상태 관리자에게도 묻는다). */
        explicit TradeServiceFixture( bool bWithPresence = false, bool bWithRemoteConfig = false, int32 sentLimit = 1000, int32 receivedLimit = 1000 )
        {
            TradeInviteSettings invite;
            invite._span          = Duration::fromMilliseconds( 60000 );
            invite._sentLimit     = sentLimit;
            invite._receivedLimit = receivedLimit;
            _pRig = make_unique<test::OnlineTestFixture>( false );
            TradeSessionSettings settings;
            settings._inviteTimeout = Duration::fromMilliseconds( 30000 ); // 키트 설정의 필수 칸 — 견본 값
            settings._idleTimeout   = Duration::fromMilliseconds( 300000 );
            _tradeLogic.initialize( _pRig->_server._store, _policy, test::OpenLedgerPolicy::get(), kServerID, settings ); // 정책 규칙은 TradeLogicTest 가 본다
            _tradeService.initialize( &_tradeLogic, &_directory, bWithPresence ? &_presence : nullptr, invite, _pRig->_server._metricRegistry );
            _directory.add( "alice", kAlice );
            _directory.add( "bob", kBob );
            _directory.add( "carol", kCarol );
            _directory.add( "remote", kRemote );
            SW_EXPECT_TRUE( _pRig->_server._host.registerServerService( &_tradeService ) );
            if ( bWithRemoteConfig )
                startWithRemoteConfig();
            else
                _pRig->_server.start();
            _tradeService.attachCache( _pRig->_server._host.getCacheRouter() ); // 호스트가 선 뒤에야 라우터가 돈다
            for ( TradePushSink& sink : _arrSink )
            {
                (void)_pRig->_clients.connect( _pRig->_server._port, { &sink } );
            }
            poll();
            _pRig->_clients.login( kAliceSlot, kAlice );
            _pRig->_clients.login( kBobSlot, kBob );
            _pRig->_clients.login( kCarolSlot, kCarol );
            poll();
        }

        ~TradeServiceFixture()
        {
            _tradeService.shutdown();
            _pRig.reset();
            _tradeLogic.shutdown();
        }

        /** @brief `OnlineTestServer::start` 와 같은 설정에 원격 설정만 더해 받기 시작합니다. */
        void startWithRemoteConfig()
        {
            test::OnlineTestServer& server = _pRig->_server;
            OnlineServiceHost::Desc settings;
            settings._transportSettings._ioThreadCount           = 0;
            settings._transportSettings._maxConnectionsPerRemote = 64;
            settings._transportSettings._handshakeTimeout        = Duration::fromSeconds( 5 );
            settings._listenAddress                              = NetAddress::makeLoopback( server._port );
            settings._pServiceStore                              = &server._store;
            settings._pCacheStore                                = &server._cache;
            settings._pServerBusTransport                        = &server._bus;
            settings._pServerBusReadLog                          = &server._busReadLog;
            settings._pRemoteConfig                              = &_remoteConfig;
            settings._requestBurstPerRemote                      = 1000000;
            settings._requestBurstPerAccount                     = 1000000;
            settings._maxPendingCallsPerService                  = 100000;
            {
                const expected<void> result = server._host.initialize( server._transport.get(), settings );
                SW_EXPECT_TRUE_MSG( result.has_value(), result.has_value() ? string_view{} : result.error().message() );
            }
        }

        void poll() const { test::OnlineTestUtil::updateAll( { &_pRig->_server }, _pRig->_clients, test::OnlineTestClock{ kNow }, 12 ); }

        void grant( AccountID accountID, string_view assetID, int64 amount ) const
        {
            StringBuilder<constant::buffer::kMax128> journalKey;
            journalKey.appendFormat( "test/grant/%#/%#", accountID, assetID );
            test::LedgerTestUtil::grant( _pRig->_database, test::OpenLedgerPolicy::get(), accountID, assetID, amount, journalKey.view() );
        }

        int64 getBalanceOf( AccountID accountID, string_view assetID ) const { return test::LedgerTestUtil::readAccountBalance( _pRig->_database, accountID, assetID ); }

        /** @brief 맨 요청을 보내고 돌립니다. 답은 `_response` 입니다. */
        const TradeResponseSink& sendRaw( int32 slot, uint16 method, const BitWriter& body )
        {
            _response = TradeResponseSink{};
            OnlineServiceClient::RequestParams params;
            params._idempotencyKey = NetIdempotencyKey::create(); // 표의 호출 규칙이다. 빠진 요청은 kInvalidRequest 다
            (void)_pRig->_clients.getClient( slot ).sendRequest( method, body, params, SW_DELEGATE_METHOD( OnlineServiceClient::ResponseDelegate, &TradeResponseSink::onResponse, &_response ) );
            poll();
            return _response;
        }

        template <typename TMessage>
        const TradeResponseSink& send( int32 slot, uint16 method, const TMessage& message )
        {
            BitWriter body;
            SW_EXPECT_TRUE( TradeProtocol::MessageTypes::write( body, message ) );
            return sendRaw( slot, method, body );
        }

        /** @brief 답 하나를 받아야 하는 요청입니다. 공통 범주로 끝났으면 빈 응답이고 이유는 `_response._errorCode` 이다. */
        template <typename TMessage>
        TradeReply call( int32 slot, uint16 method, const TMessage& message )
        {
            const TradeResponseSink& response = send( slot, method, message );
            SW_EXPECT_EQUAL( 1, response._count );
            if ( response._bOk == SW_FALSE )
                return TradeReply{};
            return response.readReply();
        }

        TradeReply invite( int32 slot, string_view peerName )
        {
            TradeInviteRequest request;
            request._peerDisplayName = string( peerName );
            return call( slot, TradeProtocol::Table::getIDOf<TradeInviteMethod>(), request );
        }

        TradeReply respond( int32 slot, uint64 tradeID, bool bAccept = true )
        {
            TradeRespondRequest request;
            request._tradeID = tradeID;
            request._bAccept = bAccept ? SW_TRUE : SW_FALSE;
            return call( slot, TradeProtocol::Table::getIDOf<TradeRespondMethod>(), request );
        }

        TradeReply offer( int32 slot, uint64 tradeID, string_view assetID, int64 amount )
        {
            LedgerAssetAmount leg;
            leg._assetID = sw::LedgerAssetID::parseOrEmpty( string( assetID ) );
            leg._amount  = amount;
            TradeOfferRequest request;
            request._tradeID = tradeID;
            request._listLeg.push_back( leg );
            return call( slot, TradeProtocol::Table::getIDOf<TradeSetOfferMethod>(), request );
        }

        TradeReply lock( int32 slot, uint64 tradeID )
        {
            TradeIDRequest request;
            request._tradeID = tradeID;
            return call( slot, TradeProtocol::Table::getIDOf<TradeLockMethod>(), request );
        }

        TradeReply confirm( int32 slot, const TradeSnapshot& snapshot, AccountID accountID )
        {
            const int32         sideIndex = snapshot.findSideIndex( accountID ).value();
            TradeConfirmRequest request;
            request._tradeID          = snapshot._tradeID;
            request._seenOwnRevision  = snapshot._arrSide[sideIndex]._offerRevision;
            request._seenPeerRevision = snapshot._arrSide[1 - sideIndex]._offerRevision;
            return call( slot, TradeProtocol::Table::getIDOf<TradeConfirmMethod>(), request );
        }

        void clearPushes()
        {
            for ( TradePushSink& sink : _arrSink )
            {
                sink._listType.clear();
                sink._listReply.clear();
            }
        }
    };

    /** @brief 답을 살핍니다. */
    struct TradeServiceTestUtil
    {
        /** @brief 잔액 목록에서 자산의 값입니다. 없으면 비어 있습니다. */
        static optional<int64> findBalance( const vector<LedgerBalance>& listBalance, string_view assetID )
        {
            for ( const LedgerBalance& balance : listBalance )
            {
                if ( balance._assetID.getText() == assetID )
                    return balance._amount;
            }
            return nullopt;
        }
    };
} // namespace

/** @brief [TradeServiceTest] 신청: 응답은 신청한 쪽, 초대 알림은 받는 쪽에만 간다(신청한 쪽은 응답으로 안다) */
SW_TEST_CASE( TradeServiceTest, InvitePushesOnlyToThePeer )
{
    TradeServiceFixture fixture;
    const TradeReply    reply = fixture.invite( kAliceSlot, "bob" );
    SW_EXPECT_TRUE( reply._result == TradeResult::Ok );
    SW_EXPECT_TRUE( reply._snapshot._state == TradeState::Invited );
    SW_EXPECT_NOT_EQUAL( uint64( 0 ), reply._snapshot._tradeID );
    SW_EXPECT_EQUAL( kAlice, reply._snapshot._arrSide[0]._accountID );
    SW_EXPECT_EQUAL( kBob, reply._snapshot._arrSide[1]._accountID );

    SW_EXPECT_TRUE( fixture._arrSink[kAliceSlot]._listType.empty() );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._arrSink[kBobSlot]._listType.size() );
    SW_EXPECT_EQUAL( TradeProtocol::Table::getPushTypeOf<TradeInvitedPush>(), fixture._arrSink[kBobSlot]._listType[0] );
    SW_EXPECT_EQUAL( reply._snapshot._tradeID, fixture._arrSink[kBobSlot]._listReply[0]._snapshot._tradeID );
    SW_EXPECT_TRUE( fixture._arrSink[kCarolSlot]._listType.empty() );
}

/** @brief [TradeServiceTest] 찾지 못한 상대: 서버 한 대(접속 상태 없음)면 바로 PeerOffline 이다. 자기 자신 신청은 Invalid 다 */
SW_TEST_CASE( TradeServiceTest, UnknownPeerAndSelf )
{
    TradeServiceFixture fixture;
    SW_EXPECT_TRUE( fixture.invite( kAliceSlot, "nobody" )._result == TradeResult::PeerOffline );
    SW_EXPECT_TRUE( fixture.invite( kAliceSlot, "" )._result == TradeResult::PeerOffline );
    (void)fixture.invite( kAliceSlot, "alice" );
    SW_EXPECT_EQUAL( OnlineError::kInvalidRequest, fixture._response._errorCode ); // 자기 자신에게는 신청할 수 없다
    SW_EXPECT_EQUAL( 0, fixture._tradeLogic.getOpenTradeCount() );
}

/** @brief [TradeServiceTest] 패킷: 메서드마다 깨진 · 빈 몸은 kInvalidRequest 이고 거래가 생기거나 바뀌지 않는다. 다른 타입의 몸도 같다. 모르는 메서드도 같다 */
SW_TEST_CASE( TradeServiceTest, MalformedBodiesAreRefused )
{
    TradeServiceFixture fixture;
    const uint64        tradeID = fixture.invite( kAliceSlot, "bob" )._snapshot._tradeID;
    fixture.clearPushes();
    for ( const uint16 method : { TradeProtocol::Table::getIDOf<TradeInviteMethod>(), TradeProtocol::Table::getIDOf<TradeRespondMethod>(), TradeProtocol::Table::getIDOf<TradeSetOfferMethod>(), TradeProtocol::Table::getIDOf<TradeLockMethod>(), TradeProtocol::Table::getIDOf<TradeConfirmMethod>(), TradeProtocol::Table::getIDOf<TradeCancelMethod>() } )
    {
        SW_EXPECT_EQUAL( OnlineError::kInvalidRequest, fixture.sendRaw( kBobSlot, method, BitWriter{} )._errorCode );
        SW_EXPECT_EQUAL( OnlineError::kInvalidRequest, fixture.sendRaw( kBobSlot, method, test::OnlineTestUtil::makeJunkBody( 24 ) )._errorCode );
    }
    TradeIDRequest idRequest;
    idRequest._tradeID = tradeID;
    SW_EXPECT_EQUAL( OnlineError::kInvalidRequest, fixture.send( kBobSlot, TradeProtocol::Table::getIDOf<TradeRespondMethod>(), idRequest )._errorCode ); // 수락 칸이 없는 다른 메시지
    SW_EXPECT_EQUAL( OnlineError::kInvalidRequest, fixture.sendRaw( kBobSlot, static_cast<uint16>( TradeProtocol::kMethodRange + 0x70 ), BitWriter{} )._errorCode );

    SW_EXPECT_TRUE( fixture._arrSink[kAliceSlot]._listType.empty() );
    SW_EXPECT_TRUE( fixture.respond( kBobSlot, tradeID )._snapshot._state == TradeState::Open ); // 앞의 어느 요청도 초대를 건드리지 않았다
}

/** @brief [TradeServiceTest] 로그인하지 않은 연결은 호스트가 kUnauthenticated 로 막아 바인딩에 닿지 않는다 */
SW_TEST_CASE( TradeServiceTest, AnonymousConnectionIsRefused )
{
    TradeServiceFixture fixture;
    TradePushSink       anonymousSink;
    const int32         anonymous = fixture._pRig->_clients.connect( fixture._pRig->_server._port, { &anonymousSink } );
    fixture.poll();
    TradeInviteRequest request;
    request._peerDisplayName = "bob";
    SW_EXPECT_EQUAL( OnlineError::kUnauthenticated, fixture.send( anonymous, TradeProtocol::Table::getIDOf<TradeInviteMethod>(), request )._errorCode );
    SW_EXPECT_EQUAL( 0, fixture._tradeLogic.getOpenTradeCount() );
    fixture._pRig.reset(); // 받기를 내린 뒤 지역 알림 받이가 사라진다
}

/** @brief [TradeServiceTest] 위조: 없는 거래는 NotFound, 남의 거래는 NotParty 이고, 음수 · 0 · 범위 밖 수량은 Invalid, 항목이 너무 많으면 TooManyLegs 다. 어느 것도 거래를 바꾸지 않는다 */
SW_TEST_CASE( TradeServiceTest, CraftedValuesAreRefused )
{
    TradeServiceFixture fixture;
    fixture.grant( kAlice, "cur.gold", 100 );
    const uint64 tradeID = fixture.invite( kAliceSlot, "bob" )._snapshot._tradeID;
    SW_EXPECT_TRUE( fixture.respond( kBobSlot, tradeID )._result == TradeResult::Ok );

    TradeIDRequest missing;
    missing._tradeID = tradeID + 1000;
    SW_EXPECT_EQUAL( OnlineError::kNotFound, fixture.send( kBobSlot, TradeProtocol::Table::getIDOf<TradeLockMethod>(), missing )._errorCode );
    // 거래 번호 0 은 공통 범주(kNotFound · kInvalidRequest)로 끝나 빈 답(_result 기본값 Ok)이 온다 — 응답 오류 코드로도 판정한다.
    const TradeReply zeroLock = fixture.lock( kBobSlot, 0 );
    SW_EXPECT_TRUE( fixture._response._errorCode != OnlineError::kOk || zeroLock._result != TradeResult::Ok );
    const TradeReply carolLock = fixture.lock( kCarolSlot, tradeID );
    SW_EXPECT_TRUE( carolLock._result == TradeResult::NotParty );
    SW_EXPECT_EQUAL( uint64( 0 ), carolLock._snapshot._tradeID ); // 권한 실패 응답에 남의 거래 내용이 없다(감사 O-4)
    SW_EXPECT_TRUE( fixture.offer( kCarolSlot, tradeID, "cur.gold", 1 )._result == TradeResult::NotParty );

    (void)fixture.offer( kAliceSlot, tradeID, "cur.gold", -5 );
    SW_EXPECT_EQUAL( OnlineError::kInvalidRequest, fixture._response._errorCode );
    (void)fixture.offer( kAliceSlot, tradeID, "cur.gold", 0 );
    SW_EXPECT_EQUAL( OnlineError::kInvalidRequest, fixture._response._errorCode );
    (void)fixture.offer( kAliceSlot, tradeID, "cur.gold", LedgerConstant::kMaxAmount + 1 );
    SW_EXPECT_EQUAL( OnlineError::kInvalidRequest, fixture._response._errorCode );

    TradeOfferRequest tooMany;
    tooMany._tradeID = tradeID;
    for ( int32 index = 0; index <= TradeConstant::kMaxLegsPerSide; ++index )
    {
        LedgerAssetAmount&                      leg = tooMany._listLeg.emplace_back();
        StringBuilder<constant::buffer::kMax64> assetID;
        assetID.appendFormat( "cur.c%#", index );
        leg._assetID = sw::LedgerAssetID::parseOrEmpty( assetID.toString() );
        leg._amount  = 1;
    }
    SW_EXPECT_TRUE( fixture.call( kAliceSlot, TradeProtocol::Table::getIDOf<TradeSetOfferMethod>(), tooMany )._result == TradeResult::TooManyLegs );

    const TradeReply same = fixture.lock( kAliceSlot, tradeID );
    SW_EXPECT_TRUE( same._result == TradeResult::Ok ); // 거절된 제시는 없던 일이라 빈 제시를 잠근다
    SW_EXPECT_TRUE( same._snapshot._arrSide[0]._listLeg.empty() );
    SW_EXPECT_EQUAL( int64( 100 ), fixture.getBalanceOf( kAlice, "cur.gold" ) );
}

/** @brief [TradeServiceTest] 낡은 확정: 본 버전이 지금 버전과 다르면 StaleOffer 이고 아무것도 옮기지 않는다(바꿔치기 사기) */
SW_TEST_CASE( TradeServiceTest, StaleConfirmMovesNothing )
{
    TradeServiceFixture fixture;
    fixture.grant( kAlice, "cur.gold", 100 );
    const uint64 tradeID = fixture.invite( kAliceSlot, "bob" )._snapshot._tradeID;
    SW_EXPECT_TRUE( fixture.respond( kBobSlot, tradeID )._result == TradeResult::Ok );
    SW_EXPECT_TRUE( fixture.offer( kAliceSlot, tradeID, "cur.gold", 10 )._result == TradeResult::Ok );
    SW_EXPECT_TRUE( fixture.lock( kAliceSlot, tradeID )._result == TradeResult::Ok );
    const TradeSnapshot locked = fixture.lock( kBobSlot, tradeID )._snapshot;

    TradeConfirmRequest request;
    request._tradeID          = tradeID;
    request._seenOwnRevision  = locked._arrSide[1]._offerRevision;
    request._seenPeerRevision = locked._arrSide[0]._offerRevision + 1;
    SW_EXPECT_TRUE( fixture.call( kBobSlot, TradeProtocol::Table::getIDOf<TradeConfirmMethod>(), request )._result == TradeResult::StaleOffer );
    SW_EXPECT_EQUAL( int64( 100 ), fixture.getBalanceOf( kAlice, "cur.gold" ) );
}

/** @brief [TradeServiceTest] 정산: 양쪽을 옮기고, 응답에는 요청한 쪽, 닫힘 알림에는 각자의 이동 뒤 잔액만 실린다. 남의 잔액이 섞이지 않는다 */
SW_TEST_CASE( TradeServiceTest, SettlementCarriesOwnBalances )
{
    TradeServiceFixture fixture;
    fixture.grant( kAlice, "cur.gold", 100 );
    fixture.grant( kBob, "cur.gem", 50 );
    const uint64 tradeID = fixture.invite( kAliceSlot, "bob" )._snapshot._tradeID;
    SW_EXPECT_TRUE( fixture.respond( kBobSlot, tradeID )._result == TradeResult::Ok );
    SW_EXPECT_TRUE( fixture.offer( kAliceSlot, tradeID, "cur.gold", 40 )._result == TradeResult::Ok );
    SW_EXPECT_TRUE( fixture.offer( kBobSlot, tradeID, "cur.gem", 20 )._result == TradeResult::Ok );
    SW_EXPECT_TRUE( fixture.lock( kAliceSlot, tradeID )._result == TradeResult::Ok );
    const TradeSnapshot locked = fixture.lock( kBobSlot, tradeID )._snapshot;
    const TradeSnapshot first  = fixture.confirm( kAliceSlot, locked, kAlice )._snapshot;
    SW_EXPECT_FALSE( first.isClosed() );
    fixture.clearPushes();

    const TradeReply settled = fixture.confirm( kBobSlot, first, kBob );
    SW_REQUIRE_TRUE( settled._result == TradeResult::Ok );
    SW_EXPECT_TRUE( settled._snapshot._state == TradeState::Settled );
    SW_EXPECT_TRUE( TradeServiceTestUtil::findBalance( settled._listBalance, "cur.gold" ) == int64( 40 ) );
    SW_EXPECT_TRUE( TradeServiceTestUtil::findBalance( settled._listBalance, "cur.gem" ) == int64( 30 ) );

    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._arrSink[kAliceSlot]._listType.size() );
    SW_EXPECT_EQUAL( TradeProtocol::Table::getPushTypeOf<TradeClosedPush>(), fixture._arrSink[kAliceSlot]._listType[0] );
    const TradeNotification& alicePush = fixture._arrSink[kAliceSlot]._listReply[0];
    SW_EXPECT_TRUE( alicePush._snapshot._state == TradeState::Settled );
    SW_EXPECT_TRUE( TradeServiceTestUtil::findBalance( alicePush._listBalance, "cur.gold" ) == int64( 60 ) );
    SW_EXPECT_TRUE( TradeServiceTestUtil::findBalance( alicePush._listBalance, "cur.gem" ) == int64( 20 ) );

    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._arrSink[kBobSlot]._listType.size() );
    SW_EXPECT_TRUE( TradeServiceTestUtil::findBalance( fixture._arrSink[kBobSlot]._listReply[0]._listBalance, "cur.gold" ) == int64( 40 ) );
    SW_EXPECT_TRUE( fixture._arrSink[kCarolSlot]._listType.empty() );

    SW_EXPECT_EQUAL( int64( 60 ), fixture.getBalanceOf( kAlice, "cur.gold" ) );
    SW_EXPECT_EQUAL( int64( 40 ), fixture.getBalanceOf( kBob, "cur.gold" ) );
}

/** @brief [TradeServiceTest] 제시가 바뀌면 두 당사자에게 갱신 알림이 가고, 거절하면 닫힘 알림과 이유가 간다 */
SW_TEST_CASE( TradeServiceTest, UpdatesAndClosePush )
{
    TradeServiceFixture fixture;
    fixture.grant( kAlice, "cur.gold", 100 );
    const uint64 tradeID = fixture.invite( kAliceSlot, "bob" )._snapshot._tradeID;
    SW_EXPECT_TRUE( fixture.respond( kBobSlot, tradeID )._result == TradeResult::Ok );
    fixture.clearPushes();

    SW_EXPECT_TRUE( fixture.offer( kAliceSlot, tradeID, "cur.gold", 10 )._result == TradeResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._arrSink[kBobSlot]._listType.size() );
    SW_EXPECT_EQUAL( TradeProtocol::Table::getPushTypeOf<TradeUpdatePush>(), fixture._arrSink[kBobSlot]._listType[0] );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture._arrSink[kBobSlot]._listReply[0]._snapshot._arrSide[0]._listLeg.size() );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture._arrSink[kAliceSlot]._listType.size() );
    fixture.clearPushes();

    TradeIDRequest cancel;
    cancel._tradeID = tradeID;
    SW_EXPECT_TRUE( fixture.call( kBobSlot, TradeProtocol::Table::getIDOf<TradeCancelMethod>(), cancel )._result == TradeResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._arrSink[kAliceSlot]._listType.size() );
    SW_EXPECT_EQUAL( TradeProtocol::Table::getPushTypeOf<TradeClosedPush>(), fixture._arrSink[kAliceSlot]._listType[0] );
    SW_EXPECT_TRUE( fixture._arrSink[kAliceSlot]._listReply[0]._snapshot._closeReason == TradeCloseReason::CancelledByParty );
}

/** @brief [TradeServiceTest] 결함: 신청에 제한이 없어 한 사람에게 초대 알림을 도배할 수 있었다. 보낸 계정의 한도는 상대를 찾기 전에, 받는 계정의 한도는 보낸 사람이 달라도 센다 */
SW_TEST_CASE( TradeServiceTest, InvitesAreLimitedPerSenderAndPerPeer )
{
    TradeServiceFixture sender( true, false, 1 );
    TradeInviteRequest  request;
    request._peerDisplayName = "elsewhere";
    SW_EXPECT_EQUAL( 0, sender.send( kAliceSlot, TradeProtocol::Table::getIDOf<TradeInviteMethod>(), request )._count );
    SW_REQUIRE_EQUAL( size_t( 1 ), sender._presence.getPendingCount() );
    sender._presence.answerFront( kInvalidAccountID );
    sender.poll();
    SW_EXPECT_EQUAL( OnlineError::kRateLimited, sender.send( kAliceSlot, TradeProtocol::Table::getIDOf<TradeInviteMethod>(), request )._errorCode );
    SW_EXPECT_EQUAL( size_t( 0 ), sender._presence.getPendingCount() ); // 넘은 신청은 이름 찾기에 닿지 않는다

    TradeServiceFixture peer( false, false, 1000, 1 );
    SW_EXPECT_TRUE( peer.invite( kAliceSlot, "bob" )._result == TradeResult::Ok );
    (void)peer.invite( kCarolSlot, "bob" );
    SW_EXPECT_EQUAL( OnlineError::kRateLimited, peer._response._errorCode );
    SW_EXPECT_EQUAL( size_t( 1 ), peer._arrSink[kBobSlot]._listType.size() );
    SW_EXPECT_TRUE( peer.invite( kCarolSlot, "remote" )._result == TradeResult::Ok ); // 다른 상대에게는 낼 수 있다
}

/** @brief [TradeServiceTest] 결함: 닫힌 거래에 명령을 낼 때마다 상대에게 닫힘 알림이 갔다. 바꾼 호출만 알린다 */
SW_TEST_CASE( TradeServiceTest, CommandsOnAClosedTradePushNothing )
{
    TradeServiceFixture fixture;
    const uint64        tradeID = fixture.invite( kAliceSlot, "bob" )._snapshot._tradeID;
    TradeIDRequest      cancel;
    cancel._tradeID = tradeID;
    SW_EXPECT_TRUE( fixture.call( kAliceSlot, TradeProtocol::Table::getIDOf<TradeCancelMethod>(), cancel )._result == TradeResult::Ok );
    SW_EXPECT_EQUAL( TradeProtocol::Table::getPushTypeOf<TradeClosedPush>(), fixture._arrSink[kBobSlot]._listType.back() );
    fixture.clearPushes();

    const TradeReply repeated = fixture.call( kAliceSlot, TradeProtocol::Table::getIDOf<TradeCancelMethod>(), cancel );
    SW_EXPECT_TRUE( repeated._result == TradeResult::WrongState );
    SW_EXPECT_TRUE( repeated._snapshot.isClosed() ); // 부른 쪽은 답으로 안다
    SW_EXPECT_TRUE( fixture._arrSink[kAliceSlot]._listType.empty() );
    SW_EXPECT_TRUE( fixture._arrSink[kBobSlot]._listType.empty() );
}

/** @brief [TradeServiceTest] 계정이 떠나면 그 계정의 열린 거래를 닫고 상대에게 PartyLeft 로 알린다 */
SW_TEST_CASE( TradeServiceTest, LeavingClosesTheTrade )
{
    TradeServiceFixture fixture;
    const uint64        tradeID = fixture.invite( kAliceSlot, "bob" )._snapshot._tradeID;
    SW_EXPECT_TRUE( fixture.respond( kBobSlot, tradeID )._result == TradeResult::Ok );
    fixture.clearPushes();

    fixture._pRig->_clients.drop( kBobSlot );
    fixture.poll();
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._arrSink[kAliceSlot]._listType.size() );
    SW_EXPECT_EQUAL( TradeProtocol::Table::getPushTypeOf<TradeClosedPush>(), fixture._arrSink[kAliceSlot]._listType[0] );
    SW_EXPECT_TRUE( fixture._arrSink[kAliceSlot]._listReply[0]._snapshot._closeReason == TradeCloseReason::PartyLeft );
    SW_EXPECT_EQUAL( 0, fixture._tradeLogic.getOpenTradeCount() );
}

/** @brief [TradeServiceTest] 서버 여러 대: 이 서버에 없는 이름은 접속 상태 관리자에게 묻고, 답이 오는 다음 틱에 응답한다. 못 찾으면 PeerOffline, 찾기 실패는 kUnavailable, 모르는 찾기 번호는 무시한다 */
SW_TEST_CASE( TradeServiceTest, PresenceLookupFinishesTheInvite )
{
    TradeServiceFixture fixture( true );
    TradeInviteRequest  request;
    request._peerDisplayName = "elsewhere";

    SW_EXPECT_EQUAL( 0, fixture.send( kAliceSlot, TradeProtocol::Table::getIDOf<TradeInviteMethod>(), request )._count ); // 찾기를 기다린다
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._presence.getPendingCount() );
    fixture._presence.answerFront( kInvalidAccountID );
    fixture.poll();
    SW_EXPECT_EQUAL( 1, fixture._response._count );
    SW_EXPECT_TRUE( fixture._response.readReply()._result == TradeResult::PeerOffline );

    SW_EXPECT_EQUAL( 0, fixture.send( kAliceSlot, TradeProtocol::Table::getIDOf<TradeInviteMethod>(), request )._count );
    fixture._presence.failFront(); // 찾기 실패는 PeerOffline 이 아니다 — 상대가 접속해 있는지 모른다
    fixture.poll();
    SW_EXPECT_EQUAL( 1, fixture._response._count );
    SW_EXPECT_TRUE( fixture._response._bOk == SW_FALSE );
    SW_EXPECT_EQUAL( OnlineError::kUnavailable, fixture._response._errorCode );

    SW_EXPECT_EQUAL( 0, fixture.send( kAliceSlot, TradeProtocol::Table::getIDOf<TradeInviteMethod>(), request )._count );
    fixture._presence.answerFront( kBob );
    fixture.poll();
    SW_EXPECT_EQUAL( 1, fixture._response._count );
    const TradeReply reply = fixture._response.readReply();
    SW_EXPECT_TRUE( reply._result == TradeResult::Ok );
    SW_EXPECT_EQUAL( kBob, reply._snapshot._arrSide[1]._accountID );
}

/** @brief [TradeServiceTest] 찾기를 기다리는 사이 신청한 계정이 떠나면 신청을 거둔다 — 뒤늦은 답으로 떠난 계정의 거래가 열려 아무도 닫지 못하면 상대가 시한까지 "거래 중" 이 된다 */
SW_TEST_CASE( TradeServiceTest, LookupOfADepartedAccountOpensNothing )
{
    TradeServiceFixture fixture( true );
    TradeInviteRequest  request;
    request._peerDisplayName = "elsewhere";
    (void)fixture.send( kAliceSlot, TradeProtocol::Table::getIDOf<TradeInviteMethod>(), request );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._presence.getPendingCount() );

    fixture._pRig->_clients.drop( kAliceSlot );
    fixture.poll();
    fixture._presence.answerFront( kBob );
    fixture.poll();
    SW_EXPECT_EQUAL( 0, fixture._tradeLogic.getOpenTradeCount() );
    SW_EXPECT_TRUE( fixture._arrSink[kBobSlot]._listType.empty() );

    SW_EXPECT_TRUE( fixture.invite( kBobSlot, "carol" )._result == TradeResult::Ok ); // 밥은 묶이지 않았다
}

/** @brief [TradeServiceTest] 상대가 이 서버에 연결돼 있지 않으면 알림을 접속 상태 관리자에게 넘긴다 */
SW_TEST_CASE( TradeServiceTest, PushForAnotherServerGoesThroughPresence )
{
    TradeServiceFixture fixture( true );
    const TradeReply    reply = fixture.invite( kAliceSlot, "remote" );
    SW_EXPECT_TRUE( reply._result == TradeResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._presence._listRelayedAccount.size() );
    SW_EXPECT_EQUAL( kRemote, fixture._presence._listRelayedAccount[0] );
}

/** @brief [TradeServiceTest] 저장소 실패는 kUnavailable 이고 같은 요청을 다시 하면 된다 */
SW_TEST_CASE( TradeServiceTest, StoreFailureIsUnavailable )
{
    TradeServiceFixture fixture;
    const uint64        tradeID = fixture.invite( kAliceSlot, "bob" )._snapshot._tradeID;
    MemoryServiceDatabaseTestAccess::armFault( fixture._pRig->_database, ServiceStoreFault::RejectCommit );
    TradeRespondRequest request;
    request._tradeID = tradeID;
    request._bAccept = SW_TRUE;
    SW_EXPECT_EQUAL( OnlineError::kUnavailable, fixture.send( kBobSlot, TradeProtocol::Table::getIDOf<TradeRespondMethod>(), request )._errorCode );
    SW_EXPECT_TRUE( fixture.respond( kBobSlot, tradeID )._result == TradeResult::Ok );
}

/** @brief [TradeServiceTest] 기능 플래그가 꺼지면 모든 요청이 kFeatureDisabled 이고 서비스에 닿지 않는다. 플래그가 없으면 기본은 켬이다 */
SW_TEST_CASE( TradeServiceTest, FeatureFlagBlocksRequests )
{
    TradeServiceFixture fixture( false, true );
    SW_EXPECT_TRUE( fixture.invite( kAliceSlot, "bob" )._result == TradeResult::Ok ); // 플래그 없음 = 켬

    RemoteConfigValue value;
    value._type    = RemoteConfigValueType::Flag;
    value._integer = 0;
    ServiceAuditEntry audit;
    audit._action  = "config.set";
    audit._subject = "config";
    audit._time    = UnixMilliseconds{ 1 };
    fixture._remoteConfig.submitSet( fixture._pRig->_server._store, test::ServiceOperatorTestUtil::makeAllowed(), TradeService::kFeatureFlag, value, audit );
    fixture.poll();

    TradeInviteRequest request;
    request._peerDisplayName = "carol";
    SW_EXPECT_EQUAL( OnlineError::kFeatureDisabled, fixture.send( kBobSlot, TradeProtocol::Table::getIDOf<TradeInviteMethod>(), request )._errorCode );
    SW_EXPECT_EQUAL( OnlineError::kFeatureDisabled, fixture.sendRaw( kBobSlot, TradeProtocol::Table::getIDOf<TradeLockMethod>(), test::OnlineTestUtil::makeJunkBody( 4 ) )._errorCode ); // 몸을 읽기 전에 막는다
    SW_EXPECT_EQUAL( 1, fixture._tradeLogic.getOpenTradeCount() );
}

/** @brief [TradeServiceTest] 다시 시도할 공통 범주(저장소 일시 장애)는 요청 층이 기억하지 않아 같은 멱등 키의 거래 명령 재시도가 서비스에 다시 닿고, 끝난 결과는 기억한다 */
SW_TEST_CASE( TradeServiceTest, RetryableReplyReachesTheServiceAgain )
{
    test::ReplyRetentionFixture<TradeProtocol, TradeReply> fixture;
    TradeReply                                                  finished;
    finished._result = TradeResult::Ok;
    fixture.expectFailureReachesService( TradeProtocol::Table::getIDOf<TradeInviteMethod>(), OnlineError::kUnavailable, finished );
}

SW_TEST_FILE_END()
