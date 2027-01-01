// PartyLobbyLogicTest — 파티 · 로비(메모리 캐시): 파티 만들기 · 초대 · 초대 한도(서버 전체 창, 캐시가 세지 못하면 거절) · 막힌 보낸 사람의 초대 · 수락 · 정원 · 떠나기 · 파티장 넘어감 · 내보내기 · 깨진 티켓, 로비 만들기 · 목록 · 참가 · 팀 나눔 · 준비 · 시작 · 다시 열기,
// 다른 로비로 옮기면 앞 로비에서 빠지는 것, 계정이 떠날 때. MatchmakingServiceTest — 서비스의 재접속 유예와 초대 한도 거절의 응답 몸. 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Engine/Diagnostics/Observability/MetricRegistry.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchmakingClient.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchmakingProtocol.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchmakingService.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchQueueLogic.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchSanctionSource.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/PartyLobbyLogic.h"
#include "Game/Framework/Runtime/Online/Cache/Server/CacheStoreRouter.h"
#include "Game/Framework/Runtime/Online/Cache/Server/MemoryCacheStore.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountBlockList.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchmakingTestPolicy.h"
#include "Unit/Game/Framework/Runtime/Online/Cache/Server/MemoryCacheFixture.h"
#include "Unit/Game/Framework/Runtime/Online/Identity/Server/FakeAccountBlockList.h"
#include "Unit/Game/Framework/Runtime/Online/Service/Server/OnlineCompletionTestUtil.h"
#include "Unit/Game/Framework/Runtime/Online/Service/Server/OnlineTestFixture.h"

SW_TEST_FILE_BEGIN( TestPartyLobbyLogic )

using namespace sw;

namespace
{
    constexpr AccountID        kAlice    = 11;
    constexpr AccountID        kBob      = 12;
    constexpr AccountID        kCarol    = 13;
    constexpr AccountID        kDave     = 14;
    constexpr AccountID        kStranger = 15; ///< 거절될 초대의 대상이다. 받은 초대 한도(창 하나에 2 번)를 수락할 계정과 나누지 않는다
    constexpr UnixMilliseconds kNow{ 1700000000000ll };
    const SharedWindowLimit    kInviteSentLimit     = test::MatchmakingTestPolicy::makePartyLobby().getInviteSentLimit();
    const SharedWindowLimit    kInviteReceivedLimit = test::MatchmakingTestPolicy::makePartyLobby().getInviteReceivedLimit();

    /** @brief 파티 찾기의 답을 받습니다. */
    struct PartyFoundSink
    {
        PartySnapshot            _party{};
        int32                    _count{ 0 };
        MatchmakingServiceResult _result{ MatchmakingResult::Ok };

        void onFound( uint64 /*tag*/, MatchmakingServiceResult result, const PartySnapshot& party )
        {
            ++_count;
            _result = result;
            _party  = party;
        }
    };

    /** @brief 앨리스와 밥이 접속한 서버의 매칭 서비스입니다(앨리스가 부른다). 선언 순서가 수명이다(서비스가 망보다 오래 산다). */
    struct MatchmakingWireFixture
    {
        PartyLobbyLogic         _partyLobby{};
        MatchSanctionSource     _sanction{};
        MatchQueueLogic         _queue{}; ///< `startQueue` 를 부른 테스트만 줄을 쓴다. 시작하지 않은 큐의 틱은 아무 일도 하지 않는다
        MatchmakingService      _service{};
        test::OnlineTestFixture _rig{ false };
        MatchmakingClient       _aliceClient{};
        MatchmakingClient       _bobClient{};

        explicit MatchmakingWireFixture( const PartyLobbySettings& policy )
        {
            _service.initialize( &_partyLobby, &_queue, nullptr, nullptr, Duration::zero(), _rig._server._metricRegistry );
            SW_EXPECT_TRUE( _rig._server._host.registerServerService( &_service ) );
            _rig._server.start();
            SW_EXPECT_TRUE( _partyLobby.initialize( &_rig._server._host.getCacheRouter(), &_rig._server._store, 1, policy, test::MatchmakingTestPolicy::kMaxPartySize ) ); // 호스트가 선 뒤에야 라우터가 돈다
            const int32 aliceIndex = _rig._clients.connect( _rig._server._port, { &_aliceClient } );
            const int32 bobIndex   = _rig._clients.connect( _rig._server._port, { &_bobClient } );
            _aliceClient.initialize( &_rig._clients.getClient( aliceIndex ) );
            _bobClient.initialize( &_rig._clients.getClient( bobIndex ) );
            update();
            _rig._clients.login( aliceIndex, kAlice );
            _rig._clients.login( bobIndex, kBob );
            update();
        }

        ~MatchmakingWireFixture()
        {
            _service.shutdown();
            _queue.shutdown();
            _sanction.shutdown();
            _partyLobby.shutdown();
        }

        /** @brief 2 대 2 모드 "duel" 하나로 줄을 엽니다. */
        void startQueue()
        {
            _sanction.linkStore( &_rig._server._store );
            MatchQueueLogic::Dependencies dependencies;
            dependencies._pRouter            = &_rig._server._host.getCacheRouter();
            dependencies._pMatchSanction     = &_sanction;
            dependencies._pPartyLobby        = &_partyLobby;
            dependencies._cancelConfirmWait  = Duration::fromSeconds( 3 );
            dependencies._seatReservationTTL = Duration::fromSeconds( 30 );
            dependencies._policy             = test::MatchmakingTestPolicy::makeQueue();
            MatchModeDef mode;
            mode._modeID         = "duel";
            mode._teamCount      = 2;
            mode._teamSize       = 2;
            mode._maxWait        = Duration::fromSeconds( 60 );
            mode._matchTimeLimit = Duration::fromSeconds( 600 );
            SW_EXPECT_TRUE( _queue.initialize( dependencies, vector<MatchModeDef>{ mode } ) );
        }

        void update() { test::OnlineTestUtil::updateAll( { &_rig._server }, _rig._clients, test::OnlineTestClock{ kNow } ); }

        template <typename TKey>
        OnlineResult<typename MatchmakingClient::MethodOf<TKey>::Reply> call( const typename MatchmakingClient::MethodOf<TKey>::Request& request )
        {
            using Result    = OnlineResult<typename MatchmakingClient::MethodOf<TKey>::Reply>;
            Result result   = {};
            bool   bReplied = false;
            (void)_aliceClient.call<TKey>( request, OnlineReplyDelegate<typename MatchmakingClient::MethodOf<TKey>::Reply>{ [&result, &bReplied]( const Result& reply )
            {
                result   = reply;
                bReplied = true;
            } } );
            for ( int32 round = 0; round < 8 && bReplied == false; ++round )
            {
                update(); // 창 셈과 기록 바꾸기마다 캐시 왕복이 든다
            }
            SW_EXPECT_TRUE( bReplied );
            return result;
        }
    };

    struct PartyFixture
    {
        test::MemoryCacheFixture  _cache;
        MemoryServiceDatabase _storeData;
        MemoryServiceStore    _store; ///< 차단 읽기를 맡기는 저장소다. 차단 목록(`setBlockList`)을 거는 테스트만 읽는다
        PartyLobbyLogic       _service;

        explicit PartyFixture( int32 maxPartySize = 3 )
            : _cache{}
            , _storeData{}
            , _store{ &_storeData }
            , _service{}
        {
            SW_EXPECT_TRUE( _service.initialize( &_cache._router, &_store, 1,test::MatchmakingTestPolicy::makePartyLobby(), maxPartySize ) );
        }

        ~PartyFixture()
        {
            _service.shutdown();
            _cache._router.shutdown();
        }

        void poll()
        {
            while ( _cache._router.poll() + _store.pollCompletions() > 0 )
            {
            }
        }

        /** @brief 쌓인 완료 중 태그가 @p tag 인 것을 꺼냅니다. 태그 0(내부 요청)은 버립니다. */
        PartyLobbyCompletion take( uint64 tag )
        {
            poll();
            vector<PartyLobbyCompletion> listCompletion;
            _service.takeCompletions( listCompletion );
            PartyLobbyCompletion found;
            int32                count = 0;
            for ( PartyLobbyCompletion& completion : listCompletion )
            {
                if ( completion._requestTag != tag )
                    continue;
                found = std::move( completion );
                ++count;
            }
            SW_EXPECT_EQUAL( 1, count );
            return found;
        }

        vector<PartyLobbyNotification> takeNotifications()
        {
            poll();
            return test::OnlineCompletionTestUtil::takeNotifications<PartyLobbyNotification>( _service );
        }

        uint64 makeParty( AccountID leaderID )
        {
            _service.createParty( leaderID, 1 );
            const PartyLobbyCompletion created = take( 1 );
            SW_EXPECT_TRUE( created._result == MatchmakingResult::Ok );
            return created._party._partyID;
        }

        MatchmakingServiceResult invite( AccountID leaderID, AccountID targetID )
        {
            _service.inviteToParty( leaderID, targetID, kNow, 2 );
            return take( 2 )._result;
        }

        MatchmakingServiceResult accept( AccountID accountID, uint64 partyID )
        {
            _service.acceptPartyInvite( accountID, partyID, 3 );
            return take( 3 )._result;
        }

        void addMember( uint64 partyID, AccountID leaderID, AccountID memberID )
        {
            SW_EXPECT_TRUE( invite( leaderID, memberID ) == MatchmakingResult::Ok );
            SW_EXPECT_TRUE( accept( memberID, partyID ) == MatchmakingResult::Ok );
        }

        PartyFoundSink find( AccountID accountID )
        {
            PartyFoundSink sink;
            _service.submitFindPartyOfAccount( accountID, 9, SW_DELEGATE_METHOD( PartyLobbyLogic::PartyFoundDelegate, &PartyFoundSink::onFound, &sink ) );
            poll();
            return sink;
        }

        uint64 makeLobby( AccountID ownerID, string_view modeID = "duel", int32 maxMemberCount = 4 )
        {
            LobbySnapshot request;
            request._name           = "Room";
            request._modeID         = string( modeID );
            request._maxMemberCount = maxMemberCount;
            _service.createLobby( ownerID, request, kNow, 4 );
            const PartyLobbyCompletion created = take( 4 );
            SW_EXPECT_TRUE( created._result == MatchmakingResult::Ok );
            return created._lobby._lobbyID;
        }

        PartyLobbyCompletion join( AccountID accountID, uint64 lobbyID )
        {
            _service.joinLobby( accountID, lobbyID, 5 );
            return take( 5 );
        }

        MatchmakingServiceResult ready( AccountID accountID, uint64 lobbyID, bool bReady = true )
        {
            _service.setLobbyReady( accountID, lobbyID, bReady, 6 );
            return take( 6 )._result;
        }

        MatchmakingServiceResult start( AccountID accountID, uint64 lobbyID )
        {
            _service.startLobby( accountID, lobbyID, 7 );
            return take( 7 )._result;
        }

        PartyLobbyCompletion kick( AccountID ownerID, uint64 lobbyID, AccountID targetID )
        {
            _service.kickFromLobby( ownerID, lobbyID, targetID, KickReason::Abuse, 12 );
            return take( 12 );
        }

        PartyLobbyCompletion voteKick( AccountID voterID, uint64 lobbyID, AccountID targetID )
        {
            _service.voteKickFromLobby( voterID, lobbyID, targetID, KickReason::Idle, 13 );
            return take( 13 );
        }

        vector<LobbySnapshot> list( string_view modeID = "duel" )
        {
            _service.listLobbies( modeID, 8 );
            return take( 8 )._listLobby;
        }
    };

    /** @brief 픽스처와 캐시 데이터를 나누는 둘째 서버입니다(서버 id 2). 캐시 연결은 제 것이고 데이터(초대 한도의 서버 전체 창)는 나눕니다. */
    struct SecondPartyServer
    {
        MemoryCacheStore _cache;
        CacheStoreRouter _router;
        PartyLobbyLogic  _service;

        explicit SecondPartyServer( PartyFixture& fixture )
            : _cache{ &fixture._cache._database }
            , _router{}
            , _service{}
        {
            _router.initialize( _cache );
            SW_EXPECT_TRUE( _service.initialize( &_router, nullptr, 2,test::MatchmakingTestPolicy::makePartyLobby(), 3 ) );
        }

        ~SecondPartyServer()
        {
            _service.shutdown();
            _router.shutdown();
        }

        MatchmakingServiceResult invite( AccountID leaderID, AccountID targetID )
        {
            _service.inviteToParty( leaderID, targetID, kNow, 2 );
            while ( _router.poll() > 0 )
            {
            }
            vector<PartyLobbyCompletion> listCompletion;
            _service.takeCompletions( listCompletion );
            MatchmakingServiceResult result = MatchmakingResult::Ok;
            int32                    count  = 0;
            for ( const PartyLobbyCompletion& completion : listCompletion )
            {
                if ( completion._requestTag != 2 )
                    continue;
                result = completion._result;
                ++count;
            }
            SW_EXPECT_EQUAL( 1, count );
            return result;
        }
    };
} // namespace

/** @brief [PartyLobbyLogicTest] 최대 인원이 범위 밖이면 시작하지 않는다 — 조용히 맞춰 돌지 않는다 */
SW_TEST_CASE( PartyLobbyLogicTest, RefusesBadMaxPartySize )
{
    SW_EXPECT_LOG( "PartyLobbyLogic.PartyLobbyLogicRefusedStartMax" );
    PartyFixture    fixture;
    PartyLobbyLogic service;
    SW_EXPECT_FALSE( service.initialize( &fixture._cache._router, nullptr, 2,test::MatchmakingTestPolicy::makePartyLobby(), PartyLobbyLimit::kMinPartySize - 1 ) );
    SW_EXPECT_FALSE( service.initialize( &fixture._cache._router, nullptr, 2,test::MatchmakingTestPolicy::makePartyLobby(), PartyLobbyLimit::kMaxPartySize + 1 ) );

    PartyFoundSink sink; // 시작하지 못한 서비스는 찾기에 Unavailable 로 답한다
    service.submitFindPartyOfAccount( kAlice, 9, SW_DELEGATE_METHOD( PartyLobbyLogic::PartyFoundDelegate, &PartyFoundSink::onFound, &sink ) );
    SW_EXPECT_EQUAL( 1, sink._count );
    SW_EXPECT_TRUE( sink._result.hasError( OnlineError::kUnavailable ) );
}

/** @brief [PartyLobbyLogicTest] 초대 폭주: 한 파티장이 한도를 넘게 보내거나 여러 계정이 한 사람에게 몰아 보내면 kRateLimited 다. 초대마다 캐시 키와 푸시가 생겨 막지 않으면 도배가 된다 */
SW_TEST_CASE( PartyLobbyLogicTest, InviteFloodIsRateLimited )
{
    PartyFixture fixture;
    (void)fixture.makeParty( kAlice );
    for ( int32 index = 0; index < kInviteSentLimit._limit; ++index )
    {
        SW_EXPECT_TRUE( fixture.invite( kAlice, 100 + static_cast<AccountID>( index ) ) == MatchmakingResult::Ok );
    }
    fixture._service.inviteToParty( kAlice, 200, kNow, 2 );
    const PartyLobbyCompletion rejected = fixture.take( 2 );
    SW_EXPECT_TRUE( rejected._result.hasError( OnlineError::kRateLimited ) );
    SW_EXPECT_TRUE( rejected._retryAfter == kInviteSentLimit._window ); // 서비스가 응답 몸에 싣는다. 없으면 클라이언트 재시도가 창이 열리기 전에 온다

    for ( int32 index = 0; index < kInviteReceivedLimit._limit; ++index )
    {
        SW_EXPECT_FALSE( fixture.invite( 300 + static_cast<AccountID>( index ), kDave ).hasError( OnlineError::kRateLimited ) ); // 파티가 없어 NotInParty 지만 한도는 쓴다
    }
    SW_EXPECT_TRUE( fixture.invite( kCarol, kDave ).hasError( OnlineError::kRateLimited ) );
}

/** @brief [PartyLobbyLogicTest] 초대 한도는 서버 전체에서 한 번 센다 — 한 서버에서 한도를 다 쓰면 다른 서버에서도 kRateLimited 다. 창이 지나면 다시 받는다 */
SW_TEST_CASE( PartyLobbyLogicTest, InviteLimitIsSharedAcrossServers )
{
    PartyFixture      fixture;
    SecondPartyServer second{ fixture };
    (void)fixture.makeParty( kAlice );
    for ( int32 index = 0; index < kInviteSentLimit._limit; ++index )
    {
        SW_EXPECT_TRUE( fixture.invite( kAlice, 100 + static_cast<AccountID>( index ) ) == MatchmakingResult::Ok );
    }
    SW_EXPECT_TRUE( second.invite( kAlice, 200 ).hasError( OnlineError::kRateLimited ) );

    for ( int32 index = 0; index < kInviteReceivedLimit._limit; ++index )
    {
        SW_EXPECT_FALSE( fixture.invite( 300 + static_cast<AccountID>( index ), kDave ).hasError( OnlineError::kRateLimited ) );
    }
    SW_EXPECT_TRUE( second.invite( kCarol, kDave ).hasError( OnlineError::kRateLimited ) );

    SW_EXPECT_TRUE( kInviteSentLimit._window >= kInviteReceivedLimit._window ); // 긴 창만큼 밀면 두 창이 다 지난다
    fixture._cache._clock.advance( kInviteSentLimit._window );
    SW_EXPECT_FALSE( second.invite( kAlice, 201 ).hasError( OnlineError::kRateLimited ) );
    SW_EXPECT_FALSE( second.invite( kCarol, kDave ).hasError( OnlineError::kRateLimited ) );
}

/** @brief [PartyLobbyLogicTest] 캐시가 내려가 서버 전체 창을 세지 못하면 초대를 받지 않는다(fail-closed). 한도를 넘는 수까지 모두 kUnavailable 이다 */
SW_TEST_CASE( PartyLobbyLogicTest, InvitesAreRefusedWhileCacheIsDown )
{
    PartyFixture fixture;
    fixture._cache._store.shutdown();
    for ( int32 index = 0; index <= kInviteSentLimit._limit; ++index )
    {
        SW_EXPECT_TRUE( fixture.invite( kAlice, 100 + static_cast<AccountID>( index ) ).hasError( OnlineError::kUnavailable ) );
    }
}

/**
 * @brief [PartyLobbyLogicTest] 받는 사람이 막은 보낸 사람의 초대는 Ok 로 답하되 초대 기록 · 알림을 만들지 않고 받는 창을 채우지 않는다 — 막힌 사람이 막은 사람의 초대를 막지 못한다.
 * @details 음성 대조: 막지 않은 보낸 사람(캐럴)은 같은 수로 받는 창을 채워 다음 초대가 kRateLimited 다. 변이: 차단 확인을 빼면 앨리스의 셋째 초대와 밥의 초대가 kRateLimited 로 진다.
 */
SW_TEST_CASE( PartyLobbyLogicTest, BlockedSenderDoesNotFillTheRecipientWindow )
{
    PartyFixture               fixture;
    test::FakeAccountBlockList blockList;
    blockList._listBlocked.push_back( { kDave, kAlice } ); // 데이브가 앨리스를 막았다. 방향이 있다
    fixture._service.setBlockList( &blockList );
    const uint64 alicePartyID = fixture.makeParty( kAlice );
    const uint64 bobPartyID   = fixture.makeParty( kBob );
    (void)fixture.takeNotifications();

    for ( int32 index = 0; index <= kInviteReceivedLimit._limit; ++index )
    {
        SW_EXPECT_TRUE( fixture.invite( kAlice, kDave ) == MatchmakingResult::Ok ); // 막히지 않은 초대와 같은 답이다
    }
    SW_EXPECT_TRUE( fixture.takeNotifications().empty() );
    SW_EXPECT_TRUE( fixture.accept( kDave, alicePartyID ) == MatchmakingResult::InviteMissing ); // 초대 기록도 없다

    SW_EXPECT_TRUE( fixture.invite( kBob, kDave ) == MatchmakingResult::Ok );
    const vector<PartyLobbyNotification> listInvite = fixture.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 1 ), listInvite.size() );
    SW_EXPECT_TRUE( listInvite[0]._listRecipientID == vector<AccountID>{ kDave } );
    SW_EXPECT_EQUAL( bobPartyID, listInvite[0]._invite._partyID );

    for ( int32 index = 0; index < kInviteReceivedLimit._limit; ++index )
    {
        SW_EXPECT_FALSE( fixture.invite( kCarol, kStranger ).hasError( OnlineError::kRateLimited ) ); // 파티가 없어 NotInParty 지만 받는 창은 쓴다
    }
    SW_EXPECT_TRUE( fixture.invite( kBob, kStranger ).hasError( OnlineError::kRateLimited ) );
}

/** @brief [PartyLobbyLogicTest] 내가 막은 상대를 초대해도 초대 기록 · 알림이 없다. 차단을 풀면 같은 초대가 간다 */
SW_TEST_CASE( PartyLobbyLogicTest, InviteToAnAccountIBlockedIsNotSent )
{
    PartyFixture               fixture;
    test::FakeAccountBlockList blockList;
    blockList._listBlocked.push_back( { kAlice, kDave } ); // 앨리스가 데이브를 막았다
    fixture._service.setBlockList( &blockList );
    const uint64 partyID = fixture.makeParty( kAlice );
    (void)fixture.takeNotifications();

    SW_EXPECT_TRUE( fixture.invite( kAlice, kDave ) == MatchmakingResult::Ok );
    SW_EXPECT_TRUE( fixture.takeNotifications().empty() );
    SW_EXPECT_TRUE( fixture.accept( kDave, partyID ) == MatchmakingResult::InviteMissing );

    blockList._listBlocked.clear();
    SW_EXPECT_TRUE( fixture.invite( kAlice, kDave ) == MatchmakingResult::Ok );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture.takeNotifications().size() );
}

/** @brief [PartyLobbyLogicTest] 차단을 읽지 못하면 초대를 kUnavailable 로 거절한다 — 막음을 없는 것으로 읽지 않는다. 다시 읽히면 같은 초대가 Ok 다 */
SW_TEST_CASE( PartyLobbyLogicTest, InviteIsRefusedWhenTheBlockListCannotBeRead )
{
    PartyFixture               fixture;
    test::FakeAccountBlockList blockList;
    fixture._service.setBlockList( &blockList );
    (void)fixture.makeParty( kAlice );
    (void)fixture.takeNotifications();

    blockList._bReadFails = true;
    SW_EXPECT_TRUE( fixture.invite( kAlice, kBob ).hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_TRUE( fixture.takeNotifications().empty() );

    blockList._bReadFails = false;
    SW_EXPECT_TRUE( fixture.invite( kAlice, kBob ) == MatchmakingResult::Ok );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture.takeNotifications().size() );
}

/** @brief [PartyLobbyLogicTest] 파티: 만들면 파티장이고 찾을 수 있다. 이미 파티가 있으면 AlreadyInParty, 파티가 없으면 NotInParty 다 */
SW_TEST_CASE( PartyLobbyLogicTest, CreateAndFindParty )
{
    PartyFixture fixture;
    const uint64 partyID = fixture.makeParty( kAlice );
    SW_EXPECT_EQUAL( uint64( 1 ), partyID >> 32 );
    const vector<PartyLobbyNotification> listNotification = fixture.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 1 ), listNotification.size() ); // 만든 사람도 받는다 — "내 파티" 의 원본이 알림이다
    SW_EXPECT_TRUE( listNotification[0]._listRecipientID == vector<AccountID>{ kAlice } );

    const PartyFoundSink found = fixture.find( kAlice );
    SW_EXPECT_EQUAL( 1, found._count );
    SW_EXPECT_TRUE( found._result == MatchmakingResult::Ok );
    SW_EXPECT_EQUAL( kAlice, found._party.getLeaderID() );
    SW_EXPECT_EQUAL( 3, found._party._maxMemberCount );

    fixture._service.createParty( kAlice, 1 );
    SW_EXPECT_TRUE( fixture.take( 1 )._result == MatchmakingResult::AlreadyInParty );
    SW_EXPECT_TRUE( fixture.find( kBob )._result == MatchmakingResult::NotInParty );
    fixture._service.leaveParty( kBob, 2 );
    SW_EXPECT_TRUE( fixture.take( 2 )._result == MatchmakingResult::NotInParty );
}

/** @brief [PartyLobbyLogicTest] 초대 · 수락: 파티장만 초대한다. 자신 · 0 · 멤버는 초대할 수 없고, 초대 없이 수락할 수 없으며, 정원이 차면 PartyFull 이고 인덱스가 남지 않는다 */
SW_TEST_CASE( PartyLobbyLogicTest, InviteAndAcceptRules )
{
    PartyFixture fixture;
    const uint64 partyID = fixture.makeParty( kAlice );

    SW_EXPECT_TRUE( fixture.invite( kAlice, kAlice ).hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.invite( kAlice, kInvalidAccountID ).hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.invite( kBob, kStranger ) == MatchmakingResult::NotInParty );
    SW_EXPECT_TRUE( fixture.accept( kBob, partyID ) == MatchmakingResult::InviteMissing );

    (void)fixture.takeNotifications();
    SW_EXPECT_TRUE( fixture.invite( kAlice, kBob ) == MatchmakingResult::Ok );
    const vector<PartyLobbyNotification> listInvite = fixture.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 1 ), listInvite.size() );
    SW_EXPECT_TRUE( listInvite[0]._listRecipientID == vector<AccountID>{ kBob } );
    SW_EXPECT_EQUAL( partyID, listInvite[0]._invite._partyID );
    SW_EXPECT_EQUAL( kAlice, listInvite[0]._invite._inviterID );

    SW_EXPECT_TRUE( fixture.accept( kBob, partyID ) == MatchmakingResult::Ok );
    SW_EXPECT_EQUAL( size_t( 2 ), fixture.find( kAlice )._party._listMemberID.size() );
    SW_EXPECT_TRUE( fixture.invite( kBob, kStranger ) == MatchmakingResult::NotPartyLeader );
    SW_EXPECT_TRUE( fixture.invite( kAlice, kBob ) == MatchmakingResult::AlreadyInParty );

    SW_EXPECT_TRUE( fixture.invite( kAlice, kCarol ) == MatchmakingResult::Ok );
    SW_EXPECT_TRUE( fixture.invite( kAlice, kDave ) == MatchmakingResult::Ok );
    SW_EXPECT_TRUE( fixture.accept( kCarol, partyID ) == MatchmakingResult::Ok ); // 셋이 차서
    SW_EXPECT_TRUE( fixture.accept( kDave, partyID ) == MatchmakingResult::PartyFull );
    SW_EXPECT_TRUE( fixture.invite( kAlice, kDave ) == MatchmakingResult::PartyFull );

    fixture.poll();
    SW_EXPECT_TRUE( fixture.find( kDave )._result == MatchmakingResult::NotInParty ); // 잡아 둔 인덱스를 되돌렸다
    const uint64 davePartyID = fixture.makeParty( kDave );                            // 다른 파티를 만들 수 있다
    SW_EXPECT_TRUE( davePartyID != partyID );
}

/** @brief [PartyLobbyLogicTest] 줄을 서 있는 파티에는 들어올 수 없다. 멤버가 떠나면 티켓이 깨졌다고 알린다 */
SW_TEST_CASE( PartyLobbyLogicTest, QueuedPartyLocksMembership )
{
    PartyFixture fixture;
    const uint64 partyID = fixture.makeParty( kAlice );
    fixture.addMember( partyID, kAlice, kBob );
    SW_EXPECT_TRUE( fixture.invite( kAlice, kCarol ) == MatchmakingResult::Ok );

    constexpr uint64 kTicket = 0x100000001ull;
    fixture._service.reservePartyTicket( partyID, kTicket, vector<AccountID>{ kAlice, kBob }, PartyLobbyLogic::PartyFoundDelegate{} );
    fixture.poll();
    SW_EXPECT_EQUAL( kTicket, fixture.find( kAlice )._party._queuedTicketID );
    SW_EXPECT_TRUE( fixture.accept( kCarol, partyID ) == MatchmakingResult::AlreadyQueued );
    fixture.poll();
    SW_EXPECT_TRUE( fixture.find( kCarol )._result == MatchmakingResult::NotInParty );

    fixture._service.leaveParty( kBob, 2 );
    SW_EXPECT_TRUE( fixture.take( 2 )._result == MatchmakingResult::Ok );
    vector<uint64> listBroken;
    fixture._service.pollBrokenTickets( listBroken );
    SW_REQUIRE_EQUAL( size_t( 1 ), listBroken.size() );
    SW_EXPECT_EQUAL( kTicket, listBroken[0] );
    SW_EXPECT_EQUAL( uint64( 0 ), fixture.find( kAlice )._party._queuedTicketID );
}

/** @brief [PartyLobbyLogicTest] 줄을 서면 파티 기록과 함께 계정 인덱스의 수명도 늘어난다 — 앞 수명이 지나도 멤버가 자기 파티를 찾고 떠날 수 있다(결함: 기록만 늘어 줄 선 파티에 갇혔다) */
SW_TEST_CASE( PartyLobbyLogicTest, QueueingExtendsTheAccountIndex )
{
    PartyFixture fixture;
    const uint64 partyID = fixture.makeParty( kAlice );
    fixture._cache._clock.advance( test::MatchmakingTestPolicy::makePartyLobby()._partyTTL - sw::Duration::fromMilliseconds( 1000 ) );
    fixture._service.reservePartyTicket( partyID, 0x100000001ull, vector<AccountID>{ kAlice }, PartyLobbyLogic::PartyFoundDelegate{} );
    fixture.poll();
    fixture._cache._clock.advance( sw::Duration::fromMilliseconds( 2000 ) );
    SW_EXPECT_TRUE( fixture.find( kAlice )._result == MatchmakingResult::Ok );
    fixture._service.leaveParty( kAlice, 2 );
    SW_EXPECT_TRUE( fixture.take( 2 )._result == MatchmakingResult::Ok );
}

/** @brief [PartyLobbyLogicTest] 떠나기: 파티장이 떠나면 다음 사람이 파티장이고, 떠난 사람은 멤버가 빈 알림을 받으며 다시 파티를 만들 수 있다. 마지막 사람이 떠나면 파티가 사라진다 */
SW_TEST_CASE( PartyLobbyLogicTest, LeaderLeavingPromotesNextMember )
{
    PartyFixture fixture;
    const uint64 partyID = fixture.makeParty( kAlice );
    fixture.addMember( partyID, kAlice, kBob );
    (void)fixture.takeNotifications();

    fixture._service.leaveParty( kAlice, 2 );
    const PartyLobbyCompletion left = fixture.take( 2 );
    SW_EXPECT_TRUE( left._result == MatchmakingResult::Ok );
    SW_EXPECT_EQUAL( kBob, left._party.getLeaderID() );

    const vector<PartyLobbyNotification> listNotification = fixture.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 2 ), listNotification.size() );
    SW_EXPECT_TRUE( listNotification[0]._listRecipientID == vector<AccountID>{ kBob } );
    SW_EXPECT_TRUE( listNotification[1]._listRecipientID == vector<AccountID>{ kAlice } );
    SW_EXPECT_TRUE( listNotification[1]._party._listMemberID.empty() );

    SW_EXPECT_TRUE( fixture.find( kAlice )._result == MatchmakingResult::NotInParty );
    SW_EXPECT_EQUAL( kBob, fixture.find( kBob )._party.getLeaderID() );

    fixture._service.leaveParty( kBob, 2 );
    SW_EXPECT_TRUE( fixture.take( 2 )._result == MatchmakingResult::Ok );
    SW_EXPECT_TRUE( fixture.find( kBob )._result == MatchmakingResult::NotInParty );
    SW_EXPECT_TRUE( fixture.accept( kAlice, partyID ) == MatchmakingResult::InviteMissing );
}

/** @brief [PartyLobbyLogicTest] 파티 변경 하나는 알림 하나다: 스냅샷을 한 번 담고 멤버를 받는 계정 목록에 넣는다(멤버마다 스냅샷을 복사하지 않는다) */
SW_TEST_CASE( PartyLobbyLogicTest, PartyChangeIsOneNotificationForAllMembers )
{
    PartyFixture fixture;
    const uint64 partyID = fixture.makeParty( kAlice );
    fixture.addMember( partyID, kAlice, kBob );
    SW_EXPECT_TRUE( fixture.invite( kAlice, kCarol ) == MatchmakingResult::Ok );
    (void)fixture.takeNotifications();

    SW_EXPECT_TRUE( fixture.accept( kCarol, partyID ) == MatchmakingResult::Ok );
    const vector<PartyLobbyNotification> listNotification = fixture.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 1 ), listNotification.size() );
    SW_EXPECT_TRUE( ( listNotification[0]._listRecipientID == vector<AccountID>{ kAlice, kBob, kCarol } ) );
    SW_EXPECT_EQUAL( size_t( 3 ), listNotification[0]._party._listMemberID.size() );
}

/** @brief [PartyLobbyLogicTest] 내보내기: 파티장만, 자신은 안 되고, 멤버가 아니면 NotInParty 다. 내보내진 사람의 인덱스가 지워진다 */
SW_TEST_CASE( PartyLobbyLogicTest, KickRules )
{
    PartyFixture fixture;
    const uint64 partyID = fixture.makeParty( kAlice );
    fixture.addMember( partyID, kAlice, kBob );

    fixture._service.kickFromParty( kBob, kAlice, 2 );
    SW_EXPECT_TRUE( fixture.take( 2 )._result == MatchmakingResult::NotPartyLeader );
    fixture._service.kickFromParty( kAlice, kAlice, 2 );
    SW_EXPECT_TRUE( fixture.take( 2 )._result.hasError( OnlineError::kInvalidRequest ) );
    fixture._service.kickFromParty( kAlice, kCarol, 2 );
    SW_EXPECT_TRUE( fixture.take( 2 )._result == MatchmakingResult::NotInParty );
    fixture._service.kickFromParty( kAlice, kBob, 2 );
    SW_EXPECT_TRUE( fixture.take( 2 )._result == MatchmakingResult::Ok );
    SW_EXPECT_TRUE( fixture.find( kBob )._result == MatchmakingResult::NotInParty );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture.find( kAlice )._party._listMemberID.size() );
}

/** @brief [PartyLobbyLogicTest] 파티 기록이 시한으로 사라지면 인덱스도 끝나 파티가 없는 것으로 본다 */
SW_TEST_CASE( PartyLobbyLogicTest, PartyExpires )
{
    PartyFixture fixture;
    (void)fixture.makeParty( kAlice );
    fixture._cache._clock.advance( test::MatchmakingTestPolicy::makePartyLobby()._partyTTL + sw::Duration::fromMilliseconds( 1 ) );
    SW_EXPECT_TRUE( fixture.find( kAlice )._result == MatchmakingResult::NotInParty );
    (void)fixture.makeParty( kAlice );
}

/** @brief [PartyLobbyLogicTest] 로비 만들기 규칙: 이름 · 정원 하한 · 모드 id · 설정 키 글자를 본다. 만든 사람이 방장이고 목록에 나온다 */
SW_TEST_CASE( PartyLobbyLogicTest, CreateLobbyValidatesAndLists )
{
    PartyFixture  fixture;
    LobbySnapshot request;
    request._name           = "Room";
    request._modeID         = "duel";
    request._maxMemberCount = 4;

    LobbySnapshot bad = request;
    bad._name         = "";
    fixture._service.createLobby( kAlice, bad, kNow, 4 );
    SW_EXPECT_TRUE( fixture.take( 4 )._result.hasError( OnlineError::kInvalidRequest ) );
    bad                 = request;
    bad._maxMemberCount = PartyLobbyLimit::kMinLobbySize - 1;
    fixture._service.createLobby( kAlice, bad, kNow, 4 );
    SW_EXPECT_TRUE( fixture.take( 4 )._result.hasError( OnlineError::kInvalidRequest ) );
    bad         = request;
    bad._modeID = "Bad Mode";
    fixture._service.createLobby( kAlice, bad, kNow, 4 );
    SW_EXPECT_TRUE( fixture.take( 4 )._result.hasError( OnlineError::kInvalidRequest ) );
    bad = request;
    bad._listSetting.push_back( LobbySetting{ "Bad Key", "v" } );
    fixture._service.createLobby( kAlice, bad, kNow, 4 );
    SW_EXPECT_TRUE( fixture.take( 4 )._result.hasError( OnlineError::kInvalidRequest ) );

    request._listSetting.push_back( LobbySetting{ "map.name", "desert" } );
    fixture._service.createLobby( kAlice, request, kNow, 4 );
    const PartyLobbyCompletion created = fixture.take( 4 );
    SW_EXPECT_TRUE( created._result == MatchmakingResult::Ok );
    SW_EXPECT_EQUAL( kAlice, created._lobby.getOwnerID() );
    SW_EXPECT_EQUAL( kNow.count(), created._lobby._created.count() );

    const vector<LobbySnapshot> listLobby = fixture.list();
    SW_REQUIRE_EQUAL( size_t( 1 ), listLobby.size() );
    SW_EXPECT_EQUAL( created._lobby._lobbyID, listLobby[0]._lobbyID );
    SW_REQUIRE_EQUAL( size_t( 1 ), listLobby[0]._listSetting.size() );
    SW_EXPECT_EQUAL( string( "desert" ), listLobby[0]._listSetting[0]._value );

    SW_EXPECT_TRUE( fixture.list( "other" ).empty() );
    fixture._service.listLobbies( "Bad Mode", 8 );
    SW_EXPECT_TRUE( fixture.take( 8 )._result == MatchmakingResult::UnknownMode );
}

/** @brief [PartyLobbyLogicTest] 참가: 인원이 적은 팀으로 들어가고, 두 번 들어와도 한 번이며, 정원이 차면 LobbyFull, 없는 로비는 NotInLobby 다 */
SW_TEST_CASE( PartyLobbyLogicTest, JoinBalancesTeamsAndHonoursCapacity )
{
    PartyFixture fixture;
    const uint64 lobbyID = fixture.makeLobby( kAlice, "duel", 3 );

    const PartyLobbyCompletion second = fixture.join( kBob, lobbyID );
    SW_EXPECT_TRUE( second._result == MatchmakingResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 2 ), second._lobby._listMember.size() );
    SW_EXPECT_EQUAL( 0, second._lobby._listMember[0]._team );
    SW_EXPECT_EQUAL( 1, second._lobby._listMember[1]._team );

    SW_EXPECT_EQUAL( size_t( 2 ), fixture.join( kBob, lobbyID )._lobby._listMember.size() );
    const PartyLobbyCompletion third = fixture.join( kCarol, lobbyID );
    SW_REQUIRE_EQUAL( size_t( 3 ), third._lobby._listMember.size() );
    SW_EXPECT_EQUAL( 0, third._lobby._listMember[2]._team );

    SW_EXPECT_TRUE( fixture.join( kDave, lobbyID )._result == MatchmakingResult::LobbyFull );
    SW_EXPECT_TRUE( fixture.join( kDave, 999 )._result == MatchmakingResult::NotInLobby );
}

/** @brief [PartyLobbyLogicTest] 시작: 방장만, 다른 사람이 모두 준비해야 하고, 혼자는 시작할 수 없다. 시작하면 배정 요청이 나오고 새 참가는 막힌다. 다시 열면 또 시작할 수 있다 */
SW_TEST_CASE( PartyLobbyLogicTest, StartRequiresReadyAndReopens )
{
    PartyFixture fixture;
    const uint64 lobbyID = fixture.makeLobby( kAlice );

    SW_EXPECT_TRUE( fixture.start( kAlice, lobbyID ) == MatchmakingResult::LobbyNotReady ); // 혼자다
    (void)fixture.join( kBob, lobbyID );
    SW_EXPECT_TRUE( fixture.start( kBob, lobbyID ) == MatchmakingResult::NotLobbyOwner );
    SW_EXPECT_TRUE( fixture.start( kAlice, lobbyID ) == MatchmakingResult::LobbyNotReady );
    SW_EXPECT_TRUE( fixture.ready( kCarol, lobbyID ) == MatchmakingResult::NotInLobby );
    SW_EXPECT_TRUE( fixture.ready( kBob, lobbyID ) == MatchmakingResult::Ok );
    SW_EXPECT_TRUE( fixture.ready( kBob, lobbyID, false ) == MatchmakingResult::Ok );
    SW_EXPECT_TRUE( fixture.start( kAlice, lobbyID ) == MatchmakingResult::LobbyNotReady );
    SW_EXPECT_TRUE( fixture.ready( kBob, lobbyID ) == MatchmakingResult::Ok );

    vector<LobbySnapshot> listStart;
    fixture._service.pollLobbyStarts( listStart );
    SW_EXPECT_TRUE( listStart.empty() );
    SW_EXPECT_TRUE( fixture.start( kAlice, lobbyID ) == MatchmakingResult::Ok );
    fixture._service.pollLobbyStarts( listStart );
    SW_REQUIRE_EQUAL( size_t( 1 ), listStart.size() );
    SW_EXPECT_EQUAL( lobbyID, listStart[0]._lobbyID );
    SW_EXPECT_TRUE( listStart[0]._state == LobbyState::Starting );

    SW_EXPECT_TRUE( fixture.join( kCarol, lobbyID )._result.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.start( kAlice, lobbyID ).hasError( OnlineError::kInvalidRequest ) );

    fixture._service.reopenLobby( lobbyID );
    fixture.poll();
    SW_EXPECT_TRUE( fixture.join( kCarol, lobbyID )._result == MatchmakingResult::Ok );
    SW_EXPECT_TRUE( fixture.ready( kCarol, lobbyID ) == MatchmakingResult::Ok );
    SW_EXPECT_TRUE( fixture.start( kAlice, lobbyID ) == MatchmakingResult::Ok );
}

/** @brief [PartyLobbyLogicTest] 시작 인원이 1 인 방은 방장 혼자 시작한다 — 값은 캐시 기록을 거쳐 남는다 */
SW_TEST_CASE( PartyLobbyLogicTest, SoloRoomStartsWhenTheModeAllowsOneMember )
{
    PartyFixture  fixture;
    LobbySnapshot request;
    request._name                = "Room";
    request._modeID              = "duel";
    request._maxMemberCount      = 2;
    request._minStartMemberCount = 1;
    fixture._service.createLobby( kAlice, request, kNow, 4 );
    const PartyLobbyCompletion created = fixture.take( 4 );
    SW_REQUIRE_TRUE( created._result == MatchmakingResult::Ok );
    SW_EXPECT_TRUE( fixture.start( kAlice, created._lobby._lobbyID ) == MatchmakingResult::Ok );
}

/** @brief [PartyLobbyLogicTest] 떠나기: 방장이 떠나면 다음 사람이 방장이다. 마지막 사람이 떠나면 목록에서도 사라진다 */
SW_TEST_CASE( PartyLobbyLogicTest, LobbyOwnerLeavingPromotesAndLastLeavingRemoves )
{
    PartyFixture fixture;
    const uint64 lobbyID = fixture.makeLobby( kAlice );
    (void)fixture.join( kBob, lobbyID );

    fixture._service.leaveLobby( kCarol, lobbyID, 2 );
    SW_EXPECT_TRUE( fixture.take( 2 )._result == MatchmakingResult::NotInLobby );
    fixture._service.leaveLobby( kAlice, lobbyID, 2 );
    const PartyLobbyCompletion left = fixture.take( 2 );
    SW_EXPECT_TRUE( left._result == MatchmakingResult::Ok );
    SW_EXPECT_EQUAL( kBob, left._lobby.getOwnerID() );

    fixture._service.leaveLobby( kBob, lobbyID, 2 );
    SW_EXPECT_TRUE( fixture.take( 2 )._result == MatchmakingResult::Ok );
    SW_EXPECT_TRUE( fixture.list().empty() );
    SW_EXPECT_TRUE( fixture.join( kCarol, lobbyID )._result == MatchmakingResult::NotInLobby );
}

/** @brief [PartyLobbyLogicTest] 다른 로비에 들어가거나 새 로비를 만들면 앞 로비에서 빠진다 — 유령 멤버가 남아 앞 로비를 시작하지 못하는 일이 없다 */
SW_TEST_CASE( PartyLobbyLogicTest, MovingToAnotherLobbyLeavesThePrevious )
{
    PartyFixture fixture;
    const uint64 first  = fixture.makeLobby( kAlice );
    const uint64 second = fixture.makeLobby( kCarol );
    (void)fixture.join( kBob, first );
    SW_EXPECT_TRUE( fixture.ready( kBob, first ) == MatchmakingResult::Ok );
    (void)fixture.join( kDave, first );

    (void)fixture.join( kDave, second ); // 준비하지 않은 사람이 옮겼다
    fixture.poll();
    SW_EXPECT_TRUE( fixture.start( kAlice, first ) == MatchmakingResult::Ok );

    const uint64 own = fixture.makeLobby( kBob, "other" ); // 만들어도 옮긴 것이다
    fixture.poll();
    for ( const LobbySnapshot& lobby : fixture.list() )
    {
        if ( lobby._lobbyID == first )
            SW_EXPECT_FALSE( lobby.hasMember( kBob ) );
    }
    SW_EXPECT_TRUE( own != first );

    (void)fixture.join( kDave, second ); // 같은 로비에 다시 들어와도 빠지지 않는다
    fixture.poll();
    for ( const LobbySnapshot& lobby : fixture.list() )
    {
        if ( lobby._lobbyID == second )
            SW_EXPECT_TRUE( lobby.hasMember( kDave ) );
    }
}

/** @brief [PartyLobbyLogicTest] 시한으로 사라진 로비를 떠나면(NotInLobby) 그 로비 표시도 지운다 — 다음 로비를 만들 때 사라진 로비로 헛 떠나기를 또 보내지 않는다(결함: 성공한 떠나기만 표시를 지웠다) */
SW_TEST_CASE( PartyLobbyLogicTest, LeavingExpiredLobbyForgetsIt )
{
    PartyFixture fixture;
    const uint64 expired = fixture.makeLobby( kAlice );
    fixture._cache._clock.advance( test::MatchmakingTestPolicy::makePartyLobby()._lobbyTTL + sw::Duration::fromMilliseconds( 1 ) );
    fixture._service.leaveLobby( kAlice, expired, 10 );
    SW_EXPECT_TRUE( fixture.take( 10 )._result == MatchmakingResult::NotInLobby );

    LobbySnapshot request;
    request._name           = "Room";
    request._modeID         = "duel";
    request._maxMemberCount = 4;
    fixture._service.createLobby( kAlice, request, kNow, 11 );
    fixture.poll();
    vector<PartyLobbyCompletion> listCompletion;
    fixture._service.takeCompletions( listCompletion );
    int32 leaveCount = 0;
    for ( const PartyLobbyCompletion& completion : listCompletion )
    {
        leaveCount += completion._operation == PartyLobbyOperation::LobbyLeave ? 1 : 0;
    }
    SW_EXPECT_EQUAL( 0, leaveCount );
    SW_EXPECT_EQUAL( size_t( 1 ), listCompletion.size() );
}

/** @brief [PartyLobbyLogicTest] 계정이 떠나면 파티와 로비에서 함께 빠진다 */
SW_TEST_CASE( PartyLobbyLogicTest, RemoveAccountLeavesPartyAndLobby )
{
    PartyFixture fixture;
    const uint64 partyID = fixture.makeParty( kAlice );
    fixture.addMember( partyID, kAlice, kBob );
    const uint64 lobbyID = fixture.makeLobby( kAlice );
    (void)fixture.join( kBob, lobbyID );

    fixture._service.removeAccount( kBob );
    fixture.poll();
    SW_EXPECT_TRUE( fixture.find( kBob )._result == MatchmakingResult::NotInParty );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture.find( kAlice )._party._listMemberID.size() );
    const vector<LobbySnapshot> listLobby = fixture.list();
    SW_REQUIRE_EQUAL( size_t( 1 ), listLobby.size() );
    SW_EXPECT_FALSE( listLobby[0].hasMember( kBob ) );
}

/** @brief [PartyLobbyLogicTest] 방장만 내보내고, 내보낸 계정은 다시 들어오지 못한다. 사유는 빠진 계정의 알림에만 실리고 차단 목록은 밖으로 나가지 않는다 */
SW_TEST_CASE( PartyLobbyLogicTest, OwnerKickBlocksRejoinAndHidesTheBanList )
{
    PartyFixture fixture;
    const uint64 lobbyID = fixture.makeLobby( kAlice );
    (void)fixture.join( kBob, lobbyID );
    (void)fixture.join( kCarol, lobbyID );
    (void)fixture.takeNotifications();

    SW_EXPECT_TRUE( fixture.kick( kBob, lobbyID, kCarol )._result == MatchmakingResult::NotLobbyOwner );
    SW_EXPECT_TRUE( fixture.kick( kAlice, lobbyID, kAlice )._result != MatchmakingResult::Ok );
    const PartyLobbyCompletion kicked = fixture.kick( kAlice, lobbyID, kBob );
    SW_EXPECT_TRUE( kicked._result == MatchmakingResult::Ok );
    SW_EXPECT_FALSE( kicked._lobby.hasMember( kBob ) );
    SW_EXPECT_TRUE( kicked._lobby._voteKickState._listBannedID.empty() );

    bool bToldReason = false;
    for ( const PartyLobbyNotification& notification : fixture.takeNotifications() )
    {
        SW_EXPECT_TRUE( notification._lobby._voteKickState._listBannedID.empty() );
        if ( notification._lobby._listMember.empty() )
            bToldReason = notification._lobby._removedReason == KickReason::Abuse;
    }
    SW_EXPECT_TRUE( bToldReason );

    SW_EXPECT_TRUE( fixture.join( kBob, lobbyID )._result == MatchmakingResult::BannedFromLobby );
    const vector<LobbySnapshot> listLobby = fixture.list();
    SW_REQUIRE_EQUAL( size_t( 1 ), listLobby.size() );
    SW_EXPECT_TRUE( listLobby[0]._voteKickState._listBannedID.empty() );
}

/** @brief [PartyLobbyLogicTest] 투표 추방은 과반이고 두 표 이상일 때만 통과한다. 방장과 자신은 대상이 아니다 */
SW_TEST_CASE( PartyLobbyLogicTest, VoteKickNeedsMajorityAndProtectsTheOwner )
{
    PartyFixture fixture;
    const uint64 lobbyID = fixture.makeLobby( kAlice );
    (void)fixture.join( kBob, lobbyID );

    SW_EXPECT_TRUE( fixture.voteKick( kAlice, lobbyID, kBob )._lobby.hasMember( kBob ) ); // 두 명 로비에서는 통과하지 않는다
    (void)fixture.join( kCarol, lobbyID );
    (void)fixture.join( kDave, lobbyID );
    SW_EXPECT_TRUE( fixture.voteKick( kBob, lobbyID, kAlice )._result != MatchmakingResult::Ok );
    SW_EXPECT_TRUE( fixture.voteKick( kBob, lobbyID, kBob )._result != MatchmakingResult::Ok );

    // 네 명이면 대상을 뺀 세 명 가운데 두 표. 방장의 앞 표가 남아 있어 한 표를 더하면 통과한다
    const PartyLobbyCompletion passed = fixture.voteKick( kCarol, lobbyID, kBob );
    SW_EXPECT_TRUE( passed._result == MatchmakingResult::Ok );
    SW_EXPECT_FALSE( passed._lobby.hasMember( kBob ) );
    SW_EXPECT_TRUE( passed._lobby._voteKickState._listVote.empty() );
    SW_EXPECT_TRUE( fixture.join( kBob, lobbyID )._result == MatchmakingResult::BannedFromLobby );
}

/**
 * @brief [MatchmakingServiceTest] 재접속 유예: 떠난 계정은 제 유예가 끝난 틱에 파티에서 빠지고, 먼저 끝난 계정을 뺀 뒤에도 다음 계정의 유예가 제때 끝난다. 유예 안에 돌아온 계정은 남는다
 * @details 변이: 돌아온 계정을 유예 큐에서 지우지 않으면 Alice 가 빠져 60 초의 단언이 지고, 유예를 계정마다 적지 않으면 Carol 이 Bob 과 함께 빠진다.
 */
SW_TEST_CASE( MatchmakingServiceTest, GraceEndsPerAccount )
{
    constexpr Duration kGrace = Duration::fromSeconds( 60 );
    PartyFixture       fixture;
    const uint64       partyID = fixture.makeParty( kAlice );
    fixture.addMember( partyID, kAlice, kBob );
    fixture.addMember( partyID, kAlice, kCarol );
    (void)fixture.takeNotifications(); // 준비 단계의 알림은 이 테스트가 보지 않는다

    MatchQueueLogic    queue; // 줄은 쓰지 않는다. 시작하지 않은 큐의 틱은 아무 일도 하지 않는다
    MetricRegistry     metricRegistry;
    OnlineServiceHost  host;
    MatchmakingService service;
    service.initialize( &fixture._service, &queue, nullptr, nullptr, kGrace, metricRegistry );

    const auto tickAndCountMembers = [&fixture, &service, &host]( UnixMilliseconds now )
    {
        service.onServiceTick( host, now );
        (void)fixture.takeNotifications();
        return fixture.find( kAlice )._party._listMemberID.size();
    };
    SW_EXPECT_EQUAL( size_t( 3 ), tickAndCountMembers( kNow ) );
    service.onAccountLeft( host, kAlice );
    service.onAccountLeft( host, kBob );
    service.onAccountJoined( host, kAlice ); // 유예 안에 돌아왔다
    SW_EXPECT_EQUAL( size_t( 3 ), tickAndCountMembers( kNow + Duration::fromSeconds( 30 ) ) );
    service.onAccountLeft( host, kCarol );

    SW_EXPECT_EQUAL( size_t( 3 ), tickAndCountMembers( kNow + kGrace - Duration::fromMilliseconds( 1 ) ) );
    SW_EXPECT_EQUAL( size_t( 2 ), tickAndCountMembers( kNow + kGrace ) );
    SW_EXPECT_TRUE( fixture.find( kBob )._result == MatchmakingResult::NotInParty );
    SW_EXPECT_EQUAL( size_t( 1 ), tickAndCountMembers( kNow + kGrace + Duration::fromSeconds( 30 ) ) );
    SW_EXPECT_TRUE( fixture.find( kCarol )._result == MatchmakingResult::NotInParty );
    service.shutdown();
}

/** @brief [MatchmakingServiceTest] 초대 한도를 넘은 요청은 넘은 창(받는 계정 · 보낸 계정)의 기다릴 시간을 응답 몸에 싣고 kRateLimited 다 */
SW_TEST_CASE( MatchmakingServiceTest, InviteLimitCarriesTheRetryTime )
{
    const auto expectRetryTime = []( const PartyLobbySettings& policy, const SharedWindowLimit& exceeded )
    {
        MatchmakingWireFixture fixture{ policy };
        SW_REQUIRE_TRUE( fixture.call<MatchmakingPartyCreateMethod>( OnlineNoBody{} ).isOk() );
        MatchmakingIDRequest invite;
        invite._id = kBob;
        for ( int32 index = 0; index < exceeded._limit; ++index )
        {
            SW_EXPECT_EQUAL( OnlineError::kOk, fixture.call<MatchmakingPartyInviteMethod>( invite )._errorCode );
        }
        const auto limited = fixture.call<MatchmakingPartyInviteMethod>( invite );
        SW_EXPECT_EQUAL( OnlineError::kRateLimited, limited._errorCode );
        SW_EXPECT_TRUE( OnlineError::readRetryAfter( limited._errorDetail.data(), static_cast<int32>( limited._errorDetail.size() ) ) == exceeded._window );
    };
    PartyLobbySettings policy = test::MatchmakingTestPolicy::makePartyLobby();
    SW_EXPECT_TRUE( policy.getInviteReceivedLimit()._limit < policy.getInviteSentLimit()._limit );
    expectRetryTime( policy, policy.getInviteReceivedLimit() );
    policy._inviteReceivedBurst = policy._inviteSentBurst * 4; // 보낸 창이 먼저 찬다
    expectRetryTime( policy, policy.getInviteSentLimit() );
}

/** @brief [MatchmakingServiceTest] 혼자 줄 선 계정이 파티 초대를 받아들이면 그 티켓이 빠진다. 받아들이지 못했으면(초대가 없다) 남는다 */
SW_TEST_CASE( MatchmakingServiceTest, AcceptingAPartyInviteLeavesTheSoloQueue )
{
    MatchmakingWireFixture fixture{ test::MatchmakingTestPolicy::makePartyLobby() };
    fixture.startQueue();
    MatchmakingModeRequest join;
    join._modeID = "duel";
    join._region = "kr";
    SW_REQUIRE_TRUE( fixture.call<MatchmakingQueueJoinMethod>( join ).isOk() );
    SW_REQUIRE_EQUAL( 1, fixture._queue.getLocalTicketCount() );

    fixture._partyLobby.createParty( kBob, 0 );
    fixture.update();
    fixture.update();
    PartyFoundSink sink;
    fixture._partyLobby.submitFindPartyOfAccount( kBob, 9, SW_DELEGATE_METHOD( PartyLobbyLogic::PartyFoundDelegate, &PartyFoundSink::onFound, &sink ) );
    fixture.update();
    fixture.update();
    SW_REQUIRE_TRUE( sink._result == MatchmakingResult::Ok );
    MatchmakingIDRequest accept;
    accept._id = sink._party._partyID;
    SW_EXPECT_FALSE( fixture.call<MatchmakingPartyAcceptMethod>( accept ).isOk() );
    SW_EXPECT_EQUAL( 1, fixture._queue.getLocalTicketCount() );

    fixture._partyLobby.inviteToParty( kBob, kAlice, kNow, 0 );
    for ( int32 round = 0; round < 4; ++round )
    {
        fixture.update(); // 한도 창 둘과 파티 기록 읽기가 끝나야 초대가 남는다
    }
    SW_REQUIRE_TRUE( fixture.call<MatchmakingPartyAcceptMethod>( accept ).isOk() );
    SW_EXPECT_EQUAL( 0, fixture._queue.getLocalTicketCount() );
}

SW_TEST_FILE_END()
