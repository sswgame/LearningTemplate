// MatchQueueLogicTest — 매칭 대기열(메모리 캐시 + 프로세스 안 버스): 줄 서기 · 빠지기, 경기 배정 · 팀 · 샤드 포트, 서버 없음 대기와 포기, 시한, 실력 통계,
// 서버 둘의 임대 · 버스 티켓 · 결과 · 취소, 권한 넘어감과 잃은 티켓의 시한, 백필(게임 서버 입구 포함), 로비 배정, 명단 기록 쓰기 실패, 파티 티켓과 파티를 찾는 동안의 빠지기.
// 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Diagnostics/Observability/MetricRegistry.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchBackfillSink.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchQueueLogic.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchSanctionSource.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchServerRoster.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchmakingKitConfig.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/PartyLobbyLogic.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IAccountStatSource.h"
#include "Game/Framework/Runtime/Online/Bus/Server/LocalServerBus.h"
#include "Game/Framework/Runtime/Online/Bus/ServerBus.h"
#include "Game/Framework/Runtime/Online/Bus/ServerBusTopic.h"
#include "Game/Framework/Runtime/Online/Cache/Server/CacheStoreRouter.h"
#include "Game/Framework/Runtime/Online/Cache/Server/MemoryCacheStore.h"
#include "Game/Framework/Runtime/Online/Directory/Server/ServerRegistration.h"
#include "Game/Framework/Runtime/Online/Sanction/Server/ServiceSanctionStore.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchmakingTestPolicy.h"
#include "Unit/Game/Framework/Kits/Feature/Online/OnlineCore/Server/FakeLiveEventQuery.h"
#include "Unit/Game/Framework/Runtime/Online/Cache/Server/MemoryCacheFixture.h"
#include "Unit/Game/Framework/Runtime/Online/Service/Server/OnlineCompletionTestUtil.h"

SW_TEST_FILE_BEGIN( TestMatchQueueLogic )

using namespace sw;

namespace
{
    /** @struct MatchServerRosterTestAccess @brief `MatchServerRoster` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MatchServerRosterTestAccess
    {
        static constexpr const utf8* kMutexField               = "_mutex";
        static constexpr const utf8* kMapAccountToExpireTimeField = "_mapAccountToExpireTime";

        static int32 getExpectedCount( const MatchServerRoster& self )
        {
            scoped_lock<mutex> lock{ const_cast<mutex&>( test::ReflectedFieldRead::readReference<mutex>( self, kMutexField ) ) };
            return static_cast<int32>( test::ReflectedFieldRead::readReference<unordered_map<AccountID, UnixMilliseconds>>( self, kMapAccountToExpireTimeField ).size() );
        }
    };

    /** @struct MatchQueueLogicTestAccess @brief `MatchQueueLogic` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MatchQueueLogicTestAccess
    {
        static constexpr const utf8* kFindModeState = "findModeState";

        static constexpr const utf8* kIsAuthority = "isAuthority";
        static constexpr const utf8* kHasMode     = "hasMode";

        static int32 getQueuedTicketCount( const MatchQueueLogic& self, string_view modeID )
        {
            const MatchQueueLogic::ModeState* const pState = test::ReflectedMethod<const MatchQueueLogic::ModeState*( string_view )>::call( self, kFindModeState, modeID );
            return pState != nullptr ? pState->_maker.getTicketCount() : 0;
        }
        static bool isAuthority( const MatchQueueLogic& self, string_view modeID ) { return test::ReflectedMethod<bool( string_view )>::call( self, kIsAuthority, modeID ); }
        static bool hasMode( const MatchQueueLogic& self, string_view modeID ) { return test::ReflectedMethod<bool( string_view )>::call( self, kHasMode, modeID ); }
    };

    constexpr UnixMilliseconds kNow{ 1700000000000ll };
    constexpr Duration         kMaxWait        = Duration::fromSeconds( 60 );
    constexpr Duration         kMatchTimeLimit = Duration::fromSeconds( 600 );
    constexpr uint64           kGameID         = 500;
    constexpr AccountID        kAlice          = 11;
    constexpr AccountID        kBob            = 12;
    constexpr AccountID        kCarol          = 13;
    constexpr AccountID        kDave           = 14;
    constexpr uint64           kServerA        = 1;
    constexpr uint64           kServerB        = 2;

    /** @brief 1 대 1 모드입니다. @p teamSize 를 키우면 파티 모드입니다. */
    struct MatchQueueTestUtil
    {
        static MatchModeDef makeMode( string_view modeID = "duel", int32 teamSize = 1, string_view ratingStat = "" )
        {
            MatchModeDef mode;
            mode._modeID         = string( modeID );
            mode._teamCount      = 2;
            mode._teamSize       = teamSize;
            mode._maxWait        = kMaxWait;
            mode._matchTimeLimit = kMatchTimeLimit;
            mode._ratingStat     = string( ratingStat );
            return mode;
        }
    };

    /** @brief 통계를 손으로 넣는 창입니다. 넣지 않은 계정은 NotLoaded 입니다. */
    class FakeStatSource final : public IAccountStatSource
    {
    public:
        unordered_map<AccountID, int64> _mapStat{};     ///< 음수는 Missing 이다
        unordered_map<AccountID, int32> _mapRetained{}; ///< 올려 달라고 한 수이다

        AccountStatLookupResult findStat( AccountID accountID, string_view /*statName*/, int64& outValue ) const override
        {
            const auto loadedIt = _mapStat.find( accountID );
            if ( loadedIt == _mapStat.end() )
                return AccountStatLookupResult::NotLoaded;
            if ( loadedIt->second < 0 )
                return AccountStatLookupResult::Missing;
            outValue = loadedIt->second;
            return AccountStatLookupResult::Found;
        }

        void retainStats( AccountID accountID ) override { ++_mapRetained[accountID]; }
        void releaseStats( AccountID accountID ) override { --_mapRetained[accountID]; }
    };

    /** @brief 메모리 캐시 앞에서 명단 기록(`mm/match/`) 쓰기나 서버 목록 색인 읽기를 지게 할 수 있는 캐시입니다. 진 요청은 키를 비워 Invalid 답을 받는다. */
    class RecordFaultCacheStore final : public ICacheStore
    {
    public:
        uint8 _bFailMatchRecord{ SW_FALSE };
        uint8 _bFailServerIndex{ SW_FALSE };

        explicit RecordFaultCacheStore( ICacheStore* pInner )
            : _pInner{ pInner }
        {
        }

        uint64 submit( const CacheRequest& request ) override
        {
            const bool bFailRecord = _bFailMatchRecord != SW_FALSE && request._operation == CacheOperation::Set && request._key.rfind( "mm/match/", 0 ) == 0;
            const bool bFailIndex  = _bFailServerIndex != SW_FALSE && request._operation == CacheOperation::ScoreRange;
            if ( bFailRecord == false && bFailIndex == false )
                return _pInner->submit( request );
            CacheRequest broken = request;
            broken._key.clear();
            return _pInner->submit( broken );
        }

        int32 pollReplies( vector<CacheReply>& outListReply ) override { return _pInner->pollReplies( outListReply ); }
        void  subscribe( string_view channel ) override { _pInner->subscribe( channel ); }
        void  unsubscribe( string_view channel ) override { _pInner->unsubscribe( channel ); }
        int32 pollMessages( vector<CacheMessage>& outListMessage ) override { return _pInner->pollMessages( outListMessage ); }
        int32 getPendingCount() const override { return _pInner->getPendingCount(); }
        void  shutdown() override { _pInner->shutdown(); }

    private:
        ICacheStore* _pInner;
    };

    /** @brief 제한된 계정을 손으로 넣는 확인 창입니다. `_bHold` 면 확인을 쥐고 있다가 `answerHeld` 가 한꺼번에 답한다. */
    class FakeSanctionSource final : public IMatchSanctionSource
    {
    public:
        vector<AccountID> _listBanned{};
        uint8             _bHold{ SW_FALSE };

        void requestMatchBan( uint64 checkTag, const vector<AccountID>& listAccount, UnixMilliseconds /*now*/, const ReadDelegate& onRead ) override
        {
            if ( _bHold != SW_FALSE )
            {
                _listHeld.push_back( HeldCheck{ checkTag, onRead } );
                return;
            }
            MatchmakingServiceResult result{ MatchmakingResult::Ok };
            for ( const AccountID accountID : listAccount )
            {
                if ( VectorUtil::contains( _listBanned, accountID ) )
                    result = MatchmakingResult::MatchBanned;
            }
            onRead( checkTag, result );
        }

        /** @brief 쥐고 있던 확인에 모두 "제한 없음" 으로 답하고, 답한 수를 돌려줍니다. */
        size_t answerHeld()
        {
            const vector<HeldCheck> listHeld = std::move( _listHeld );
            _listHeld.clear();
            for ( const HeldCheck& held : listHeld )
            {
                held._onRead( held._checkTag, MatchmakingResult::Ok );
            }
            return listHeld.size();
        }

    private:
        struct HeldCheck
        {
            uint64       _checkTag{ 0 };
            ReadDelegate _onRead{};
        };

        vector<HeldCheck> _listHeld{};
    };

    /** @brief 서버 하나입니다. 캐시 데이터와 버스 브로커는 빌립니다. @p pBroker 가 없으면 서버 한 대(항상 권한)입니다. */
    struct QueueServer
    {
        MetricRegistry             _metricRegistry;
        ServerBusReadLog           _busReadLog{ _metricRegistry };
        MemoryCacheStore           _cache;
        RecordFaultCacheStore      _faultCache;
        CacheStoreRouter           _router;
        unique_ptr<LocalServerBus> _transport;
        unique_ptr<ServerBus>      _bus;
        FakeSanctionSource         _matchSanction;
        MatchQueueLogic            _queue;

        QueueServer( MemoryCacheDatabase& cacheData, LocalServerBusBroker* pBroker, uint64 serverID )
            : _cache{ &cacheData }
            , _faultCache{ &_cache }
            , _router{}
            , _transport{}
            , _bus{}
            , _matchSanction{}
            , _queue{}
            , _serverID{ serverID }
        {
            _router.initialize( _faultCache );
            if ( pBroker != nullptr )
            {
                _transport = make_unique<LocalServerBus>( pBroker, serverID );
                _bus       = make_unique<ServerBus>( *_transport, _busReadLog );
            }
        }

        ~QueueServer()
        {
            _queue.shutdown();
            _router.shutdown();
        }

        MatchQueueLogic::Dependencies makeDependencies()
        {
            MatchQueueLogic::Dependencies dependencies;
            dependencies._pMatchSanction     = &_matchSanction;
            dependencies._pRouter            = &_router;
            dependencies._seatReservationTTL = Duration::fromMilliseconds( 30000 );
            dependencies._cancelConfirmWait  = Duration::fromMilliseconds( 3000 );
            dependencies._policy             = test::MatchmakingTestPolicy::makeQueue();
            dependencies._pBus               = _bus.get();
            dependencies._serverID           = _serverID;
            return dependencies;
        }

        void start( const vector<MatchModeDef>& listMode ) { SW_EXPECT_TRUE( _queue.initialize( makeDependencies(), listMode ) ); }

        /** @brief 임대 · 서버 목록 · 매처를 한 번 돌리고, 캐시 답과 버스 메시지를 끝까지 나눠 줍니다. */
        void update( UnixMilliseconds now )
        {
            _queue.update( now );
            poll( now );
        }

        void poll( UnixMilliseconds now )
        {
            for ( int32 round = 0; round < 8; ++round )
            {
                int32 job = _router.poll();
                if ( _transport != nullptr )
                {
                    vector<ServerBusTopicChange> listChange;
                    _queue.pollTopicChanges( listChange );
                    for ( const ServerBusTopicChange& change : listChange )
                    {
                        if ( change._bSubscribe == SW_TRUE )
                            _transport->subscribe( change._topic );
                        else
                            _transport->unsubscribe( change._topic );
                    }
                    vector<ServerBusMessage> listMessage;
                    job += _transport->pollMessages( listMessage );
                    for ( const ServerBusMessage& message : listMessage )
                    {
                        _queue.handleBusMessage( *_bus, message, now );
                    }
                }
                if ( job == 0 )
                    return;
            }
        }

        MatchQueueCompletion join( AccountID accountID, UnixMilliseconds now = kNow, string_view modeID = "duel", string_view region = "kr" )
        {
            _queue.joinQueue( accountID, modeID, region, now, 7 );
            return takeCompletion();
        }

        MatchQueueCompletion takeCompletion()
        {
            vector<MatchQueueCompletion> listCompletion;
            _queue.takeCompletions( listCompletion );
            SW_EXPECT_EQUAL( size_t( 1 ), listCompletion.size() );
            return listCompletion.empty() ? MatchQueueCompletion{} : listCompletion[0];
        }

        vector<MatchQueueNotification> takeNotifications()
        {
            return test::OnlineCompletionTestUtil::takeNotifications<MatchQueueNotification>( _queue );
        }

    private:
        uint64 _serverID;
    };

    /** @brief 게임 서버 하나를 디렉터리에 올립니다. */
    struct GameServerEntry
    {
        ServerRegistration _registration;

        void start( CacheStoreRouter& router, UnixMilliseconds now, string_view region = "kr", uint64 serverID = kGameID, int32 capacity = 100, string_view type = "game" )
        {
            ServerDescriptor descriptor;
            descriptor._serverID  = serverID;
            descriptor._type      = string( type );
            descriptor._region    = string( region );
            descriptor._address   = "10.0.0.9";
            descriptor._capacity  = capacity;
            descriptor._port      = 7000;
            descriptor._portCount = 1;
            SW_REQUIRE_TRUE( _registration.initialize( &router, descriptor ) );
            _registration.setState( ServerState::Open );
            _registration.update( now );
        }
    };

    /** @brief 서버 한 대 묶음입니다. */
    struct SoloWorld
    {
        test::MemoryCacheData _cache;
        QueueServer           _server;
        GameServerEntry       _game;

        SoloWorld()
            : _cache{}
            , _server{ _cache._database, nullptr, kServerA }
            , _game{}
        {
        }

        /** @brief 게임 서버를 올리고 목록을 읽어 들입니다. */
        void startWithGameServer( const vector<MatchModeDef>& listMode )
        {
            _server.start( listMode );
            _game.start( _server._router, kNow );
            _server.poll( kNow );
            _server.update( kNow ); // 첫 읽기를 맡긴다
            _server.update( kNow ); // 답을 스냅숏에 넣는다
        }
    };

    /** @brief 서버 둘(캐시 · 버스를 같이 씀) 묶음입니다. 임대 시한을 시계로 민다. */
    struct PairWorld
    {
        test::MemoryCacheData _cache;
        LocalServerBusBroker  _broker;
        QueueServer           _serverA;
        QueueServer           _serverB;
        GameServerEntry       _game;

        PairWorld()
            : _cache{}
            , _broker{}
            , _serverA{ _cache._database, &_broker, kServerA }
            , _serverB{ _cache._database, &_broker, kServerB }
            , _game{}
        {
        }

        void updateBoth( UnixMilliseconds now )
        {
            for ( int32 round = 0; round < 3; ++round )
            {
                _serverA.update( now );
                _serverB.update( now );
            }
        }

        /** @brief A 가 먼저 임대를 잡게 하고 게임 서버를 올립니다. */
        void start( const vector<MatchModeDef>& listMode )
        {
            _serverA.start( listMode );
            _serverB.start( listMode );
            _game.start( _serverA._router, kNow );
            _serverA.update( kNow );
            updateBoth( kNow );
            SW_REQUIRE_TRUE( MatchQueueLogicTestAccess::isAuthority( _serverA._queue, "duel" ) );
            SW_REQUIRE_TRUE( MatchQueueLogicTestAccess::isAuthority( _serverB._queue, "duel" ) == false );
        }
    };

    /** @brief 서버 한 대 + 실제 파티 서비스입니다. */
    struct PartyQueueWorld
    {
        SoloWorld       _world;
        PartyLobbyLogic _party;

        explicit PartyQueueWorld( int32 teamSize )
            : _world{}
            , _party{}
        {
            SW_EXPECT_TRUE( _party.initialize( &_world._server._router, nullptr, kServerA, test::MatchmakingTestPolicy::makePartyLobby(), test::MatchmakingTestPolicy::kMaxPartySize ) );
            MatchQueueLogic::Dependencies dependencies = _world._server.makeDependencies();
            dependencies._pPartyLobby                  = &_party;
            SW_EXPECT_TRUE( _world._server._queue.initialize( dependencies, vector<MatchModeDef>{ MatchQueueTestUtil::makeMode( "duel", teamSize ) } ) );
        }

        ~PartyQueueWorld() { _party.shutdown(); }

        void poll() { _world._server.poll( kNow ); }

        /** @brief 파티 하나를 만듭니다. 파티 id 입니다. */
        uint64 makeParty( AccountID leaderID, AccountID memberID )
        {
            _party.createParty( leaderID, 1 );
            poll();
            vector<PartyLobbyCompletion> listCompletion;
            _party.takeCompletions( listCompletion );
            SW_EXPECT_EQUAL( size_t( 1 ), listCompletion.size() );
            const uint64 partyID = listCompletion.empty() ? 0 : listCompletion[0]._party._partyID;
            _party.inviteToParty( leaderID, memberID, kNow, 2 );
            poll();
            _party.acceptPartyInvite( memberID, partyID, 3 );
            poll();
            listCompletion.clear();
            _party.takeCompletions( listCompletion );
            for ( const PartyLobbyCompletion& completion : listCompletion )
            {
                SW_EXPECT_TRUE( completion._result == MatchmakingResult::Ok );
            }
            return partyID;
        }

        MatchQueueCompletion joinAndWait( AccountID accountID )
        {
            _world._server._queue.joinQueue( accountID, "duel", "kr", kNow, 7 );
            poll();
            return _world._server.takeCompletion();
        }
    };

    struct MatchSanctionSink
    {
        MatchmakingServiceResult _result{ MatchmakingResult::Ok };
        uint64                   _checkTag{ 0 };

        void onRead( uint64 checkTag, MatchmakingServiceResult result )
        {
            _checkTag = checkTag;
            _result   = result;
        }
    };

    /** @brief 서버 둘 + 서버마다 실제 파티 서비스입니다(캐시는 같이 쓴다). A 가 권한입니다. */
    struct PartyPairWorld
    {
        PairWorld       _pair;
        PartyLobbyLogic _partyA;
        PartyLobbyLogic _partyB;

        PartyPairWorld()
            : _pair{}
            , _partyA{}
            , _partyB{}
        {
            SW_EXPECT_TRUE( _partyA.initialize( &_pair._serverA._router, nullptr, kServerA, test::MatchmakingTestPolicy::makePartyLobby(), test::MatchmakingTestPolicy::kMaxPartySize ) );
            SW_EXPECT_TRUE( _partyB.initialize( &_pair._serverB._router, nullptr, kServerB, test::MatchmakingTestPolicy::makePartyLobby(), test::MatchmakingTestPolicy::kMaxPartySize ) );
            const vector<MatchModeDef>    listMode{ MatchQueueTestUtil::makeMode( "duel", 2 ) };
            MatchQueueLogic::Dependencies dependenciesA = _pair._serverA.makeDependencies();
            dependenciesA._pPartyLobby                  = &_partyA;
            SW_EXPECT_TRUE( _pair._serverA._queue.initialize( dependenciesA, listMode ) );
            MatchQueueLogic::Dependencies dependenciesB = _pair._serverB.makeDependencies();
            dependenciesB._pPartyLobby                  = &_partyB;
            SW_EXPECT_TRUE( _pair._serverB._queue.initialize( dependenciesB, listMode ) );
            _pair._serverA.update( kNow );
            _pair.updateBoth( kNow );
            SW_EXPECT_TRUE( MatchQueueLogicTestAccess::isAuthority( _pair._serverA._queue, "duel" ) );
        }

        ~PartyPairWorld()
        {
            _partyA.shutdown();
            _partyB.shutdown();
        }

        /** @brief A 에서 파티 하나를 만듭니다. */
        void makePartyOnA( AccountID leaderID, AccountID memberID )
        {
            _partyA.createParty( leaderID, 1 );
            _pair._serverA.poll( kNow );
            vector<PartyLobbyCompletion> listCompletion;
            _partyA.takeCompletions( listCompletion );
            SW_REQUIRE_EQUAL( size_t( 1 ), listCompletion.size() );
            const uint64 partyID = listCompletion[0]._party._partyID;
            _partyA.inviteToParty( leaderID, memberID, kNow, 2 );
            _pair._serverA.poll( kNow );
            _partyA.acceptPartyInvite( memberID, partyID, 3 );
            _pair._serverA.poll( kNow );
            listCompletion.clear();
            _partyA.takeCompletions( listCompletion );
            for ( const PartyLobbyCompletion& completion : listCompletion )
            {
                SW_EXPECT_TRUE( completion._result == MatchmakingResult::Ok );
            }
        }
    };
} // namespace

/** @brief [MatchQueueLogicTest] 시작: 실력 모드에 통계 창이 없으면 false, id 규칙이 틀린 모드는 빼고 나머지만 등록한다 */
SW_TEST_CASE( MatchQueueLogicTest, InitializeChecksModes )
{
    SW_EXPECT_LOG( "MatchQueueLogic.MatchQueueModeRatedStat" );
    SW_EXPECT_LOG( "Matchmaker.ModeRefused" );
    SoloWorld world;
    SW_EXPECT_FALSE( world._server._queue.initialize( world._server.makeDependencies(), vector<MatchModeDef>{ MatchQueueTestUtil::makeMode( "rated", 1, "rating" ) } ) );

    SW_REQUIRE_TRUE( world._server._queue.initialize( world._server.makeDependencies(), vector<MatchModeDef>{ MatchQueueTestUtil::makeMode( "Bad Mode" ), MatchQueueTestUtil::makeMode( "duel" ) } ) );
    SW_EXPECT_FALSE( MatchQueueLogicTestAccess::hasMode( world._server._queue, "Bad Mode" ) );
    SW_EXPECT_TRUE( MatchQueueLogicTestAccess::hasMode( world._server._queue, "duel" ) );
    SW_EXPECT_TRUE( MatchQueueLogicTestAccess::isAuthority( world._server._queue, "duel" ) ); // 버스가 없으면 항상 권한이다
}

/** @brief [MatchQueueLogicTest] 줄 서기 · 빠지기: 모르는 모드 · 틀린 지역은 거절, 두 번 서면 AlreadyQueued, 빠지면 Cancelled 를 받고 다시 설 수 있다. 티켓 id 위쪽은 서버 id 다 */
SW_TEST_CASE( MatchQueueLogicTest, JoinAndLeave )
{
    SoloWorld world;
    world._server.start( vector<MatchModeDef>{ MatchQueueTestUtil::makeMode() } );
    MatchQueueLogic& queue = world._server._queue;

    SW_EXPECT_TRUE( world._server.join( kAlice, kNow, "nope" )._result == MatchmakingResult::UnknownMode );
    SW_EXPECT_TRUE( world._server.join( kAlice, kNow, "duel", "" )._result.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( world._server.join( kAlice, kNow, "duel", "Not A Region" )._result.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_EQUAL( 0, queue.getLocalTicketCount() );

    const MatchQueueCompletion joined = world._server.join( kAlice );
    SW_EXPECT_TRUE( joined._result == MatchmakingResult::Ok );
    SW_EXPECT_EQUAL( kServerA, joined._ticketID >> 32 );
    SW_EXPECT_EQUAL( 1, queue.getLocalTicketCount() );
    SW_EXPECT_EQUAL( 1, MatchQueueLogicTestAccess::getQueuedTicketCount( queue, "duel" ) );
    SW_EXPECT_TRUE( world._server.join( kAlice )._result == MatchmakingResult::AlreadyQueued );

    queue.leaveQueue( kBob, 8 );
    SW_EXPECT_TRUE( world._server.takeCompletion()._result == MatchmakingResult::NotQueued );
    queue.leaveQueue( kAlice, 8 );
    const MatchQueueCompletion left = world._server.takeCompletion();
    SW_EXPECT_TRUE( left._result == MatchmakingResult::Ok );
    SW_EXPECT_EQUAL( joined._ticketID, left._ticketID );
    const vector<MatchQueueNotification> listCancelled = world._server.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 1 ), listCancelled.size() );
    SW_EXPECT_TRUE( listCancelled[0]._assignment._result == MatchQueueResult::Cancelled );
    SW_EXPECT_EQUAL( 0, MatchQueueLogicTestAccess::getQueuedTicketCount( queue, "duel" ) );
    SW_EXPECT_TRUE( world._server.join( kAlice )._result == MatchmakingResult::Ok );

    queue.removeAccount( kAlice ); // 떠나도 같이 빠진다
    SW_EXPECT_EQUAL( 0, queue.getLocalTicketCount() );
    SW_EXPECT_EQUAL( 0, MatchQueueLogicTestAccess::getQueuedTicketCount( queue, "duel" ) );
}

/** @brief [MatchQueueLogicTest] 모르는 모드의 줄 서기 · 로비는 거절하고 모드 표에 그 모드를 더하지 않는다(결함: 모드 표의 `operator[]` 가 기본 규칙의 모드를 끼워 넣었다) */
SW_TEST_CASE( MatchQueueLogicTest, UnknownModeIsRefusedWithoutRegistering )
{
    SW_EXPECT_LOG( "MatchQueueLogic.MatchQueueNoServerLobby" );
    SoloWorld world;
    world._server.start( vector<MatchModeDef>{ MatchQueueTestUtil::makeMode() } );
    MatchQueueLogic& queue = world._server._queue;

    SW_EXPECT_TRUE( world._server.join( kAlice, kNow, "nope" )._result == MatchmakingResult::UnknownMode );
    LobbySnapshot lobby;
    lobby._lobbyID = 9;
    lobby._modeID  = "nope";
    lobby._listMember.push_back( LobbyMember{ kAlice, 0, SW_TRUE } );
    queue.placeLobby( lobby, kNow );
    const vector<MatchQueueNotification> listResult = world._server.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 1 ), listResult.size() );
    SW_EXPECT_TRUE( listResult[0]._assignment._result == MatchQueueResult::NoServer );

    SW_EXPECT_FALSE( MatchQueueLogicTestAccess::hasMode( queue, "nope" ) );
    SW_EXPECT_EQUAL( 0, queue.getLocalTicketCount() );
    SW_EXPECT_TRUE( world._server.join( kAlice )._result == MatchmakingResult::Ok ); // 등록한 모드는 그대로 받는다
}

/** @brief [MatchQueueLogicTest] 일정 모드: 이벤트가 닫혀 있거나 일정 조회가 없으면 ModeClosed 이고, 열리면 받는다. 다른 모드는 상관없다 */
SW_TEST_CASE( MatchQueueLogicTest, ScheduledModeQueuesOnlyWhileItsEventIsOpen )
{
    MatchModeDef boss = MatchQueueTestUtil::makeMode( "boss", 2 );
    boss._liveEvent   = "world_boss";
    const vector<MatchModeDef> listMode{ boss, MatchQueueTestUtil::makeMode() };
    {
        SoloWorld world; // 일정 조회가 없는 서버
        world._server.start( listMode );
        SW_EXPECT_TRUE( world._server.join( kAlice, kNow, "boss" )._result == MatchmakingResult::ModeClosed );
        SW_EXPECT_TRUE( world._server.join( kAlice )._result == MatchmakingResult::Ok );
    }
    SoloWorld                     world;
    test::FakeLiveEventQuery      events;
    MatchQueueLogic::Dependencies dependencies = world._server.makeDependencies();
    dependencies._pLiveEvents                  = &events;
    SW_REQUIRE_TRUE( world._server._queue.initialize( dependencies, listMode ) );
    SW_EXPECT_TRUE( world._server.join( kAlice, kNow, "boss" )._result == MatchmakingResult::ModeClosed );
    events._openEvent = "world_boss";
    SW_EXPECT_TRUE( world._server.join( kAlice, kNow, "boss" )._result == MatchmakingResult::Ok );
}

/** @brief [MatchQueueLogicTest] 매칭 제한: 제한된 계정의 줄 서기는 MatchBanned 이고 티켓이 없다. 확인을 기다리는 동안은 AlreadyQueued, 떠나면 NotQueued 다 */
SW_TEST_CASE( MatchQueueLogicTest, BannedAccountCannotQueue )
{
    SoloWorld world;
    world._server.start( vector<MatchModeDef>{ MatchQueueTestUtil::makeMode() } );
    MatchQueueLogic& queue = world._server._queue;
    world._server._matchSanction._listBanned.push_back( kAlice );

    SW_EXPECT_TRUE( world._server.join( kAlice )._result == MatchmakingResult::MatchBanned );
    SW_EXPECT_EQUAL( 0, queue.getLocalTicketCount() );
    SW_EXPECT_TRUE( world._server.join( kBob )._result == MatchmakingResult::Ok );

    world._server._matchSanction._bHold = SW_TRUE;
    queue.joinQueue( kCarol, "duel", "kr", kNow, 7 );
    queue.joinQueue( kCarol, "duel", "kr", kNow, 8 );
    SW_EXPECT_TRUE( world._server.takeCompletion()._result == MatchmakingResult::AlreadyQueued );
    queue.removeAccount( kCarol );
    SW_EXPECT_TRUE( world._server.takeCompletion()._result == MatchmakingResult::NotQueued );
}

/** @brief [MatchQueueLogicTest] 로비 만들기는 등록된 모드만, 정원은 모드의 팀 수 × 팀 인원까지 받는다. 아무 모드 id 나 받으면 그 id 마다 로비 목록 캐시 키가 생기고 시작은 늘 실패한다 */
SW_TEST_CASE( MatchQueueLogicTest, LobbyNeedsARegisteredModeAndFittingCapacity )
{
    SoloWorld world;
    world._server.start( vector<MatchModeDef>{ MatchQueueTestUtil::makeMode( "duel", 1 ) } ); // 2 팀 × 1 명
    const MatchQueueLogic& queue = world._server._queue;
    LobbySnapshot          lobby;
    lobby._modeID         = "nope";
    lobby._maxMemberCount = 2;
    SW_EXPECT_TRUE( queue.validateLobby( lobby ) == MatchmakingResult::UnknownMode );
    lobby._modeID = "duel";
    SW_EXPECT_TRUE( queue.validateLobby( lobby ) == MatchmakingResult::Ok );
    lobby._maxMemberCount = 3;
    SW_EXPECT_TRUE( queue.validateLobby( lobby ).hasError( OnlineError::kInvalidRequest ) );
}

/** @brief [MatchQueueLogicTest] 시작 인원은 모드 데이터가 정한다 — 클라이언트가 보낸 값은 버린다 */
SW_TEST_CASE( MatchQueueLogicTest, LobbyStartMinimumComesFromTheMode )
{
    MatchModeDef solo         = MatchQueueTestUtil::makeMode( "solo", 1 );
    solo._minStartMemberCount = 1;

    SoloWorld world;
    world._server.start( vector<MatchModeDef>{ solo, MatchQueueTestUtil::makeMode( "duel", 1 ) } );
    const MatchQueueLogic& queue = world._server._queue;
    LobbySnapshot          lobby;
    lobby._modeID              = "solo";
    lobby._minStartMemberCount = PartyLobbyLimit::kMaxLobbySize;
    queue.applyModeRules( lobby );
    SW_EXPECT_EQUAL( 1, lobby._minStartMemberCount );
    lobby._modeID = "duel";
    queue.applyModeRules( lobby );
    SW_EXPECT_EQUAL( PartyLobbyLimit::kMinLobbySize, lobby._minStartMemberCount );
}

/** @brief [MatchQueueLogicTest] 방 설정은 모드가 선언한 규칙의 범위 안 정수만 받는다 — 선언이 없는 모드 · 모르는 키 · 겹친 키 · 정수가 아닌 값 · 범위 밖 값은 거절한다 */
SW_TEST_CASE( MatchQueueLogicTest, LobbySettingsMustMatchTheDeclaredRoomRules )
{
    ContentRuleDef rule;
    rule._id              = hashed_string( "difficulty" );
    rule._maxValue        = 2;
    rule._defaultValue    = 1;
    MatchModeDef room     = MatchQueueTestUtil::makeMode( "room", 1 );
    room._listRoomRuleDef = vector<ContentRuleDef>{ rule };

    SoloWorld world;
    world._server.start( vector<MatchModeDef>{ room, MatchQueueTestUtil::makeMode( "duel", 1 ) } );
    const MatchQueueLogic& queue = world._server._queue;
    LobbySnapshot          lobby;
    lobby._maxMemberCount = 2;
    lobby._modeID         = "room";
    lobby._listSetting    = vector<LobbySetting>{
        LobbySetting{ "difficulty", "2" }
    };
    SW_EXPECT_TRUE( queue.validateLobby( lobby ) == MatchmakingResult::Ok );
    for ( const LobbySetting& rejected : {
              LobbySetting{"difficulty",    "3"},
              LobbySetting{"difficulty",   "-1"},
              LobbySetting{"difficulty", "hard"},
              LobbySetting{       "map",    "1"}
    } )
    {
        lobby._listSetting = vector<LobbySetting>{ rejected };
        SW_EXPECT_TRUE( queue.validateLobby( lobby ).hasError( OnlineError::kInvalidRequest ) );
    }
    lobby._listSetting = vector<LobbySetting>{
        LobbySetting{"difficulty", "0"},
        LobbySetting{"difficulty", "2"}
    };
    SW_EXPECT_TRUE( queue.validateLobby( lobby ).hasError( OnlineError::kInvalidRequest ) );
    lobby._modeID      = "duel";
    lobby._listSetting = vector<LobbySetting>{
        LobbySetting{ "difficulty", "1" }
    };
    SW_EXPECT_TRUE( queue.validateLobby( lobby ).hasError( OnlineError::kInvalidRequest ) );
}

/** @brief [MatchQueueLogicTest] 방 설정의 수는 모드가 선언한 규칙 수가 정한다 — 옛 상한 8 을 넘는 로비도 받고 그대로 돌아온다 */
SW_TEST_CASE( MatchQueueLogicTest, LobbySettingsPastTheOldCapAreAccepted )
{
    constexpr int32 kRuleCount = 40;
    MatchModeDef    room       = MatchQueueTestUtil::makeMode( "room", 1 );
    LobbySnapshot   lobby;
    lobby._maxMemberCount = 2;
    lobby._modeID         = "room";
    for ( int32 index = 0; index < kRuleCount; ++index )
    {
        StringBuilder<constant::buffer::kMax64> key;
        key.appendFormat( "rule_%#", index );
        ContentRuleDef rule;
        rule._id       = hashed_string( key.view() );
        rule._maxValue = 1;
        room._listRoomRuleDef.push_back( rule );
        lobby._listSetting.push_back( LobbySetting{ key.toString(), "1" } );
    }
    SoloWorld world;
    world._server.start( vector<MatchModeDef>{ room } );
    SW_EXPECT_TRUE( world._server._queue.validateLobby( lobby ) == MatchmakingResult::Ok );
    test::NetBodyTestUtil::expectPayloadRoundTrips( lobby );
}

/** @brief [MatchQueueLogicTest] 배정: 두 사람이 묶이면 같은 경기 id · 서버 주소를 받고 서로 다른 팀이며, 티켓이 끝나 다시 줄을 설 수 있다 */
SW_TEST_CASE( MatchQueueLogicTest, FormedMatchIsPlacedOnAServer )
{
    SoloWorld world;
    world.startWithGameServer( vector<MatchModeDef>{ MatchQueueTestUtil::makeMode() } );
    SW_EXPECT_TRUE( world._server.join( kAlice )._result == MatchmakingResult::Ok );
    SW_EXPECT_TRUE( world._server.join( kBob )._result == MatchmakingResult::Ok );

    world._server.update( kNow + Duration::fromMilliseconds( 1 ) );
    const vector<MatchQueueNotification> listFound = world._server.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 2 ), listFound.size() );
    const MatchAssignment& first  = listFound[0]._assignment;
    const MatchAssignment& second = listFound[1]._assignment;
    SW_EXPECT_TRUE( first._result == MatchQueueResult::Found );
    SW_EXPECT_TRUE( first._matchID != 0 );
    SW_EXPECT_EQUAL( first._matchID, second._matchID );
    SW_EXPECT_EQUAL( kGameID, first._serverID );
    SW_EXPECT_EQUAL( string( "10.0.0.9" ), first._address );
    SW_EXPECT_EQUAL( uint16( 7000 ), first._port );
    SW_EXPECT_TRUE( first._team != second._team );
    SW_REQUIRE_EQUAL( size_t( 1 ), first._listTeammate.size() );
    SW_EXPECT_EQUAL( listFound[0]._recipientID, first._listTeammate[0] );

    SW_EXPECT_EQUAL( 0, world._server._queue.getLocalTicketCount() );
    SW_EXPECT_TRUE( world._server.join( kAlice, kNow + Duration::fromMilliseconds( 2 ) )._result == MatchmakingResult::Ok );
}

/** @brief [MatchQueueLogicTest] 서버가 없으면 경기를 쥐고 기다리다 서버가 뜨면 배정하고, 30 초가 지나면 NoServer 로 끝낸다 */
SW_TEST_CASE( MatchQueueLogicTest, UnplacedMatchWaitsThenGivesUp )
{
    SW_EXPECT_LOG( "MatchQueueLogic.MatchQueueNoServerMatch" );
    SoloWorld world;
    world._server.start( vector<MatchModeDef>{ MatchQueueTestUtil::makeMode() } );
    SW_EXPECT_TRUE( world._server.join( kAlice )._result == MatchmakingResult::Ok );
    SW_EXPECT_TRUE( world._server.join( kBob )._result == MatchmakingResult::Ok );
    world._server.update( kNow );
    SW_EXPECT_TRUE( world._server.takeNotifications().empty() );
    SW_EXPECT_EQUAL( 2, world._server._queue.getLocalTicketCount() );

    world._server.update( kNow + test::MatchmakingTestPolicy::makeQueue()._noServerGiveUp - Duration::fromMilliseconds( 1 ) );
    SW_EXPECT_TRUE( world._server.takeNotifications().empty() );

    world._server.update( kNow + test::MatchmakingTestPolicy::makeQueue()._noServerGiveUp );
    const vector<MatchQueueNotification> listGaveUp = world._server.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 2 ), listGaveUp.size() );
    SW_EXPECT_TRUE( listGaveUp[0]._assignment._result == MatchQueueResult::NoServer );
    SW_EXPECT_EQUAL( 0, world._server._queue.getLocalTicketCount() );
}

/** @brief [MatchQueueLogicTest] 상대가 없으면 모드 시한에 Timeout 을 받고 티켓이 끝난다 */
SW_TEST_CASE( MatchQueueLogicTest, TicketTimesOutAtModeDeadline )
{
    SoloWorld world;
    world.startWithGameServer( vector<MatchModeDef>{ MatchQueueTestUtil::makeMode() } );
    SW_EXPECT_TRUE( world._server.join( kAlice )._result == MatchmakingResult::Ok );
    world._server.update( kNow + kMaxWait + Duration::fromMilliseconds( 1 ) );
    const vector<MatchQueueNotification> listTimedOut = world._server.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 1 ), listTimedOut.size() );
    SW_EXPECT_TRUE( listTimedOut[0]._assignment._result == MatchQueueResult::Timeout );
    SW_EXPECT_EQUAL( string( "duel" ), listTimedOut[0]._assignment._modeID );
    SW_EXPECT_EQUAL( 0, world._server._queue.getLocalTicketCount() );
}

/** @brief [MatchQueueLogicTest] 실력: 값이 있으면 그 값, 읽었지만 없으면 초기 실력으로 묶는다 — 실력 차가 크면 묶이지 않는다 */
SW_TEST_CASE( MatchQueueLogicTest, RatingComesFromStatSource )
{
    SoloWorld                     world;
    FakeStatSource                stats;
    MatchQueueLogic::Dependencies dependencies = world._server.makeDependencies();
    dependencies._pStatSource                  = &stats;
    MatchModeDef mode                          = MatchQueueTestUtil::makeMode( "duel", 1, "rating" );
    mode._ratingWindowPerSecond                = 0;
    mode._baseRatingWindow                     = 100;
    SW_REQUIRE_TRUE( world._server._queue.initialize( dependencies, vector<MatchModeDef>{ mode } ) );
    world._game.start( world._server._router, kNow );
    world._server.poll( kNow );
    world._server.update( kNow );
    world._server.update( kNow );

    stats._mapStat[kAlice] = 3000;
    stats._mapStat[kBob]   = -1; // 한 번도 바뀌지 않았다 — 초기 실력 1500
    stats._mapStat[kCarol] = 3050;
    SW_EXPECT_TRUE( world._server.join( kAlice )._result == MatchmakingResult::Ok );
    SW_EXPECT_TRUE( world._server.join( kBob )._result == MatchmakingResult::Ok );
    world._server.update( kNow + Duration::fromMilliseconds( 1 ) );
    SW_EXPECT_TRUE( world._server.takeNotifications().empty() ); // 3000 과 1500 은 묶이지 않는다

    SW_EXPECT_TRUE( world._server.join( kCarol )._result == MatchmakingResult::Ok );
    world._server.update( kNow + Duration::fromMilliseconds( 2 ) );
    const vector<MatchQueueNotification> listFound = world._server.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 2 ), listFound.size() );
    for ( const MatchQueueNotification& notification : listFound )
    {
        SW_EXPECT_TRUE( notification._recipientID == kAlice || notification._recipientID == kCarol );
    }
}

/** @brief [MatchQueueLogicTest] 서버 둘: 임대를 잡은 A 가 권한이고, B 에서 선 티켓도 버스로 A 의 매처에 들어가 묶이며, 결과는 티켓을 낸 서버가 받는다. 게임 서버 주제로 접속 명단이 간다 */
SW_TEST_CASE( MatchQueueLogicTest, AuthorityRunsMatchesAcrossServers )
{
    PairWorld world;
    world.start( vector<MatchModeDef>{ MatchQueueTestUtil::makeMode() } );
    LocalServerBus gameBus( &world._broker, kGameID );
    gameBus.subscribe( MatchQueueLogic::makeAssignTopic( kGameID ) );

    SW_EXPECT_TRUE( world._serverA.join( kAlice )._result == MatchmakingResult::Ok );
    SW_EXPECT_TRUE( world._serverB.join( kBob )._result == MatchmakingResult::Ok );
    world._serverB.poll( kNow );
    world._serverA.poll( kNow );
    SW_EXPECT_EQUAL( 2, MatchQueueLogicTestAccess::getQueuedTicketCount( world._serverA._queue, "duel" ) );
    SW_EXPECT_EQUAL( 0, MatchQueueLogicTestAccess::getQueuedTicketCount( world._serverB._queue, "duel" ) );

    world.updateBoth( kNow + Duration::fromMilliseconds( 1 ) );
    const vector<MatchQueueNotification> listA = world._serverA.takeNotifications();
    const vector<MatchQueueNotification> listB = world._serverB.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 1 ), listA.size() );
    SW_REQUIRE_EQUAL( size_t( 1 ), listB.size() );
    SW_EXPECT_EQUAL( kAlice, listA[0]._recipientID );
    SW_EXPECT_EQUAL( kBob, listB[0]._recipientID );
    SW_EXPECT_EQUAL( listA[0]._assignment._matchID, listB[0]._assignment._matchID );
    SW_EXPECT_TRUE( listB[0]._assignment._result == MatchQueueResult::Found );
    SW_EXPECT_EQUAL( 0, world._serverB._queue.getLocalTicketCount() );

    vector<ServerBusMessage> listGame;
    SW_EXPECT_EQUAL( 1, gameBus.pollMessages( listGame ) );
}

/** @brief [MatchQueueLogicTest] 전용 인스턴스 모드(serverType raid): 서로 다른 서버에서 선 두 사람이 game 서버를 두고 raid 서버 한 곳으로 함께 배정된다 */
SW_TEST_CASE( MatchQueueLogicTest, DedicatedTypeModeGathersBothServersOnItsInstance )
{
    constexpr uint64 kRaidID = 600;
    PairWorld        world;
    GameServerEntry  raid;
    raid.start( world._serverA._router, kNow, "kr", kRaidID, 100, "raid" );
    MatchModeDef mode = MatchQueueTestUtil::makeMode();
    mode._serverType  = "raid";
    world.start( vector<MatchModeDef>{ mode } );

    SW_EXPECT_TRUE( world._serverA.join( kAlice )._result == MatchmakingResult::Ok );
    SW_EXPECT_TRUE( world._serverB.join( kBob )._result == MatchmakingResult::Ok );
    world._serverB.poll( kNow );
    world._serverA.poll( kNow );
    world.updateBoth( kNow + Duration::fromMilliseconds( 1 ) );
    const vector<MatchQueueNotification> listA = world._serverA.takeNotifications();
    const vector<MatchQueueNotification> listB = world._serverB.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 1 ), listA.size() );
    SW_REQUIRE_EQUAL( size_t( 1 ), listB.size() );
    SW_EXPECT_EQUAL( kRaidID, listA[0]._assignment._serverID );
    SW_EXPECT_EQUAL( kRaidID, listB[0]._assignment._serverID );
}

/** @brief [MatchQueueLogicTest] B 에서 빠지면 취소가 버스로 권한 매처까지 간다 */
SW_TEST_CASE( MatchQueueLogicTest, CancelReachesAuthorityOverBus )
{
    PairWorld world;
    world.start( vector<MatchModeDef>{ MatchQueueTestUtil::makeMode() } );
    SW_EXPECT_TRUE( world._serverB.join( kBob )._result == MatchmakingResult::Ok );
    world._serverA.poll( kNow );
    SW_EXPECT_EQUAL( 1, MatchQueueLogicTestAccess::getQueuedTicketCount( world._serverA._queue, "duel" ) );

    world._serverB._queue.leaveQueue( kBob, 8 );
    SW_EXPECT_EQUAL( 1, world._serverB._queue.getLocalTicketCount() ); // 권한 서버의 확인을 기다린다
    world._serverA.poll( kNow );
    SW_EXPECT_EQUAL( 0, MatchQueueLogicTestAccess::getQueuedTicketCount( world._serverA._queue, "duel" ) );
    world._serverB.poll( kNow );
    SW_EXPECT_EQUAL( 0, world._serverB._queue.getLocalTicketCount() );
    SW_EXPECT_TRUE( world._serverB.takeCompletion()._result == MatchmakingResult::Ok );
}

/** @brief [MatchQueueLogicTest] 빠지기와 경기가 겹치면 경기가 이긴다 — 권한 서버가 이미 짝지었으면 Cancelled 를 내지 않고, 낸 서버는 Found 를 받아 빠지기를 NotQueued 로 끝낸다(감사 O-18: 예전에는 바로 Cancelled 로 끝내 늦게 온 Found 를 버렸다) */
SW_TEST_CASE( MatchQueueLogicTest, LeaveRacingAFormedMatchYieldsToFound )
{
    PairWorld world;
    world.start( vector<MatchModeDef>{ MatchQueueTestUtil::makeMode() } );
    SW_EXPECT_TRUE( world._serverB.join( kBob )._result == MatchmakingResult::Ok );
    world._serverA.poll( kNow );
    SW_EXPECT_TRUE( world._serverA.join( kAlice )._result == MatchmakingResult::Ok );
    world._serverA.update( kNow + Duration::fromMilliseconds( 1 ) ); // 경기가 났다 — 밥의 Found 는 아직 버스 위다
    world._serverB._queue.leaveQueue( kBob, 9 );
    world._serverA.poll( kNow + Duration::fromMilliseconds( 1 ) ); // 이미 짝지어졌으니 빼지 않는다
    world._serverB.poll( kNow + Duration::fromMilliseconds( 1 ) );
    const vector<MatchQueueNotification> listBob = world._serverB.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 1 ), listBob.size() );
    SW_EXPECT_TRUE( listBob[0]._assignment._result == MatchQueueResult::Found );
    SW_EXPECT_TRUE( world._serverB.takeCompletion()._result == MatchmakingResult::NotQueued );
}

/** @brief [MatchQueueLogicTest] 확인을 기다리는 동안 다시 빠지기를 낸 요청도 모두 답을 받는다(결함: 앞 요청의 태그를 덮어 그 호출이 답 없이 남았다) */
SW_TEST_CASE( MatchQueueLogicTest, EveryLeaveRequestIsAnswered )
{
    PairWorld world;
    world.start( vector<MatchModeDef>{ MatchQueueTestUtil::makeMode() } );
    SW_REQUIRE_TRUE( world._serverB.join( kAlice )._result == MatchmakingResult::Ok );
    world.updateBoth( kNow + Duration::fromMilliseconds( 1 ) );

    world._serverB._queue.leaveQueue( kAlice, 8 );
    world._serverB._queue.leaveQueue( kAlice, 9 ); // 권한 서버(A)의 확인이 오기 전
    world.updateBoth( kNow + Duration::fromMilliseconds( 2 ) );
    vector<MatchQueueCompletion> listCompletion;
    world._serverB._queue.takeCompletions( listCompletion );
    SW_REQUIRE_EQUAL( size_t( 2 ), listCompletion.size() );
    SW_EXPECT_EQUAL( uint64( 8 ), listCompletion[0]._requestTag );
    SW_EXPECT_TRUE( listCompletion[0]._result == MatchmakingResult::Ok );
    SW_EXPECT_EQUAL( uint64( 9 ), listCompletion[1]._requestTag );
    SW_EXPECT_TRUE( listCompletion[1]._result == MatchmakingResult::Ok );
}

/** @brief [MatchQueueLogicTest] 권한 서버의 답이 시한 안에 오지 않으면(권한이 없다) 빠진 것으로 끝낸다 */
SW_TEST_CASE( MatchQueueLogicTest, LeaveWithoutAuthorityEndsAtTheConfirmDeadline )
{
    PairWorld world;
    world.start( vector<MatchModeDef>{ MatchQueueTestUtil::makeMode() } );
    SW_EXPECT_TRUE( world._serverB.join( kBob )._result == MatchmakingResult::Ok );
    // 권한 서버 A 를 돌리지 않는다 — 빼 달라는 버스 메시지에 아무도 답하지 않는다
    world._serverB._queue.leaveQueue( kBob, 8 );
    world._serverB.update( kNow + Duration::fromMilliseconds( 2999 ) );
    SW_EXPECT_EQUAL( 1, world._serverB._queue.getLocalTicketCount() );
    world._serverB.update( kNow + Duration::fromMilliseconds( 3000 ) ); // 시한과 같은 시각에 끝난다(`DeadlineQueue::takeDue`)
    SW_EXPECT_EQUAL( 0, world._serverB._queue.getLocalTicketCount() );
    SW_EXPECT_TRUE( world._serverB.takeCompletion()._result == MatchmakingResult::Ok );
}

/** @brief [MatchQueueLogicTest] 권한 서버가 멎으면 임대가 끝나 B 가 이어받는다. A 가 돌아와도 임대를 잃은 줄 알고 매처를 비우며, 사라진 티켓은 낸 서버의 시한이 Timeout 으로 알린다 */
SW_TEST_CASE( MatchQueueLogicTest, AuthorityFailsOverAndLostTicketsTimeOut )
{
    PairWorld world;
    world.start( vector<MatchModeDef>{ MatchQueueTestUtil::makeMode() } );
    SW_EXPECT_TRUE( world._serverB.join( kBob )._result == MatchmakingResult::Ok );
    world._serverA.poll( kNow );
    SW_EXPECT_EQUAL( 1, MatchQueueLogicTestAccess::getQueuedTicketCount( world._serverA._queue, "duel" ) );

    world._cache._clock.advance( test::MatchmakingTestPolicy::makeQueue()._leaseTTL + sw::Duration::fromMilliseconds( 1 ) );
    const UnixMilliseconds takeover = kNow + test::MatchmakingTestPolicy::makeQueue()._leaseTTL + Duration::fromMilliseconds( 1 );
    world._serverB.update( takeover ); // A 는 돌지 않는다
    SW_EXPECT_TRUE( MatchQueueLogicTestAccess::isAuthority( world._serverB._queue, "duel" ) );

    world._serverA.update( takeover ); // 돌아온 A 는 비교 후 쓰기에 진다
    SW_EXPECT_FALSE( MatchQueueLogicTestAccess::isAuthority( world._serverA._queue, "duel" ) );
    SW_EXPECT_EQUAL( 0, MatchQueueLogicTestAccess::getQueuedTicketCount( world._serverA._queue, "duel" ) );

    SW_EXPECT_TRUE( world._serverB.takeNotifications().empty() );
    const UnixMilliseconds deadline = kNow + kMaxWait + ( test::MatchmakingTestPolicy::makeQueue()._noServerGiveUp + test::MatchmakingTestPolicy::makeQueue()._resultGrace );
    world._serverB.update( deadline - Duration::fromMilliseconds( 1 ) );
    SW_EXPECT_TRUE( world._serverB.takeNotifications().empty() ); // 시한 전이다
    world._serverB.update( deadline );
    const vector<MatchQueueNotification> listTimedOut = world._serverB.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 1 ), listTimedOut.size() );
    SW_EXPECT_TRUE( listTimedOut[0]._assignment._result == MatchQueueResult::Timeout );
}

/** @brief [MatchQueueLogicTest] 게임 서버는 배정 버스를 잃어도 명단 기록으로 접속을 받는다(감사 O-6). 기록은 경기 시한까지 살아 경기 중 재접속도 받고, 시한이 지나면 거절한다 */
SW_TEST_CASE( MatchQueueLogicTest, GameServerAcceptsFromMatchRecordWithoutBus )
{
    SoloWorld world; // 버스가 없다 — 배정 버스 메시지가 하나도 닿지 않는 경우(잃은 것과 같다)
    world.startWithGameServer( vector<MatchModeDef>{ MatchQueueTestUtil::makeMode() } );
    MatchServerRoster agent;
    agent.initialize( kGameID, 100, test::MatchmakingTestPolicy::makeAgent() );
    agent.startReading( &world._server._router );

    SW_EXPECT_TRUE( world._server.join( kAlice )._result == MatchmakingResult::Ok );
    SW_EXPECT_TRUE( world._server.join( kBob )._result == MatchmakingResult::Ok );
    world._server.update( kNow + Duration::fromMilliseconds( 1 ) );
    const vector<MatchQueueNotification> listFound = world._server.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 2 ), listFound.size() );
    SW_EXPECT_TRUE( listFound[0]._assignment._result == MatchQueueResult::Found );
    SW_EXPECT_FALSE( agent.isAccepted( kAlice ) ); // 아직 기록을 읽지 않았다

    agent.update( kNow + Duration::fromMilliseconds( 1 ) );
    world._server.poll( kNow + Duration::fromMilliseconds( 1 ) );
    SW_EXPECT_TRUE( agent.isAccepted( kAlice ) ); // Found 인데 거절되던 자리이다
    SW_EXPECT_TRUE( agent.isAccepted( kBob ) );
    SW_EXPECT_FALSE( agent.isAccepted( kCarol ) );

    const UnixMilliseconds reconnect = kNow + Duration::fromMilliseconds( 1 ) + test::MatchmakingTestPolicy::makeAgent()._expectTTL + Duration::fromMilliseconds( 1 ); // 버스 명단이었으면 지워졌을 시각이다
    agent.update( reconnect );
    world._server.poll( reconnect );
    SW_EXPECT_TRUE( agent.isAccepted( kAlice ) );

    agent.update( kNow + kMatchTimeLimit + Duration::fromMilliseconds( 1 ) );
    SW_EXPECT_FALSE( agent.isAccepted( kAlice ) );
    agent.shutdown();
}

/** @brief [MatchQueueLogicTest] 백필: 경기 중 빈 슬롯을 새 경기보다 먼저 채우고, 들어갈 사람은 그 경기 id · 게임 서버 주소를 받는다. 모르는 모드 · 모양이 틀린 요청은 거절한다 */
SW_TEST_CASE( MatchQueueLogicTest, BackfillFillsRunningMatchFirst )
{
    SW_EXPECT_LOG( "MatchQueueLogic.MatchQueueBackfillUnknownMode" );
    SW_EXPECT_LOG( "MatchQueueLogic.MatchQueueBackfillMatchDoes" );
    SoloWorld world;
    world.startWithGameServer( vector<MatchModeDef>{ MatchQueueTestUtil::makeMode() } );

    MatchBackfillRequest request;
    request._matchID       = 77;
    request._modeID        = "duel";
    request._region        = "kr";
    request._serverID      = kGameID;
    request._address       = "10.0.0.5";
    request._port          = 7100;
    request._portCount     = 1;
    request._averageRating = 1500;
    request._listOpenSlot  = vector<int32>{ 0, 1 };

    MatchBackfillRequest unknownMode = request;
    unknownMode._modeID              = "nope";
    SW_EXPECT_TRUE( world._server._queue.submitBackfill( unknownMode ) == MatchmakingResult::UnknownMode );
    MatchBackfillRequest badShape = request;
    badShape._listOpenSlot        = vector<int32>{ 1 };
    SW_EXPECT_TRUE( world._server._queue.submitBackfill( badShape ).hasError( OnlineError::kInvalidRequest ) );

    SW_EXPECT_TRUE( world._server._queue.submitBackfill( request ) == MatchmakingResult::Ok );
    SW_EXPECT_TRUE( world._server.join( kAlice )._result == MatchmakingResult::Ok );
    world._server.update( kNow + Duration::fromMilliseconds( 1 ) );
    const vector<MatchQueueNotification> listFound = world._server.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 1 ), listFound.size() );
    SW_EXPECT_TRUE( listFound[0]._assignment._result == MatchQueueResult::Found );
    SW_EXPECT_EQUAL( uint64( 77 ), listFound[0]._assignment._matchID );
    SW_EXPECT_EQUAL( string( "10.0.0.5" ), listFound[0]._assignment._address );
    SW_EXPECT_EQUAL( 1, listFound[0]._assignment._team );
    SW_EXPECT_EQUAL( 0, world._server._queue.getLocalTicketCount() );
}

/** @brief [MatchQueueLogicTest] 명단 기록 쓰기가 지면 Found 대신 NoServer 다 — 게임 서버가 수락을 판정할 기록이 없는 배정에 Found 를 내면 그 사람은 접속에서 거절된다(감사 O-6). 로비도 같다 */
SW_TEST_CASE( MatchQueueLogicTest, MatchRecordWriteFailureEndsAsNoServer )
{
    SW_EXPECT_LOG( "MatchQueueLogic.MatchRecordWriteFailed" );
    SoloWorld world;
    world.startWithGameServer( vector<MatchModeDef>{ MatchQueueTestUtil::makeMode() } );
    MatchServerRoster agent;
    agent.initialize( kGameID, 100, test::MatchmakingTestPolicy::makeAgent() );
    agent.startReading( &world._server._router );
    world._server._faultCache._bFailMatchRecord = SW_TRUE;

    SW_EXPECT_TRUE( world._server.join( kAlice )._result == MatchmakingResult::Ok );
    SW_EXPECT_TRUE( world._server.join( kBob )._result == MatchmakingResult::Ok );
    world._server.update( kNow + Duration::fromMilliseconds( 1 ) );
    const vector<MatchQueueNotification> listResult = world._server.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 2 ), listResult.size() );
    SW_EXPECT_TRUE( listResult[0]._assignment._result == MatchQueueResult::NoServer );
    SW_EXPECT_TRUE( listResult[1]._assignment._result == MatchQueueResult::NoServer );
    SW_EXPECT_EQUAL( uint64( 0 ), listResult[0]._assignment._serverID );
    SW_EXPECT_EQUAL( 0, world._server._queue.getLocalTicketCount() ); // 티켓이 끝나 다시 줄을 설 수 있다

    agent.update( kNow + Duration::fromMilliseconds( 1 ) );
    world._server.poll( kNow + Duration::fromMilliseconds( 1 ) );
    SW_EXPECT_FALSE( agent.isAccepted( kAlice ) ); // 기록이 없으니 받을 사람도 없다 — Found 를 받지 않았으므로 맞다

    LobbySnapshot lobby;
    lobby._lobbyID = 9;
    lobby._modeID  = "duel";
    lobby._listMember.push_back( LobbyMember{ kAlice, 0, SW_TRUE } );
    lobby._listMember.push_back( LobbyMember{ kBob, 1, SW_TRUE } );
    world._server._queue.placeLobby( lobby, kNow + Duration::fromMilliseconds( 2 ) );
    world._server.poll( kNow + Duration::fromMilliseconds( 2 ) );
    const vector<MatchQueueNotification> listLobby = world._server.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 2 ), listLobby.size() );
    SW_EXPECT_TRUE( listLobby[0]._assignment._result == MatchQueueResult::NoServer );
    agent.shutdown();
}

/** @brief [MatchQueueLogicTest] 로비 경기의 방 설정은 명단 기록을 따라 게임 서버의 자리에 닿는다 */
SW_TEST_CASE( MatchQueueLogicTest, LobbySettingsReachTheGameServerSeat )
{
    SoloWorld world;
    world.startWithGameServer( vector<MatchModeDef>{ MatchQueueTestUtil::makeMode( "duel", 1 ) } );
    MatchServerRoster agent;
    agent.initialize( kGameID, 100, test::MatchmakingTestPolicy::makeAgent() );
    agent.startReading( &world._server._router );

    LobbySnapshot lobby;
    lobby._lobbyID = 9;
    lobby._modeID  = "duel";
    lobby._listMember.push_back( LobbyMember{ kAlice, 0, SW_TRUE } );
    lobby._listMember.push_back( LobbyMember{ kBob, 1, SW_TRUE } );
    lobby._listSetting = vector<LobbySetting>{
        LobbySetting{ "difficulty", "2" }
    };
    world._server._queue.placeLobby( lobby, kNow );
    world._server.poll( kNow );
    agent.update( kNow + Duration::fromMilliseconds( 1 ) );
    world._server.poll( kNow + Duration::fromMilliseconds( 1 ) );

    const MatchServerRoster::PlayerSlot* const pSeat = agent.findSeat( kAlice );
    SW_REQUIRE_NOT_NULL( pSeat );
    SW_REQUIRE_EQUAL( size_t( 1 ), pSeat->_listSetting.size() );
    SW_EXPECT_TRUE( pSeat->_listSetting[0]._value == "2" );
    agent.shutdown();
}

/** @brief [MatchQueueLogicTest] 명단에 없는 계정이 접속하면 게임 서버는 답을 미루고, 1 초 주기를 기다리지 않고 다음 틱에 목록을 읽어 정한다 — 버스를 잃은 첫 접속이 거절 없이 받아들여진다(감사 O-6) */
SW_TEST_CASE( MatchQueueLogicTest, UnknownConnectWaitsForTheMatchList )
{
    SoloWorld world; // 버스가 없다 — 배정 버스 메시지를 잃은 것과 같다
    world.startWithGameServer( vector<MatchModeDef>{ MatchQueueTestUtil::makeMode() } );
    MatchServerRoster agent;
    agent.initialize( kGameID, 100, test::MatchmakingTestPolicy::makeAgent() );
    agent.startReading( &world._server._router );
    agent.update( kNow ); // 첫 읽기 — 목록이 아직 없다. 다음 주기는 1 초 뒤이다
    world._server.poll( kNow );

    SW_EXPECT_TRUE( world._server.join( kAlice )._result == MatchmakingResult::Ok );
    SW_EXPECT_TRUE( world._server.join( kBob )._result == MatchmakingResult::Ok );
    world._server.update( kNow + Duration::fromMilliseconds( 1 ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), world._server.takeNotifications().size() );

    SW_EXPECT_TRUE( agent.evaluateAdmission( kAlice ) == NetAuthenticationResult::Pending );
    SW_EXPECT_TRUE( agent.evaluateAdmission( kCarol ) == NetAuthenticationResult::Pending ); // 배정받지 않았는지 아직 모른다
    agent.update( kNow + Duration::fromMilliseconds( 2 ) );
    world._server.poll( kNow + Duration::fromMilliseconds( 2 ) );
    SW_EXPECT_TRUE( agent.evaluateAdmission( kAlice ) == NetAuthenticationResult::Accepted ); // 주기(1 초)를 기다리지 않는다
    SW_EXPECT_TRUE( agent.evaluateAdmission( kCarol ) == NetAuthenticationResult::Rejected ); // 다 읽어도 없다
    SW_EXPECT_TRUE( agent.evaluateAdmission( kCarol ) == NetAuthenticationResult::Pending );  // 새 접속은 새로 읽고 정한다
    agent.shutdown();
}

/** @brief [MatchQueueLogicTest] 게임 서버의 백필 입구: 서버 id · 주소 · 포트는 서버 설명에서 채우고, 모르는 모드 · 모양이 틀린 요청은 버스로 보내기 전에 거절한다 */
SW_TEST_CASE( MatchQueueLogicTest, BackfillSenderFillsServerFromDescriptor )
{
    SW_EXPECT_LOG( "MatchQueueLogic.MatchQueueBackfillUnknownMode" );
    SW_EXPECT_LOG( "MatchQueueLogic.MatchQueueBackfillMatchDoes" );
    PairWorld world; // 백필을 내는 B 는 권한이 아니다 — 모양이 틀린 요청이 버스로 나가 권한 서버에서 조용히 버려지던 자리이다
    world.start( vector<MatchModeDef>{ MatchQueueTestUtil::makeMode() } );

    ServerDescriptor descriptor;
    descriptor._serverID  = kGameID;
    descriptor._type      = "game";
    descriptor._region    = "kr";
    descriptor._address   = "10.0.0.5";
    descriptor._port      = 7100;
    descriptor._portCount = 1;
    MatchServerRoster agent; // 이 테스트는 자리를 꺼내지 않는다(빈 슬롯을 직접 적는다)
    MatchBackfillSink sender;
    agent.initialize( kGameID, 100, test::MatchmakingTestPolicy::makeAgent() );
    sender.initialize( &world._serverB._queue, &agent, descriptor );

    MatchBackfillSlots slots;
    slots._matchID       = 77;
    slots._modeID        = "duel";
    slots._averageRating = 1500;
    slots._listOpenSlot  = vector<int32>{ 0, 1 };

    MatchBackfillSlots unknownMode = slots;
    unknownMode._modeID            = "nope";
    SW_EXPECT_TRUE( sender.submitBackfill( unknownMode, kNow ) == MatchmakingResult::UnknownMode );
    MatchBackfillSlots badShape = slots;
    badShape._listOpenSlot      = vector<int32>{ 1 };
    SW_EXPECT_TRUE( sender.submitBackfill( badShape, kNow ).hasError( OnlineError::kInvalidRequest ) );

    SW_EXPECT_TRUE( sender.submitBackfill( slots, kNow ) == MatchmakingResult::Ok );
    world.updateBoth( kNow );
    SW_EXPECT_TRUE( world._serverA.join( kAlice )._result == MatchmakingResult::Ok );
    world.updateBoth( kNow + Duration::fromMilliseconds( 1 ) );
    const vector<MatchQueueNotification> listFound = world._serverA.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 1 ), listFound.size() );
    SW_EXPECT_TRUE( listFound[0]._assignment._result == MatchQueueResult::Found );
    SW_EXPECT_EQUAL( uint64( 77 ), listFound[0]._assignment._matchID );
    SW_EXPECT_EQUAL( kGameID, listFound[0]._assignment._serverID );
    SW_EXPECT_EQUAL( string( "10.0.0.5" ), listFound[0]._assignment._address );
    SW_EXPECT_EQUAL( uint16( 7100 ), listFound[0]._assignment._port );
    SW_EXPECT_EQUAL( 1, listFound[0]._assignment._team );
}

/** @brief [MatchQueueLogicTest] 로비 배정: 팀은 로비 그대로이고 멤버마다 알린다. 새로 읽은 목록에도 서버가 없거나 모르는 모드면 NoServer 다. 경기 id 는 매처의 것과 겹치지 않는다 */
SW_TEST_CASE( MatchQueueLogicTest, LobbyPlacementKeepsTeams )
{
    SW_EXPECT_LOG( "MatchQueueLogic.MatchQueueNoServerLobby" );
    SoloWorld world;
    world._server.start( vector<MatchModeDef>{ MatchQueueTestUtil::makeMode() } );

    LobbySnapshot lobby;
    lobby._lobbyID = 9;
    lobby._modeID  = "duel";
    lobby._listMember.push_back( LobbyMember{ kAlice, 0, SW_TRUE } );
    lobby._listMember.push_back( LobbyMember{ kBob, 1, SW_TRUE } );

    world._server._queue.placeLobby( lobby, kNow );              // 서버가 없다
    SW_EXPECT_TRUE( world._server.takeNotifications().empty() ); // 가진 스냅숏만 보고 끝내지 않는다
    world._server.update( kNow );                                // 목록을 새로 읽는다. 시작 요청 뒤에 시작한 읽기다(읽는 쪽이 번호로 안다)
    SW_EXPECT_TRUE( world._server.takeNotifications().empty() );
    world._server.update( kNow ); // 그 읽기의 판에도 없다 — 한 번 더 읽지 않고 끝낸다(앞에는 요청 뒤의 읽기인지 몰라 읽기를 한 번 더 했다)
    vector<MatchQueueNotification> listResult = world._server.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 2 ), listResult.size() );
    SW_EXPECT_TRUE( listResult[0]._assignment._result == MatchQueueResult::NoServer );

    world._game.start( world._server._router, kNow, "eu" ); // 로비는 다른 지역도 받는다
    world._server.poll( kNow );
    world._server.update( kNow + Duration::fromMilliseconds( 2001 ) );
    world._server.update( kNow + Duration::fromMilliseconds( 2001 ) );
    world._server._queue.placeLobby( lobby, kNow + Duration::fromMilliseconds( 2001 ) );
    world._server.poll( kNow + Duration::fromMilliseconds( 2001 ) ); // Found 는 명단 기록이 남은 뒤에 간다
    listResult = world._server.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 2 ), listResult.size() );
    SW_EXPECT_TRUE( listResult[0]._assignment._result == MatchQueueResult::Found );
    SW_EXPECT_EQUAL( kGameID, listResult[0]._assignment._serverID );
    SW_EXPECT_EQUAL( 0, listResult[0]._assignment._team );
    SW_EXPECT_EQUAL( 1, listResult[1]._assignment._team );
    SW_EXPECT_EQUAL( kServerA, listResult[0]._assignment._matchID >> 32 );

    lobby._modeID = "nope";
    world._server._queue.placeLobby( lobby, kNow + Duration::fromMilliseconds( 2001 ) );
    listResult = world._server.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 2 ), listResult.size() );
    SW_EXPECT_TRUE( listResult[0]._assignment._result == MatchQueueResult::NoServer );
}

/** @brief [MatchQueueLogicTest] 마지막 목록 읽기 뒤에 등록한 서버도 로비 시작이 찾는다 — 읽기 주기(2 초)를 기다리지 않고 목록을 새로 읽는다(결함: 가진 스냅숏만 보고 바로 NoServer 를 내 `Net.loginConnect.room` 이 흔들렸다) */
SW_TEST_CASE( MatchQueueLogicTest, LobbyStartFindsAServerRegisteredAfterTheLastRead )
{
    SoloWorld world;
    world._server.start( vector<MatchModeDef>{ MatchQueueTestUtil::makeMode() } );
    world._server.update( kNow ); // 첫 읽기: 서버가 아직 없다
    world._game.start( world._server._router, kNow );
    world._server.poll( kNow );

    LobbySnapshot lobby;
    lobby._lobbyID = 9;
    lobby._modeID  = "duel";
    lobby._listMember.push_back( LobbyMember{ kAlice, 0, SW_TRUE } );
    lobby._listMember.push_back( LobbyMember{ kBob, 1, SW_TRUE } );
    const UnixMilliseconds started = kNow + Duration::fromMilliseconds( 33 ); // 읽기 주기가 차기 전이다
    world._server._queue.placeLobby( lobby, started );
    SW_EXPECT_TRUE( world._server.takeNotifications().empty() );
    world._server.update( started ); // 목록을 새로 읽는다
    world._server.update( started ); // 새 판에서 고른다. Found 는 명단 기록이 남은 뒤에 간다
    const vector<MatchQueueNotification> listFound = world._server.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 2 ), listFound.size() );
    SW_EXPECT_TRUE( listFound[0]._assignment._result == MatchQueueResult::Found );
    SW_EXPECT_EQUAL( kGameID, listFound[0]._assignment._serverID );
}

/** @brief [MatchQueueLogicTest] 로비 시작 때 이미 읽는 중이던 목록은 시작 전의 것이다 — 거기에 서버가 없으면 한 번 더 읽어, 그 읽기가 시작한 뒤에 등록한 서버를 찾는다 */
SW_TEST_CASE( MatchQueueLogicTest, LobbyStartReadsAgainAfterAReadAlreadyInFlight )
{
    SoloWorld world;
    world._server.start( vector<MatchModeDef>{ MatchQueueTestUtil::makeMode() } );
    world._server._queue.update( kNow ); // 첫 읽기를 맡긴다. 메모리 캐시는 맡을 때 읽으므로 이 답에는 서버가 없다
    world._game.start( world._server._router, kNow );

    LobbySnapshot lobby;
    lobby._lobbyID = 9;
    lobby._modeID  = "duel";
    lobby._listMember.push_back( LobbyMember{ kAlice, 0, SW_TRUE } );
    lobby._listMember.push_back( LobbyMember{ kBob, 1, SW_TRUE } );
    world._server._queue.placeLobby( lobby, kNow );
    world._server.poll( kNow );   // 읽던 것이 끝난다. 서버가 없는 판이다
    world._server.update( kNow ); // 그 판에서 고르지 못해 다시 읽는다
    SW_EXPECT_TRUE( world._server.takeNotifications().empty() );
    world._server.update( kNow ); // 시작 요청 뒤에 시작한 읽기의 판에서 고른다
    const vector<MatchQueueNotification> listFound = world._server.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 2 ), listFound.size() );
    SW_EXPECT_TRUE( listFound[0]._assignment._result == MatchQueueResult::Found );
}

/** @brief [MatchQueueLogicTest] 서버 목록 읽기가 지는 동안에는 새 판이 오지 않는다 — 로비 시작은 배정 포기 시한(`_noServerGiveUp`)에 NoServer 로 끝나 시작 중에 갇히지 않는다 */
SW_TEST_CASE( MatchQueueLogicTest, LobbyStartGivesUpWhileTheServerListCannotBeRead )
{
    SW_EXPECT_LOG( "MatchQueueLogic.MatchQueueNoServerLobby" );
    SoloWorld world;
    world._server.start( vector<MatchModeDef>{ MatchQueueTestUtil::makeMode() } );
    world._server._faultCache._bFailServerIndex = SW_TRUE;

    LobbySnapshot lobby;
    lobby._lobbyID = 9;
    lobby._modeID  = "duel";
    lobby._listMember.push_back( LobbyMember{ kAlice, 0, SW_TRUE } );
    lobby._listMember.push_back( LobbyMember{ kBob, 1, SW_TRUE } );
    world._server._queue.placeLobby( lobby, kNow );
    world._server.update( kNow );
    world._server.update( kNow + test::MatchmakingTestPolicy::makeQueue()._noServerGiveUp - Duration::fromMilliseconds( 1 ) );
    SW_EXPECT_TRUE( world._server.takeNotifications().empty() );

    world._server.update( kNow + test::MatchmakingTestPolicy::makeQueue()._noServerGiveUp );
    const vector<MatchQueueNotification> listGaveUp = world._server.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 2 ), listGaveUp.size() );
    SW_EXPECT_TRUE( listGaveUp[0]._assignment._result == MatchQueueResult::NoServer );
}

/** @brief [MatchQueueLogicTest] 같은 서버의 다른 모드 경기는 id 가 다르고 명단 기록도 따로 남는다 — 게임 서버가 네 사람을 모두 받는다(결함: 대기열마다 순번을 1 부터 세어 두 모드의 첫 경기가 같은 id 였다) */
SW_TEST_CASE( MatchQueueLogicTest, MatchesOfDifferentModesKeepTheirOwnRecords )
{
    SoloWorld world;
    world.startWithGameServer( vector<MatchModeDef>{ MatchQueueTestUtil::makeMode( "duel" ), MatchQueueTestUtil::makeMode( "arena" ) } );
    MatchServerRoster agent;
    agent.initialize( kGameID, 100, test::MatchmakingTestPolicy::makeAgent() );
    agent.startReading( &world._server._router );

    SW_EXPECT_TRUE( world._server.join( kAlice, kNow, "duel" )._result == MatchmakingResult::Ok );
    SW_EXPECT_TRUE( world._server.join( kBob, kNow, "duel" )._result == MatchmakingResult::Ok );
    SW_EXPECT_TRUE( world._server.join( kCarol, kNow, "arena" )._result == MatchmakingResult::Ok );
    SW_EXPECT_TRUE( world._server.join( kDave, kNow, "arena" )._result == MatchmakingResult::Ok );
    world._server.update( kNow + Duration::fromMilliseconds( 1 ) );
    const vector<MatchQueueNotification> listFound = world._server.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 4 ), listFound.size() );
    uint64 duelMatchID  = 0;
    uint64 arenaMatchID = 0;
    for ( const MatchQueueNotification& found : listFound )
    {
        SW_EXPECT_TRUE( found._assignment._result == MatchQueueResult::Found );
        if ( found._assignment._modeID == "duel" )
            duelMatchID = found._assignment._matchID;
        else
            arenaMatchID = found._assignment._matchID;
    }
    SW_EXPECT_TRUE( duelMatchID != arenaMatchID );

    agent.update( kNow + Duration::fromMilliseconds( 1 ) );
    world._server.poll( kNow + Duration::fromMilliseconds( 1 ) );
    SW_EXPECT_TRUE( agent.isAccepted( kAlice ) );
    SW_EXPECT_TRUE( agent.isAccepted( kBob ) );
    SW_EXPECT_TRUE( agent.isAccepted( kCarol ) );
    SW_EXPECT_TRUE( agent.isAccepted( kDave ) );
    agent.shutdown();
}

/** @brief [MatchQueueLogicTest] 매칭 서버가 다시 떠도 앞 실행의 경기 id 를 다시 쓰지 않는다 — 앞 경기의 명단 기록(경기 시한까지 산다)을 덮지 않고, 게임 서버가 이미 읽은 기록으로 보고 건너뛰지 않는다. 로비 경기도 같다 */
SW_TEST_CASE( MatchQueueLogicTest, RestartedServerDoesNotReuseMatchIDs )
{
    SoloWorld world;
    world.startWithGameServer( vector<MatchModeDef>{ MatchQueueTestUtil::makeMode() } );
    LobbySnapshot lobby;
    lobby._lobbyID = 9;
    lobby._modeID  = "duel";
    lobby._listMember.push_back( LobbyMember{ kAlice, 0, SW_TRUE } );
    lobby._listMember.push_back( LobbyMember{ kBob, 1, SW_TRUE } );

    const auto placeOneMatch = []( QueueServer& server ) -> uint64
    {
        SW_EXPECT_TRUE( server.join( kAlice )._result == MatchmakingResult::Ok );
        SW_EXPECT_TRUE( server.join( kBob )._result == MatchmakingResult::Ok );
        server.update( kNow + Duration::fromMilliseconds( 1 ) );
        const vector<MatchQueueNotification> listFound = server.takeNotifications();
        SW_EXPECT_EQUAL( size_t( 2 ), listFound.size() );
        return listFound.empty() ? 0 : listFound[0]._assignment._matchID;
    };
    const auto placeOneLobby = [&lobby]( QueueServer& server ) -> uint64
    {
        server._queue.placeLobby( lobby, kNow + Duration::fromMilliseconds( 1 ) );
        server.poll( kNow + Duration::fromMilliseconds( 1 ) );
        const vector<MatchQueueNotification> listFound = server.takeNotifications();
        SW_EXPECT_EQUAL( size_t( 2 ), listFound.size() );
        return listFound.empty() ? 0 : listFound[0]._assignment._matchID;
    };
    const uint64 firstMatchID = placeOneMatch( world._server );
    const uint64 firstLobbyID = placeOneLobby( world._server );

    QueueServer restarted{ world._cache._database, nullptr, kServerA };
    restarted.start( vector<MatchModeDef>{ MatchQueueTestUtil::makeMode() } );
    restarted.update( kNow ); // 서버 목록 첫 읽기를 맡긴다
    restarted.update( kNow ); // 답을 스냅숏에 넣는다
    const uint64 secondMatchID = placeOneMatch( restarted );
    const uint64 secondLobbyID = placeOneLobby( restarted );
    SW_EXPECT_TRUE( firstMatchID != 0 && secondMatchID != 0 );
    SW_EXPECT_TRUE( firstMatchID != secondMatchID );
    SW_EXPECT_TRUE( firstLobbyID != 0 && secondLobbyID != 0 );
    SW_EXPECT_TRUE( firstLobbyID != secondLobbyID );
}

/** @brief [MatchQueueLogicTest] 파티: 파티장이 서면 파티 전체의 티켓이고 파티원은 NotPartyLeader, 파티원이 떠나면 티켓이 함께 끝나며 모두에게 Cancelled 가 간다 */
SW_TEST_CASE( MatchQueueLogicTest, PartyLeaderQueuesWholeParty )
{
    PartyQueueWorld party( 2 );
    (void)party.makeParty( kAlice, kBob );

    SW_EXPECT_TRUE( party.joinAndWait( kBob )._result == MatchmakingResult::NotPartyLeader );
    SW_EXPECT_EQUAL( 0, party._world._server._queue.getLocalTicketCount() );
    SW_EXPECT_TRUE( party.joinAndWait( kAlice )._result == MatchmakingResult::Ok );
    SW_EXPECT_EQUAL( 1, party._world._server._queue.getLocalTicketCount() );
    SW_EXPECT_TRUE( party.joinAndWait( kAlice )._result == MatchmakingResult::AlreadyQueued );

    party._world._server._queue.leaveQueue( kBob, 8 ); // 파티원이 빠져도 파티 티켓이 빠진다
    SW_EXPECT_TRUE( party._world._server.takeCompletion()._result == MatchmakingResult::Ok );
    const vector<MatchQueueNotification> listCancelled = party._world._server.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 2 ), listCancelled.size() );
    SW_EXPECT_TRUE( listCancelled[0]._assignment._result == MatchQueueResult::Cancelled );
    SW_EXPECT_EQUAL( 0, party._world._server._queue.getLocalTicketCount() );
    party.poll();
    SW_EXPECT_TRUE( party.joinAndWait( kAlice )._result == MatchmakingResult::Ok ); // 파티 기록의 티켓도 지워졌다
}

/** @brief [MatchQueueLogicTest] 파티에 들어간 계정의 혼자 낸 티켓은 빠지고 파티 티켓은 남는다(결함: 남은 티켓이 파티장의 줄 서기를 막거나 한 계정이 두 경기에 배정됐다) */
SW_TEST_CASE( MatchQueueLogicTest, JoiningAPartyRemovesOnlyTheSoloTicket )
{
    PartyQueueWorld  party( 2 );
    MatchQueueLogic& queue = party._world._server._queue;
    SW_REQUIRE_TRUE( party.joinAndWait( kBob )._result == MatchmakingResult::Ok );
    (void)party.makeParty( kAlice, kBob );
    SW_EXPECT_TRUE( party.joinAndWait( kAlice )._result == MatchmakingResult::AlreadyQueued );

    queue.removeSoloTicket( kBob );
    const vector<MatchQueueNotification> listCancelled = party._world._server.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 1 ), listCancelled.size() );
    SW_EXPECT_EQUAL( kBob, listCancelled[0]._recipientID );
    SW_EXPECT_TRUE( listCancelled[0]._assignment._result == MatchQueueResult::Cancelled );
    SW_EXPECT_EQUAL( 0, MatchQueueLogicTestAccess::getQueuedTicketCount( queue, "duel" ) );

    SW_EXPECT_TRUE( party.joinAndWait( kAlice )._result == MatchmakingResult::Ok );
    queue.removeSoloTicket( kBob );
    SW_EXPECT_TRUE( party._world._server.takeNotifications().empty() );
    SW_EXPECT_EQUAL( 1, queue.getLocalTicketCount() );
}

/** @brief [MatchQueueLogicTest] 티켓이 되기 전(파티 찾기 · 제한 확인)의 혼자 선 줄 서기도 파티에 들어가면 NotQueued 로 끝나고, 늦은 답이 티켓을 만들지 않는다. 파티의 줄 서기는 그대로 이어진다 */
SW_TEST_CASE( MatchQueueLogicTest, JoiningAPartyDropsOnlyThePendingSoloJoin )
{
    PartyQueueWorld  party( 2 );
    MatchQueueLogic& queue = party._world._server._queue;
    queue.joinQueue( kBob, "duel", "kr", kNow, 7 ); // 파티를 찾는 중이다
    queue.removeSoloTicket( kBob );
    SW_EXPECT_TRUE( party._world._server.takeCompletion()._result == MatchmakingResult::NotQueued );
    party.poll();

    FakeSanctionSource& sanction = party._world._server._matchSanction;
    sanction._bHold              = SW_TRUE;
    queue.joinQueue( kBob, "duel", "kr", kNow, 8 );
    party.poll(); // 제한 확인을 기다린다
    queue.removeSoloTicket( kBob );
    SW_EXPECT_TRUE( party._world._server.takeCompletion()._result == MatchmakingResult::NotQueued );
    SW_EXPECT_EQUAL( size_t( 1 ), sanction.answerHeld() );
    SW_EXPECT_EQUAL( 0, queue.getLocalTicketCount() );

    (void)party.makeParty( kAlice, kBob );
    queue.joinQueue( kAlice, "duel", "kr", kNow, 9 );
    party.poll();
    queue.removeSoloTicket( kBob );
    SW_EXPECT_EQUAL( size_t( 1 ), sanction.answerHeld() );
    party.poll();
    SW_EXPECT_TRUE( party._world._server.takeCompletion()._result == MatchmakingResult::Ok );
    SW_EXPECT_EQUAL( 1, queue.getLocalTicketCount() );
}

/** @brief [MatchQueueLogicTest] 파티원 하나가 매칭 제한이면 파티장의 줄 서기가 MatchBanned 이고 티켓이 없다 */
SW_TEST_CASE( MatchQueueLogicTest, BannedPartyMemberBlocksLeader )
{
    PartyQueueWorld party( 2 );
    (void)party.makeParty( kAlice, kBob );
    party._world._server._matchSanction._listBanned.push_back( kBob );

    SW_EXPECT_TRUE( party.joinAndWait( kAlice )._result == MatchmakingResult::MatchBanned );
    SW_EXPECT_EQUAL( 0, party._world._server._queue.getLocalTicketCount() );
}

/** @brief [MatchQueueLogicTest] 저장소 확인: 살아 있는 매칭 제한은 MatchBanned, 지난 것은 Ok, 저장소가 없으면 Unavailable(통과시키지 않는다) */
SW_TEST_CASE( MatchQueueLogicTest, StoreSanctionSourceReadsActiveBan )
{
    MemoryServiceDatabase database;
    MemoryServiceStore    store( &database );
    ServiceSanctionState  state;
    state._arrUntilByType[ServiceSanctionType::MatchBan] = kNow + Duration::fromMilliseconds( 100 );
    ServiceTransaction transaction;
    ServiceSanctionStore::stageWrite( transaction, kBob, state );
    SW_REQUIRE_TRUE( database.commit( transaction ) == ServiceStoreResult::Ok );

    MatchSanctionSink   sink;
    MatchSanctionSource source;
    const auto          onRead = SW_DELEGATE_METHOD( IMatchSanctionSource::ReadDelegate, &MatchSanctionSink::onRead, &sink );
    source.requestMatchBan( 1, vector<AccountID>{ kAlice }, kNow, onRead );
    SW_EXPECT_TRUE( sink._result.hasError( OnlineError::kUnavailable ) );

    source.linkStore( &store );
    source.requestMatchBan( 2, vector<AccountID>{ kAlice, kBob }, kNow, onRead );
    while ( store.pollCompletions() > 0 )
    {
    }
    SW_EXPECT_EQUAL( uint64( 2 ), sink._checkTag );
    SW_EXPECT_TRUE( sink._result == MatchmakingResult::MatchBanned );
    source.requestMatchBan( 3, vector<AccountID>{ kBob }, kNow + Duration::fromMilliseconds( 100 ), onRead );
    while ( store.pollCompletions() > 0 )
    {
    }
    SW_EXPECT_TRUE( sink._result == MatchmakingResult::Ok );
    source.shutdown();
}

/** @brief [MatchQueueLogicTest] 줄 선 바로 뒤(파티 기록에 쓰는 동안) 빠져도 기록에 없는 티켓이 남지 않아 다시 설 수 있다(결함: 지우기가 쓰기보다 먼저 읽어 아무것도 하지 않았고, 뒤에 닿은 쓰기가 파티를 "줄 섬" 에 가뒀다) */
SW_TEST_CASE( MatchQueueLogicTest, LeavingWhileThePartyTicketIsWrittenLeavesNoTicket )
{
    PartyQueueWorld party( 2 );
    (void)party.makeParty( kAlice, kBob );
    MatchQueueLogic& queue = party._world._server._queue;
    queue.joinQueue( kAlice, "duel", "kr", kNow, 7 );
    (void)party._world._server._router.poll(); // 계정 → 파티
    (void)party._world._server._router.poll(); // 파티를 읽었다 — 기록에 티켓을 쓰는 중이다
    queue.leaveQueue( kAlice, 8 );
    party.poll();
    vector<MatchQueueCompletion> listCompletion;
    queue.takeCompletions( listCompletion );
    SW_REQUIRE_EQUAL( size_t( 2 ), listCompletion.size() );
    SW_EXPECT_EQUAL( uint64( 8 ), listCompletion[1]._requestTag );
    SW_EXPECT_TRUE( listCompletion[1]._result == MatchmakingResult::Ok );
    SW_EXPECT_EQUAL( 0, queue.getLocalTicketCount() );
    SW_EXPECT_EQUAL( 0, MatchQueueLogicTestAccess::getQueuedTicketCount( queue, "duel" ) );

    SW_EXPECT_TRUE( party.joinAndWait( kAlice )._result == MatchmakingResult::Ok );
}

/** @brief [MatchQueueLogicTest] 파티를 찾은 뒤 멤버가 떠났으면 옛 명단의 티켓이 서지 않는다(kBusy) — 떠난 사람이 경기에 묶이지 않는다. 다시 서면 남은 사람의 티켓이다 */
SW_TEST_CASE( MatchQueueLogicTest, MemberLeavingAfterTheLookupIsNotQueued )
{
    PartyQueueWorld party( 2 );
    (void)party.makeParty( kAlice, kBob );
    MatchQueueLogic& queue = party._world._server._queue;
    queue.joinQueue( kAlice, "duel", "kr", kNow, 7 );
    party._party.leaveParty( kBob, 9 ); // 두 길이 함께 돈다 — 떠나기가 찾기 뒤 · 쓰기 앞에 닿는다
    party.poll();
    SW_EXPECT_TRUE( party._world._server.takeCompletion()._result.hasError( OnlineError::kBusy ) );
    SW_EXPECT_EQUAL( 0, queue.getLocalTicketCount() );

    SW_EXPECT_TRUE( party.joinAndWait( kAlice )._result == MatchmakingResult::Ok );
    queue.leaveQueue( kAlice, 8 );
    const vector<MatchQueueNotification> listCancelled = party._world._server.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 1 ), listCancelled.size() );
    SW_EXPECT_EQUAL( kAlice, listCancelled[0]._recipientID );
}

/** @brief [MatchQueueLogicTest] 파티 인원이 팀 인원을 넘으면 PartyTooLarge 이고 티켓이 없다 */
SW_TEST_CASE( MatchQueueLogicTest, PartyLargerThanTeamIsRefused )
{
    PartyQueueWorld party( 1 );
    (void)party.makeParty( kAlice, kBob );
    SW_EXPECT_TRUE( party.joinAndWait( kAlice )._result == MatchmakingResult::PartyTooLarge );
    SW_EXPECT_EQUAL( 0, party._world._server._queue.getLocalTicketCount() );
}

/** @brief [MatchQueueLogicTest] 파티를 찾는 동안 떠나거나 빠지면 티켓이 생기지 않는다 — 없는 사람이 경기에 묶이지 않는다. 줄 서기 요청은 NotQueued 로 끝난다 */
SW_TEST_CASE( MatchQueueLogicTest, LeavingDuringPartyLookupLeavesNoTicket )
{
    PartyQueueWorld  party( 1 );
    MatchQueueLogic& queue = party._world._server._queue;

    queue.joinQueue( kAlice, "duel", "kr", kNow, 7 );
    queue.removeAccount( kAlice ); // 파티 답이 오기 전
    SW_EXPECT_TRUE( party._world._server.takeCompletion()._result == MatchmakingResult::NotQueued );
    party.poll();
    SW_EXPECT_EQUAL( 0, queue.getLocalTicketCount() );

    queue.joinQueue( kBob, "duel", "kr", kNow, 7 );
    queue.leaveQueue( kBob, 8 );
    vector<MatchQueueCompletion> listCompletion;
    queue.takeCompletions( listCompletion );
    SW_REQUIRE_EQUAL( size_t( 2 ), listCompletion.size() );
    SW_EXPECT_TRUE( listCompletion[0]._result == MatchmakingResult::NotQueued );
    SW_EXPECT_EQUAL( uint64( 7 ), listCompletion[0]._requestTag );
    SW_EXPECT_TRUE( listCompletion[1]._result == MatchmakingResult::Ok );
    SW_EXPECT_EQUAL( uint64( 8 ), listCompletion[1]._requestTag );
    party.poll();
    SW_EXPECT_EQUAL( 0, queue.getLocalTicketCount() );

    queue.joinQueue( kCarol, "duel", "kr", kNow, 7 ); // 평소의 길은 그대로다
    party.poll();
    SW_EXPECT_TRUE( party._world._server.takeCompletion()._result == MatchmakingResult::Ok );
    SW_EXPECT_EQUAL( 1, queue.getLocalTicketCount() );
}

/** @brief [MatchQueueLogicTest] 티켓을 낸 서버가 죽어도 파티가 "줄 섬" 에 갇히지 않는다(감사 O-7): A 에서 파티 티켓 → A 가 멎음 → B 로 붙은 파티장이 빠지면 파티 기록의 티켓을 풀고 다시 설 수 있다 */
SW_TEST_CASE( MatchQueueLogicTest, LeaveReleasesTicketOfDeadServer )
{
    PartyPairWorld world;
    world.makePartyOnA( kAlice, kBob );
    world._pair._serverA._queue.joinQueue( kAlice, "duel", "kr", kNow, 7 );
    world._pair._serverA.poll( kNow );
    const MatchQueueCompletion joined = world._pair._serverA.takeCompletion();
    SW_REQUIRE_TRUE( joined._result == MatchmakingResult::Ok );
    SW_EXPECT_EQUAL( kServerA, joined._ticketID >> 32 );

    // 여기서 A 가 멎는다 — 이 뒤로 A 는 돌지 않으며 티켓의 결과 · 시한 · 파티 기록 정리가 오지 않는다
    MatchQueueLogic& queueB = world._pair._serverB._queue;
    queueB.leaveQueue( kAlice, 8 );
    world._pair._serverB.poll( kNow );
    const MatchQueueCompletion left = world._pair._serverB.takeCompletion();
    SW_EXPECT_TRUE( left._result == MatchmakingResult::Ok );
    SW_EXPECT_EQUAL( joined._ticketID, left._ticketID );

    queueB.joinQueue( kAlice, "duel", "kr", kNow + Duration::fromMilliseconds( 1 ), 9 );
    world._pair._serverB.poll( kNow + Duration::fromMilliseconds( 1 ) );
    const MatchQueueCompletion joinedAgain = world._pair._serverB.takeCompletion();
    SW_EXPECT_TRUE( joinedAgain._result == MatchmakingResult::Ok );
    SW_EXPECT_EQUAL( kServerB, joinedAgain._ticketID >> 32 );
    SW_EXPECT_EQUAL( 1, queueB.getLocalTicketCount() );

    queueB.leaveQueue( kCarol, 10 ); // 파티도 티켓도 없는 계정은 그대로 NotQueued 다
    world._pair._serverB.poll( kNow + Duration::fromMilliseconds( 1 ) );
    SW_EXPECT_TRUE( world._pair._serverB.takeCompletion()._result == MatchmakingResult::NotQueued );
}

/**
 * @brief [MatchQueueLogicTest] 낸 서버가 파티 기록에 잡은 티켓을 아직 대기열에 넣지 않았을 때 다른 서버의 빠지기가 닿아도 티켓이 남지 않는다
 * @details 결함: 취소가 권한 서버에만 가 "없는 표" 로 사라지고, 낸 서버(B, 권한 아님)가 뒤늦게 넣은 티켓에 떠난 사람이 묶였다. 낸 서버에 취소와 잡기의 답 중 무엇이 먼저 닿아도 같다.
 */
SW_TEST_CASE( MatchQueueLogicTest, CancelFromAnotherServerReachesAReservedTicket )
{
    for ( const bool bCancelFirst : { true, false } )
    {
        PartyPairWorld world;
        world.makePartyOnA( kAlice, kBob );
        QueueServer& serverA = world._pair._serverA;
        QueueServer& serverB = world._pair._serverB;
        serverB._queue.joinQueue( kAlice, "duel", "kr", kNow, 7 );
        for ( int32 step = 0; step < 3; ++step ) // 계정의 파티 → 파티 기록 → 잡기(읽고 비교해 쓰기). 쓰기의 답은 아직 받지 않았다
        {
            (void)serverB._router.poll();
        }
        SW_EXPECT_EQUAL( 0, serverB._queue.getLocalTicketCount() );

        serverA._queue.leaveQueue( kAlice, 8 );
        serverA.poll( kNow );
        const MatchQueueCompletion left = serverA.takeCompletion();
        SW_EXPECT_TRUE( left._result == MatchmakingResult::Ok );
        SW_REQUIRE_EQUAL( kServerB, left._ticketID >> 32 ); // 기록에 잡힌 B 의 티켓이다

        if ( bCancelFirst )
        {
            vector<ServerBusMessage> listMessage;
            (void)serverB._transport->pollMessages( listMessage );
            for ( const ServerBusMessage& message : listMessage )
            {
                serverB._queue.handleBusMessage( *serverB._bus, message, kNow );
            }
            SW_EXPECT_TRUE( serverB.takeCompletion()._result == MatchmakingResult::NotQueued );
        }
        world._pair.updateBoth( kNow );
        SW_EXPECT_EQUAL( 0, MatchQueueLogicTestAccess::getQueuedTicketCount( serverA._queue, "duel" ) );
        SW_EXPECT_EQUAL( 0, serverB._queue.getLocalTicketCount() );

        vector<MatchQueueCompletion> listCompletion;
        serverB._queue.takeCompletions( listCompletion );
        serverB._queue.joinQueue( kAlice, "duel", "kr", kNow + Duration::fromMilliseconds( 1 ), 9 );
        serverB.poll( kNow + Duration::fromMilliseconds( 1 ) );
        SW_EXPECT_TRUE( serverB.takeCompletion()._result == MatchmakingResult::Ok ); // 다시 설 수 있다
    }
}

/** @brief [MatchQueueLogicTest] 메모리에 통계가 없는 계정은 올려 달라고 한 뒤 기다렸다 줄을 선다 — 다른 서버의 파티원도 실력 모드에 설 수 있다. 끝나면 내려 달라고 한다 */
SW_TEST_CASE( MatchQueueLogicTest, MissingRatingIsLoadedBeforeQueueing )
{
    SoloWorld                     world;
    FakeStatSource                stats;
    MatchQueueLogic::Dependencies dependencies = world._server.makeDependencies();
    dependencies._pStatSource                  = &stats;
    SW_REQUIRE_TRUE( world._server._queue.initialize( dependencies, vector<MatchModeDef>{ MatchQueueTestUtil::makeMode( "duel", 1, "rating" ) } ) );
    MatchQueueLogic& queue = world._server._queue;

    queue.joinQueue( kAlice, "duel", "kr", kNow, 7 );
    SW_EXPECT_EQUAL( 1, stats._mapRetained[kAlice] );
    vector<MatchQueueCompletion> listCompletion;
    queue.takeCompletions( listCompletion );
    SW_EXPECT_TRUE( listCompletion.empty() ); // 기다린다
    queue.joinQueue( kAlice, "duel", "kr", kNow, 8 );
    SW_EXPECT_TRUE( world._server.takeCompletion()._result == MatchmakingResult::AlreadyQueued );

    world._server.update( kNow + Duration::fromMilliseconds( 1 ) );
    queue.takeCompletions( listCompletion );
    SW_EXPECT_TRUE( listCompletion.empty() ); // 아직 읽지 못했다

    stats._mapStat[kAlice] = 1600;
    world._server.update( kNow + Duration::fromMilliseconds( 2 ) );
    const MatchQueueCompletion joined = world._server.takeCompletion();
    SW_EXPECT_TRUE( joined._result == MatchmakingResult::Ok );
    SW_EXPECT_EQUAL( uint64( 7 ), joined._requestTag );
    SW_EXPECT_EQUAL( 1, MatchQueueLogicTestAccess::getQueuedTicketCount( queue, "duel" ) );
    SW_EXPECT_EQUAL( 0, stats._mapRetained[kAlice] );
}

/** @brief [MatchQueueLogicTest] 시한까지 통계를 읽지 못하면 RatingUnavailable 이고 티켓이 없다. 기다리는 동안 떠나면 NotQueued 로 끝나고 내려 달라고 한다 */
SW_TEST_CASE( MatchQueueLogicTest, RatingWaitGivesUpOrIsDropped )
{
    SoloWorld                     world;
    FakeStatSource                stats;
    MatchQueueLogic::Dependencies dependencies = world._server.makeDependencies();
    dependencies._pStatSource                  = &stats;
    SW_REQUIRE_TRUE( world._server._queue.initialize( dependencies, vector<MatchModeDef>{ MatchQueueTestUtil::makeMode( "duel", 1, "rating" ) } ) );
    MatchQueueLogic& queue = world._server._queue;

    queue.joinQueue( kAlice, "duel", "kr", kNow, 7 );
    world._server.update( kNow + test::MatchmakingTestPolicy::makeQueue()._ratingWait );
    SW_EXPECT_TRUE( world._server.takeCompletion()._result == MatchmakingResult::RatingUnavailable );
    SW_EXPECT_EQUAL( 0, queue.getLocalTicketCount() );
    SW_EXPECT_EQUAL( 0, stats._mapRetained[kAlice] );

    queue.joinQueue( kBob, "duel", "kr", kNow, 7 );
    SW_EXPECT_EQUAL( 1, stats._mapRetained[kBob] );
    queue.removeAccount( kBob );
    SW_EXPECT_TRUE( world._server.takeCompletion()._result == MatchmakingResult::NotQueued );
    SW_EXPECT_EQUAL( 0, stats._mapRetained[kBob] );
    stats._mapStat[kBob] = 1500;
    world._server.update( kNow + Duration::fromMilliseconds( 1 ) );
    SW_EXPECT_EQUAL( 0, queue.getLocalTicketCount() ); // 떠난 사람의 티켓이 생기지 않는다
}

/** @brief [MatchQueueLogicTest] 버스로 먼저 받은 명단의 자리를 꺼낸 뒤 같은 명단의 기록을 읽어도 자리가 되살아나지 않는다(결함: 두 번 나간 사람의 자리를 두 번 채웠다) */
SW_TEST_CASE( MatchQueueLogicTest, SeatTakenFromTheBusStaysTakenAfterTheRecord )
{
    PairWorld world;
    world.start( vector<MatchModeDef>{ MatchQueueTestUtil::makeMode() } );
    LocalServerBus gameBus( &world._broker, kGameID );
    gameBus.subscribe( MatchQueueLogic::makeAssignTopic( kGameID ) );
    MetricRegistry    gameMetrics;
    ServerBusReadLog  gameReadLog( gameMetrics );
    const ServerBus   gameFront( gameBus, gameReadLog );
    MatchServerRoster agent;
    agent.initialize( kGameID, 100, test::MatchmakingTestPolicy::makeAgent() );
    agent.startReading( &world._serverA._router );
    ServerDescriptor descriptor;
    descriptor._serverID  = kGameID;
    descriptor._type      = "game";
    descriptor._region    = "kr";
    descriptor._address   = "10.0.0.9";
    descriptor._port      = 7000;
    descriptor._portCount = 1;
    MatchBackfillSink sender;
    sender.initialize( &world._serverA._queue, &agent, descriptor );

    SW_EXPECT_TRUE( world._serverA.join( kAlice )._result == MatchmakingResult::Ok );
    SW_EXPECT_TRUE( world._serverA.join( kBob )._result == MatchmakingResult::Ok );
    world.updateBoth( kNow + Duration::fromMilliseconds( 1 ) );
    vector<ServerBusMessage> listMessage;
    SW_REQUIRE_EQUAL( 1, gameBus.pollMessages( listMessage ) );
    SW_REQUIRE_TRUE( agent.handleAssign( gameFront, listMessage[0], kNow + Duration::fromMilliseconds( 1 ) ) );
    SW_EXPECT_TRUE( sender.submitPlayerLeft( kAlice, kNow + Duration::fromMilliseconds( 2 ) ) == MatchmakingResult::Ok );

    agent.update( kNow + Duration::fromMilliseconds( 2 ) ); // 이제 기록을 읽는다
    world._serverA.poll( kNow + Duration::fromMilliseconds( 2 ) );
    SW_EXPECT_TRUE( sender.submitPlayerLeft( kAlice, kNow + Duration::fromMilliseconds( 3 ) ) == MatchmakingResult::NotQueued );
    agent.shutdown();
}

/** @brief [MatchQueueLogicTest] 두 경기에 잇따라 배정된 계정의 자리는 새 경기의 것이다(결함: 목록은 새 기록부터 나오므로 뒤에 읽은 옛 기록이 새 자리를 덮었다) */
SW_TEST_CASE( MatchQueueLogicTest, OlderRosterDoesNotReplaceTheNewerSeat )
{
    SoloWorld world;
    world.startWithGameServer( vector<MatchModeDef>{ MatchQueueTestUtil::makeMode() } );
    MatchServerRoster agent;
    agent.initialize( kGameID, 100, test::MatchmakingTestPolicy::makeAgent() );
    agent.startReading( &world._server._router );

    SW_EXPECT_TRUE( world._server.join( kAlice )._result == MatchmakingResult::Ok );
    SW_EXPECT_TRUE( world._server.join( kBob )._result == MatchmakingResult::Ok );
    world._server.update( kNow + Duration::fromMilliseconds( 1 ) );
    const vector<MatchQueueNotification> listOlder = world._server.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 2 ), listOlder.size() );
    SW_EXPECT_TRUE( world._server.join( kAlice, kNow + Duration::fromMilliseconds( 10 ) )._result == MatchmakingResult::Ok );
    SW_EXPECT_TRUE( world._server.join( kCarol, kNow + Duration::fromMilliseconds( 10 ) )._result == MatchmakingResult::Ok );
    world._server.update( kNow + Duration::fromMilliseconds( 10 ) );
    const vector<MatchQueueNotification> listNewer = world._server.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 2 ), listNewer.size() );

    agent.update( kNow + Duration::fromMilliseconds( 11 ) ); // 두 기록을 한 번에 읽는다
    world._server.poll( kNow + Duration::fromMilliseconds( 11 ) );
    MatchServerRoster::PlayerSlot aliceSeat;
    SW_REQUIRE_TRUE( agent.takeSeat( kAlice, aliceSeat ) );
    SW_EXPECT_EQUAL( listNewer[0]._assignment._matchID, aliceSeat._matchID );
    MatchServerRoster::PlayerSlot bobSeat;
    SW_REQUIRE_TRUE( agent.takeSeat( kBob, bobSeat ) ); // 옛 경기에만 있는 계정은 그 자리 그대로다
    SW_EXPECT_EQUAL( listOlder[0]._assignment._matchID, bobSeat._matchID );
    agent.shutdown();
}

/** @brief [MatchQueueLogicTest] 나간 사람의 자리: 게임 서버는 계정만 넘기고 경기 · 모드 · 팀은 읽은 명단에서 찾는다. 같은 사람은 한 번만, 명단에 없는 계정은 NotQueued, 채운 사람은 그 경기의 그 팀으로 Found */
SW_TEST_CASE( MatchQueueLogicTest, LeftPlayerSeatIsBackfilledOnce )
{
    SoloWorld world;
    world.startWithGameServer( vector<MatchModeDef>{ MatchQueueTestUtil::makeMode() } );
    MatchServerRoster agent;
    agent.initialize( kGameID, 100, test::MatchmakingTestPolicy::makeAgent() );
    agent.startReading( &world._server._router );
    ServerDescriptor descriptor;
    descriptor._serverID  = kGameID;
    descriptor._type      = "game";
    descriptor._region    = "kr";
    descriptor._address   = "10.0.0.9";
    descriptor._port      = 7000;
    descriptor._portCount = 1;
    MatchBackfillSink sender;
    sender.initialize( &world._server._queue, &agent, descriptor );

    SW_EXPECT_TRUE( world._server.join( kAlice )._result == MatchmakingResult::Ok );
    SW_EXPECT_TRUE( world._server.join( kBob )._result == MatchmakingResult::Ok );
    world._server.update( kNow + Duration::fromMilliseconds( 1 ) );
    const vector<MatchQueueNotification> listFound = world._server.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 2 ), listFound.size() );
    const MatchAssignment& aliceFound = listFound[0]._recipientID == kAlice ? listFound[0]._assignment : listFound[1]._assignment;
    agent.update( kNow + Duration::fromMilliseconds( 1 ) ); // 명단 기록을 읽는다
    world._server.poll( kNow + Duration::fromMilliseconds( 1 ) );
    SW_REQUIRE_TRUE( agent.isAccepted( kAlice ) );

    SW_EXPECT_TRUE( sender.submitPlayerLeft( kCarol, kNow + Duration::fromMilliseconds( 2 ) ) == MatchmakingResult::NotQueued ); // 명단에 없다
    SW_EXPECT_TRUE( sender.submitPlayerLeft( kAlice, kNow + Duration::fromMilliseconds( 2 ) ) == MatchmakingResult::Ok );
    SW_EXPECT_TRUE( sender.submitPlayerLeft( kAlice, kNow + Duration::fromMilliseconds( 2 ) ) == MatchmakingResult::NotQueued ); // 자리 하나는 한 번만

    SW_EXPECT_TRUE( world._server.join( kCarol, kNow + Duration::fromMilliseconds( 3 ) )._result == MatchmakingResult::Ok );
    world._server.update( kNow + Duration::fromMilliseconds( 3 ) );
    const vector<MatchQueueNotification> listFilled = world._server.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 1 ), listFilled.size() );
    SW_EXPECT_EQUAL( kCarol, listFilled[0]._recipientID );
    SW_EXPECT_TRUE( listFilled[0]._assignment._result == MatchQueueResult::Found );
    SW_EXPECT_EQUAL( aliceFound._matchID, listFilled[0]._assignment._matchID );
    SW_EXPECT_EQUAL( aliceFound._team, listFilled[0]._assignment._team );
    agent.shutdown();
}

/** @brief [MatchQueueLogicTest] 게임 서버의 방장 판정: 로비 경기의 명단은 방장을 싣고, 방장은 자기 경기의 사람에게만 방장이다. 방장이 자리를 내놓으면 방장이 아니다 */
SW_TEST_CASE( MatchQueueLogicTest, LobbyOwnerIsOwnerOnlyInItsOwnMatch )
{
    SoloWorld world;
    world.startWithGameServer( vector<MatchModeDef>{ MatchQueueTestUtil::makeMode() } );
    MatchServerRoster agent;
    agent.initialize( kGameID, 100, test::MatchmakingTestPolicy::makeAgent() );
    agent.startReading( &world._server._router );
    ServerDescriptor descriptor;
    descriptor._serverID  = kGameID;
    descriptor._type      = "game";
    descriptor._region    = "kr";
    descriptor._address   = "10.0.0.9";
    descriptor._port      = 7000;
    descriptor._portCount = 1;
    MatchBackfillSink sender;
    sender.initialize( &world._server._queue, &agent, descriptor );

    LobbySnapshot first;
    first._modeID     = MatchQueueTestUtil::makeMode()._modeID;
    first._lobbyID    = 1;
    first._listMember = {
        LobbyMember{kAlice, 0},
        LobbyMember{  kBob, 1}
    };
    LobbySnapshot second = first;
    second._lobbyID      = 2;
    second._listMember   = {
        LobbyMember{kCarol, 0},
        LobbyMember{ kDave, 1}
    };
    world._server._queue.placeLobby( first, kNow );
    world._server._queue.placeLobby( second, kNow );
    world._server.update( kNow );
    agent.update( kNow + Duration::fromMilliseconds( 1 ) ); // 명단 기록을 읽는다
    world._server.poll( kNow + Duration::fromMilliseconds( 1 ) );

    SW_EXPECT_TRUE( sender.isMatchOwner( kAlice, kBob ) );
    SW_EXPECT_FALSE( sender.isMatchOwner( kBob, kAlice ) );
    SW_EXPECT_FALSE( sender.isMatchOwner( kAlice, kDave ) ); // 다른 경기의 사람
    SW_EXPECT_TRUE( sender.isMatchOwner( kCarol, kDave ) );
    MatchServerRoster::PlayerSlot seat;
    SW_REQUIRE_TRUE( agent.takeSeat( kAlice, seat ) );
    SW_EXPECT_FALSE( sender.isMatchOwner( kAlice, kBob ) );
    agent.shutdown();
}

/** @brief [MatchQueueLogicTest] 자리가 하나인 서버에는 한 사람만 배정한다 — 앞사람이 예약 · 접속해 있는 동안 다음 경기는 기다리고, 나가 자리가 비면 간다(결함: 둘째 사람이 몸 없이 같은 서버에 배정됐다) */
SW_TEST_CASE( MatchQueueLogicTest, SingleSeatServerTakesOneMatchAtATime )
{
    SoloWorld    world;
    MatchModeDef solo = MatchQueueTestUtil::makeMode( "solo" );
    solo._teamCount   = 1;
    world._server.start( vector<MatchModeDef>{ solo } );
    world._game.start( world._server._router, kNow, "kr", kGameID, 1 );
    world._server.poll( kNow );
    world._server.update( kNow );
    world._server.update( kNow );

    SW_EXPECT_TRUE( world._server.join( kAlice, kNow, "solo" )._result == MatchmakingResult::Ok );
    world._server.update( kNow + Duration::fromMilliseconds( 1 ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), world._server.takeNotifications().size() );

    // 앞사람이 들어왔다 — 부하가 자리를 채운다(예약은 확정되어 빠진다).
    world._game._registration.setLoad( 1 );
    world._game._registration.confirmSeats( 1 );
    world._game._registration.update( kNow + Duration::fromMilliseconds( 2 ) );
    SW_EXPECT_TRUE( world._server.join( kBob, kNow + Duration::fromMilliseconds( 3 ), "solo" )._result == MatchmakingResult::Ok );
    for ( UnixMilliseconds now = kNow + Duration::fromMilliseconds( 3000 ); now <= kNow + Duration::fromMilliseconds( 9000 ); now += Duration::fromMilliseconds( 3000 ) )
    {
        world._game._registration.update( now );
        world._server.update( now );
        SW_EXPECT_TRUE( world._server.takeNotifications().empty() );
    }

    // 앞사람이 나갔다 — 기다리던 사람이 그 서버로 간다.
    world._game._registration.setLoad( 0 );
    world._game._registration.update( kNow + Duration::fromMilliseconds( 9001 ) );
    world._server.poll( kNow + Duration::fromMilliseconds( 9001 ) );
    world._server.update( kNow + Duration::fromMilliseconds( 12000 ) ); // 새 목록을 읽는다
    world._server.update( kNow + Duration::fromMilliseconds( 12001 ) );
    const vector<MatchQueueNotification> listFound = world._server.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 1 ), listFound.size() );
    SW_EXPECT_EQUAL( kBob, listFound[0]._recipientID );
    SW_EXPECT_TRUE( listFound[0]._assignment._result == MatchQueueResult::Found );
    SW_EXPECT_EQUAL( kGameID, listFound[0]._assignment._serverID );
}

/** @brief [MatchQueueLogicTest] 나간 사람은 다시 받지 않고, 마지막 사람이 나간 경기는 백필하지 않는다. 명단이 정원을 넘으면 오래된 경기부터 받지 않는다 */
SW_TEST_CASE( MatchQueueLogicTest, AcceptedPlayersNeverExceedTheSeats )
{
    SoloWorld world;
    world.startWithGameServer( vector<MatchModeDef>{ MatchQueueTestUtil::makeMode() } );
    MatchServerRoster agent;
    agent.initialize( kGameID, 100, test::MatchmakingTestPolicy::makeAgent() );
    agent.startReading( &world._server._router );
    ServerDescriptor descriptor;
    descriptor._serverID  = kGameID;
    descriptor._type      = "game";
    descriptor._region    = "kr";
    descriptor._address   = "10.0.0.9";
    descriptor._port      = 7000;
    descriptor._portCount = 1;
    MatchBackfillSink sender;
    sender.initialize( &world._server._queue, &agent, descriptor );

    SW_EXPECT_TRUE( world._server.join( kAlice )._result == MatchmakingResult::Ok );
    SW_EXPECT_TRUE( world._server.join( kBob )._result == MatchmakingResult::Ok );
    world._server.update( kNow + Duration::fromMilliseconds( 1 ) );
    SW_EXPECT_TRUE( world._server.join( kCarol, kNow + Duration::fromMilliseconds( 2 ) )._result == MatchmakingResult::Ok );
    SW_EXPECT_TRUE( world._server.join( kDave, kNow + Duration::fromMilliseconds( 2 ) )._result == MatchmakingResult::Ok );
    world._server.update( kNow + Duration::fromMilliseconds( 2 ) );
    agent.update( kNow + Duration::fromMilliseconds( 3 ) );
    world._server.poll( kNow + Duration::fromMilliseconds( 3 ) );
    SW_EXPECT_EQUAL( 4, MatchServerRosterTestAccess::getExpectedCount( agent ) );

    // 맵이 두 사람만 받는다 — 앞 경기는 자리를 새 경기에 넘겼다. 정원은 디렉터리에 올릴 설명에도 실린다.
    sender.setPlayerCapacity( 2 );
    SW_EXPECT_EQUAL( 2, descriptor._capacity );
    SW_EXPECT_EQUAL( 2, MatchServerRosterTestAccess::getExpectedCount( agent ) );
    SW_EXPECT_FALSE( agent.isAccepted( kAlice ) );
    SW_EXPECT_TRUE( agent.isAccepted( kCarol ) );
    SW_EXPECT_TRUE( agent.isAccepted( kDave ) );

    SW_EXPECT_TRUE( sender.submitPlayerLeft( kCarol, kNow + Duration::fromMilliseconds( 4 ) ) == MatchmakingResult::Ok ); // 남은 사람이 있다 — 채운다
    SW_EXPECT_FALSE( agent.isAccepted( kCarol ) );                                                                        // 자리를 맡긴 사람은 되돌아오지 않는다
    SW_EXPECT_TRUE( agent.isAccepted( kDave ) );
    SW_EXPECT_TRUE( sender.submitPlayerLeft( kDave, kNow + Duration::fromMilliseconds( 5 ) ) == MatchmakingResult::NotQueued ); // 경기가 비었다
    SW_EXPECT_EQUAL( 0, MatchServerRosterTestAccess::getExpectedCount( agent ) );
    agent.shutdown();
}

/** @brief [MatchQueueLogicTest] 통계 대기 시한은 설정이 정한다 — 시한을 1 초로 줄이면 1 초에 포기하고, 연장 주기가 임대 수명 이상인 설정으로는 서지 않는다 */
SW_TEST_CASE( MatchQueueLogicTest, PolicyValuesComeFromSettings )
{
    {
        SoloWorld                     world;
        FakeStatSource                stats;
        MatchQueueLogic::Dependencies dependencies = world._server.makeDependencies();
        dependencies._pStatSource                  = &stats;
        dependencies._policy._ratingWait           = Duration::fromMilliseconds( 1000 );
        SW_REQUIRE_TRUE( world._server._queue.initialize( dependencies, vector<MatchModeDef>{ MatchQueueTestUtil::makeMode( "duel", 1, "rating" ) } ) );
        world._server._queue.joinQueue( kAlice, "duel", "kr", kNow, 7 );
        world._server.update( kNow + Duration::fromMilliseconds( 1000 ) );
        SW_EXPECT_TRUE( world._server.takeCompletion()._result == MatchmakingResult::RatingUnavailable ); // 기본 테스트 값(3 초)이었다면 아직 기다려 완료가 없다
    }
    SW_EXPECT_LOG( "MatchQueueLogic.MatchQueueLeaseTimes" );
    SoloWorld                     world;
    MatchQueueLogic::Dependencies dependencies = world._server.makeDependencies();
    dependencies._policy._leaseRenew           = dependencies._policy._leaseTTL;
    SW_EXPECT_FALSE( world._server._queue.initialize( dependencies, vector<MatchModeDef>{ MatchQueueTestUtil::makeMode( "duel", 1 ) } ) );
}

/** @brief [MatchQueueLogicTest] 운영 값(`_partyLobby` · `_queue` · `_agent`)을 적지 않은 키트 설정은 읽지 못한다 — 코드 기본값으로 조용히 서지 않는다 */
SW_TEST_CASE( MatchQueueLogicTest, KitConfigRequiresThePolicies )
{
    // 빠진 칸의 초기값(0)은 반사의 `Min` 밖이라 읽기 공통 끝도 칸마다 알린다 — 빠졌다는 오류와 함께 난다.
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_LOG( "Serialization.RequiredMissing" );
    OnlineServerKitEntry entry;
    entry._name     = "matchmaking";
    entry._settings = R"({ "_maxPartySize": 4, "_reconnectGrace": 60000, "_cancelConfirmWait": 3000 })";
    MatchmakingKitConfig kitConfig;
    SW_EXPECT_FALSE( entry.readSettings( kitConfig ) );
}

/** @brief [MatchQueueLogicTest] 서버를 기다리던 경기는 새로 읽은 서버 목록에 서버가 보이면 배정된다 — 목록이 그대로인 틱에는 다시 고르지 않는다 */
SW_TEST_CASE( MatchQueueLogicTest, WaitingMatchIsPlacedWhenAServerAppears )
{
    SoloWorld world;
    world._server.start( vector<MatchModeDef>{ MatchQueueTestUtil::makeMode() } );
    SW_EXPECT_TRUE( world._server.join( kAlice )._result == MatchmakingResult::Ok );
    SW_EXPECT_TRUE( world._server.join( kBob )._result == MatchmakingResult::Ok );
    world._server.update( kNow );
    world._server.update( kNow + Duration::fromMilliseconds( 16 ) );
    SW_EXPECT_TRUE( world._server.takeNotifications().empty() );

    world._game.start( world._server._router, kNow + Duration::fromMilliseconds( 20 ) );
    world._server.poll( kNow + Duration::fromMilliseconds( 20 ) );
    world._server.update( kNow + Duration::fromMilliseconds( 2001 ) ); // 목록을 다시 읽는다
    world._server.update( kNow + Duration::fromMilliseconds( 2017 ) );
    const vector<MatchQueueNotification> listFound = world._server.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 2 ), listFound.size() );
    SW_EXPECT_TRUE( listFound[0]._assignment._result == MatchQueueResult::Found );
}

/** @brief [MatchQueueLogicTest] 제한 확인을 기다리는 줄 서기가 여럿이어도 떠난 계정의 것만 끝나고, 늦게 온 답은 티켓을 만들지 않는다. 나머지는 그대로 기다린다 */
SW_TEST_CASE( MatchQueueLogicTest, PendingJoinsAreDroppedPerAccount )
{
    SoloWorld world;
    world._server.start( vector<MatchModeDef>{ MatchQueueTestUtil::makeMode() } );
    MatchQueueLogic& queue              = world._server._queue;
    world._server._matchSanction._bHold = SW_TRUE;
    queue.joinQueue( kAlice, "duel", "kr", kNow, 1 );
    queue.joinQueue( kBob, "duel", "kr", kNow, 2 );
    queue.joinQueue( kCarol, "duel", "kr", kNow, 3 );

    queue.removeAccount( kBob );
    const MatchQueueCompletion dropped = world._server.takeCompletion();
    SW_EXPECT_EQUAL( uint64( 2 ), dropped._requestTag );
    SW_EXPECT_TRUE( dropped._result == MatchmakingResult::NotQueued );
    queue.joinQueue( kAlice, "duel", "kr", kNow, 4 );
    SW_EXPECT_TRUE( world._server.takeCompletion()._result == MatchmakingResult::AlreadyQueued );
    world._server._matchSanction._bHold = SW_FALSE;
    queue.joinQueue( kBob, "duel", "kr", kNow, 5 ); // 끝난 계정은 바로 다시 선다
    SW_EXPECT_TRUE( world._server.takeCompletion()._result == MatchmakingResult::Ok );
    SW_EXPECT_EQUAL( 1, queue.getLocalTicketCount() );

    SW_EXPECT_EQUAL( size_t( 3 ), world._server._matchSanction.answerHeld() ); // 떠난 밥의 확인에도 늦은 답이 온다
    vector<MatchQueueCompletion> listCompletion;
    queue.takeCompletions( listCompletion );
    SW_REQUIRE_EQUAL( size_t( 2 ), listCompletion.size() );
    SW_EXPECT_EQUAL( uint64( 1 ), listCompletion[0]._requestTag );
    SW_EXPECT_EQUAL( uint64( 3 ), listCompletion[1]._requestTag );
    SW_EXPECT_EQUAL( 3, queue.getLocalTicketCount() ); // 앨리스 · 캐럴 것만 는다. 밥은 다시 선 티켓 하나다
}

/** @brief [MatchQueueLogicTest] 벽시계가 되돌아가도 권한 없는 빠지기가 그만큼 서지 않는다 — 되돌아간 시각에서 확인 대기만큼만 더 기다린다 */
SW_TEST_CASE( MatchQueueLogicTest, ClockSteppingBackEndsAWaitingLeave )
{
    PairWorld world;
    world.start( vector<MatchModeDef>{ MatchQueueTestUtil::makeMode() } );
    SW_EXPECT_TRUE( world._serverB.join( kBob )._result == MatchmakingResult::Ok );
    world._serverB._queue.leaveQueue( kBob, 8 );
    const UnixMilliseconds stepped = kNow - Duration::fromSeconds( 60 );
    world._serverB.update( stepped ); // 되돌아간 첫 틱이 먼 시한을 이 시각 + 확인 대기로 당긴다
    world._serverB.update( stepped + Duration::fromMilliseconds( 2999 ) );
    SW_EXPECT_EQUAL( 1, world._serverB._queue.getLocalTicketCount() );
    world._serverB.update( stepped + Duration::fromMilliseconds( 3000 ) );
    SW_EXPECT_EQUAL( 0, world._serverB._queue.getLocalTicketCount() );
    SW_EXPECT_TRUE( world._serverB.takeCompletion()._result == MatchmakingResult::Ok );
}

/** @brief [MatchQueueLogicTest] 벽시계가 되돌아가도 권한 서버는 임대를 이어 간다 — 서면 되돌린 시간만큼 갱신이 없어 다른 서버가 권한을 가져가고 줄 선 티켓이 사라진다 */
SW_TEST_CASE( MatchQueueLogicTest, ClockSteppingBackKeepsTheLease )
{
    PairWorld world;
    world.start( vector<MatchModeDef>{ MatchQueueTestUtil::makeMode() } );
    const Duration         leaseTTL = test::MatchmakingTestPolicy::makeQueue()._leaseTTL;
    const UnixMilliseconds stepped  = kNow - Duration::fromSeconds( 60 );
    world._cache._clock.advance( leaseTTL - Duration::fromMilliseconds( 1 ) );
    world._serverA.update( stepped );
    world._cache._clock.advance( Duration::fromMilliseconds( 2 ) ); // 처음 잡은 임대라면 끝났다
    world._serverB.update( kNow + leaseTTL );
    SW_EXPECT_TRUE( MatchQueueLogicTestAccess::isAuthority( world._serverA._queue, "duel" ) );
    SW_EXPECT_FALSE( MatchQueueLogicTestAccess::isAuthority( world._serverB._queue, "duel" ) );
}

SW_TEST_FILE_END()
