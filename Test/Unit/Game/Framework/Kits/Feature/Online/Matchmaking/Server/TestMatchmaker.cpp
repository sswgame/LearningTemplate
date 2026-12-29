// MatchMakerTest — 매치메이커 규칙: 실력 창은 기다린 초만큼 넓어지고 상한에서 멈춘다, 실력 차가 창 밖이면 묶지 않는다, 지역은 완화 시간 전에는 따로다,
// 시한을 넘긴 티켓은 돌려준다, 파티 인원 · 중복 티켓 거절, 팀 균형(실력 합이 낮은 팀부터), 백필은 한 팀의 빈 슬롯에 파티째 들어간다(nogpu). 모드 글 읽기는 Runtime/TestMatchModeCatalog 가 본다.
// 서버 대상 키트라 `UnitTests.Server`(서버 실행 파일)가 돌린다.
#include "pch.h"

#include "Core/Time/TimePointFwd.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/Matchmaker.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestMatchmaker )

using namespace sw;

namespace
{
    /** @struct MatchmakerTestAccess @brief `Matchmaker` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MatchmakerTestAccess
    {
        static constexpr const utf8* kHasTicket = "hasTicket";
        static constexpr const utf8* kComputeRatingWindow = "computeRatingWindow";

        static bool  hasTicket( const Matchmaker& self, uint64 ticketID ) { return test::ReflectedMethod<bool( uint64 )>::call( self, kHasTicket, ticketID ); }
        static int32 computeRatingWindow( const Matchmaker& self, const MatchTicket& ticket, UnixMilliseconds now ) { return test::ReflectedMethod<int32( const MatchTicket&, UnixMilliseconds )>::call( self, kComputeRatingWindow, ticket, now ); }
    };

    MatchModeDef makeMode( int32 teamCount, int32 teamSize )
    {
        MatchModeDef definition;
        definition._modeID                = "duel";
        definition._teamCount             = teamCount;
        definition._teamSize              = teamSize;
        definition._baseRatingWindow      = 100;
        definition._ratingWindowPerSecond = 25;
        definition._maxRatingWindow       = 300;
        definition._regionRelax           = Duration::fromMilliseconds( 10000 );
        definition._maxWait               = Duration::fromMilliseconds( 60000 );
        definition._matchTimeLimit        = Duration::fromMilliseconds( 600000 );
        return definition;
    }

    MatchTicket makeTicket( uint64 ticketID, int32 rating, const utf8* pRegion, int64 enqueuedMs, int32 memberCount = 1 )
    {
        MatchTicket ticket;
        ticket._ticketID = ticketID;
        ticket._region   = pRegion;
        ticket._enqueued = UnixMilliseconds{ enqueuedMs };
        for ( int32 index = 0; index < memberCount; ++index )
        {
            ticket._listMember.push_back( MatchMember{ ticketID * 10 + static_cast<uint64>( index ), rating } );
        }
        return ticket;
    }

    constexpr const utf8* kBackfillField = "_listBackfill"; ///< `Matchmaker` 의 `PROPERTY( NoSave )` 칸

    constexpr const utf8* kAnchorAttemptField = "_anchorAttemptCount"; ///< `Matchmaker` 의 `PROPERTY( NoSave )` 칸

    uint64 getAnchorAttemptCount( const Matchmaker& maker ) { return test::ReflectedFieldRead::readReference<DevCounter>( maker, kAnchorAttemptField ).get(); }

    int32 getBackfillCount( const Matchmaker& maker ) { return static_cast<int32>( test::ReflectedFieldRead::readReference<vector<MatchBackfillRequest>>( maker, kBackfillField ).size() ); }

    Matchmaker makeMaker( int32 teamCount, int32 teamSize )
    {
        Matchmaker maker;
        SW_EXPECT_TRUE( maker.initialize( makeMode( teamCount, teamSize ) ) );
        return maker;
    }
} // namespace

/** @brief [MatchMakerTest] 실력 창은 기본값에 기다린 초 × 초당 넓힘을 더하고, 상한을 넘지 않는다(초 단위로 내린다) */
SW_TEST_CASE( MatchMakerTest, RatingWindowWidensPerSecondAndStopsAtTheCap )
{
    const Matchmaker  maker  = makeMaker( 2, 1 );
    const MatchTicket ticket = makeTicket( 1, 1500, "eu", 0 );
    SW_EXPECT_EQUAL( 100, MatchmakerTestAccess::computeRatingWindow( maker, ticket, UnixMilliseconds{ 0 } ) );
    SW_EXPECT_EQUAL( 100, MatchmakerTestAccess::computeRatingWindow( maker, ticket, UnixMilliseconds{ 999 } ) );
    SW_EXPECT_EQUAL( 200, MatchmakerTestAccess::computeRatingWindow( maker, ticket, UnixMilliseconds{ 4000 } ) );
    SW_EXPECT_EQUAL( 300, MatchmakerTestAccess::computeRatingWindow( maker, ticket, UnixMilliseconds{ 1000000 } ) );
}

/** @brief [MatchMakerTest] 범위 밖 모드(음수 초당 넓힘 · 0 대기)는 시작을 거절한다. 음수 넓힘은 창을 좁혀 매칭이 끝내 안 되고, 0 대기는 줄을 서자마자 시간 초과다 */
SW_TEST_CASE( MatchMakerTest, OutOfRangeModeIsRefused )
{
    SW_EXPECT_LOG( "Matchmaker.ModeRefused" );
    Matchmaker   maker;
    MatchModeDef shrinking           = makeMode( 2, 1 );
    shrinking._ratingWindowPerSecond = -25;
    SW_EXPECT_FALSE( maker.initialize( shrinking ) );
    MatchModeDef instant = makeMode( 2, 1 );
    instant._maxWait     = Duration::zero();
    SW_EXPECT_FALSE( maker.initialize( instant ) );
    MatchModeDef oversized         = makeMode( 2, 1 );
    oversized._minStartMemberCount = 3; // 정원 2 를 넘는 시작 인원의 방은 시작하지 못한다
    SW_EXPECT_FALSE( maker.initialize( oversized ) );
    SW_EXPECT_TRUE( maker.initialize( makeMode( 2, 1 ) ) );
}

/** @brief [MatchMakerTest] 창 안의 두 티켓은 한 경기로 묶이고, 창 밖의 티켓은 남는다 — 기다리면 창이 넓어져 묶인다 */
SW_TEST_CASE( MatchMakerTest, TicketsWithinTheWindowFormAMatch )
{
    Matchmaker maker = makeMaker( 2, 1 );
    SW_REQUIRE_TRUE( maker.addTicket( makeTicket( 1, 1500, "eu", 0 ) ) == MatchmakingResult::Ok );
    SW_REQUIRE_TRUE( maker.addTicket( makeTicket( 2, 1560, "eu", 0 ) ) == MatchmakingResult::Ok );
    SW_REQUIRE_TRUE( maker.addTicket( makeTicket( 3, 1900, "eu", 0 ) ) == MatchmakingResult::Ok );

    vector<MatchFormed> listMatch;
    vector<MatchTicket> listTimedOut;
    maker.process( UnixMilliseconds{ 0 }, listMatch, listTimedOut );
    SW_REQUIRE_EQUAL( size_t( 1 ), listMatch.size() );
    SW_EXPECT_EQUAL( size_t( 2 ), listMatch[0]._listTeam.size() );
    SW_EXPECT_EQUAL( string( "eu" ), listMatch[0]._region );
    SW_EXPECT_EQUAL( uint64( 0 ), listMatch[0]._matchID ); // 경기 id 는 서버에 하나인 발급기(`MatchQueueLogic`)가 매긴다
    SW_EXPECT_TRUE( MatchmakerTestAccess::hasTicket( maker, 3 ) );
    SW_EXPECT_FALSE( MatchmakerTestAccess::hasTicket( maker, 1 ) || MatchmakerTestAccess::hasTicket( maker, 2 ) );
    SW_EXPECT_TRUE( listTimedOut.empty() );
}

/** @brief [MatchMakerTest] 지역이 다른 티켓은 완화 시간 전에는 묶지 않고, 넘긴 뒤에는 앵커의 지역으로 묶는다 */
SW_TEST_CASE( MatchMakerTest, RegionsStayApartUntilTheRelaxTime )
{
    Matchmaker maker = makeMaker( 2, 1 );
    SW_REQUIRE_TRUE( maker.addTicket( makeTicket( 1, 1500, "eu", 0 ) ) == MatchmakingResult::Ok );
    SW_REQUIRE_TRUE( maker.addTicket( makeTicket( 2, 1500, "us", 1000 ) ) == MatchmakingResult::Ok );

    vector<MatchFormed> listMatch;
    vector<MatchTicket> listTimedOut;
    maker.process( UnixMilliseconds{ 5000 }, listMatch, listTimedOut );
    SW_EXPECT_TRUE( listMatch.empty() );
    maker.process( UnixMilliseconds{ 10000 }, listMatch, listTimedOut );
    SW_REQUIRE_EQUAL( size_t( 1 ), listMatch.size() );
    SW_EXPECT_EQUAL( string( "eu" ), listMatch[0]._region ); // 가장 오래 기다린 티켓이 앵커다
}

/** @brief [MatchMakerTest] 시한을 넘긴 티켓은 빼서 돌려준다 */
SW_TEST_CASE( MatchMakerTest, TicketsPastTheMaxWaitAreReturned )
{
    Matchmaker maker = makeMaker( 2, 1 );
    SW_REQUIRE_TRUE( maker.addTicket( makeTicket( 1, 1500, "eu", 0 ) ) == MatchmakingResult::Ok );
    vector<MatchFormed> listMatch;
    vector<MatchTicket> listTimedOut;
    maker.process( UnixMilliseconds{ 60001 }, listMatch, listTimedOut );
    SW_EXPECT_TRUE( listMatch.empty() );
    SW_REQUIRE_EQUAL( size_t( 1 ), listTimedOut.size() );
    SW_EXPECT_EQUAL( uint64( 1 ), listTimedOut[0]._ticketID );
    SW_EXPECT_EQUAL( 0, maker.getTicketCount() );
}

/** @brief [MatchMakerTest] 팀 인원을 넘는 파티 · 빈 티켓 · 같은 id 는 넣지 않는다 */
SW_TEST_CASE( MatchMakerTest, OversizedEmptyAndDuplicateTicketsAreRejected )
{
    Matchmaker maker = makeMaker( 2, 2 );
    SW_EXPECT_TRUE( maker.addTicket( makeTicket( 1, 1500, "eu", 0, 3 ) ) == MatchmakingResult::PartyTooLarge );
    SW_EXPECT_TRUE( maker.addTicket( makeTicket( 2, 1500, "eu", 0, 0 ) ) == MatchmakingResult::PartyTooLarge );
    SW_REQUIRE_TRUE( maker.addTicket( makeTicket( 3, 1500, "eu", 0, 2 ) ) == MatchmakingResult::Ok );
    SW_EXPECT_TRUE( maker.addTicket( makeTicket( 3, 1500, "eu", 0, 1 ) ) == MatchmakingResult::AlreadyQueued );
    SW_EXPECT_EQUAL( 1, maker.getTicketCount() );
    SW_EXPECT_TRUE( maker.removeTicket( 3 ) );
    SW_EXPECT_FALSE( maker.removeTicket( 3 ) );
}

/** @brief [MatchMakerTest] 파티는 쪼개지 않고 한 팀에 들어가며, 나머지는 실력 합이 낮은 팀을 채운다 */
SW_TEST_CASE( MatchMakerTest, PartiesStayTogetherAndTeamsBalance )
{
    Matchmaker maker = makeMaker( 2, 2 );
    SW_REQUIRE_TRUE( maker.addTicket( makeTicket( 1, 1500, "eu", 0, 2 ) ) == MatchmakingResult::Ok );
    SW_REQUIRE_TRUE( maker.addTicket( makeTicket( 2, 1520, "eu", 0 ) ) == MatchmakingResult::Ok );
    SW_REQUIRE_TRUE( maker.addTicket( makeTicket( 3, 1480, "eu", 0 ) ) == MatchmakingResult::Ok );

    vector<MatchFormed> listMatch;
    vector<MatchTicket> listTimedOut;
    maker.process( UnixMilliseconds{ 0 }, listMatch, listTimedOut );
    SW_REQUIRE_EQUAL( size_t( 1 ), listMatch.size() );
    const MatchFormed& match = listMatch[0];
    SW_REQUIRE_EQUAL( size_t( 2 ), match._listTeam.size() );
    SW_EXPECT_EQUAL( size_t( 2 ), match._listTeam[0]._listMember.size() );
    SW_EXPECT_EQUAL( size_t( 2 ), match._listTeam[1]._listMember.size() );
    // 파티(10 · 11)는 한 팀이다
    for ( const MatchFormedTeam& team : match._listTeam )
    {
        const bool bHasFirst  = team._listMember[0]._accountID == 10 || team._listMember[1]._accountID == 10;
        const bool bHasSecond = team._listMember[0]._accountID == 11 || team._listMember[1]._accountID == 11;
        SW_EXPECT_EQUAL( bHasFirst, bHasSecond );
    }
}

/** @brief [MatchMakerTest] 백필은 한 팀의 빈 슬롯에 들어가는 티켓으로 채우고, 다 찬 요청은 지운다 */
SW_TEST_CASE( MatchMakerTest, BackfillFillsOneTeamsOpenSlot )
{
    Matchmaker           maker = makeMaker( 2, 2 );
    MatchBackfillRequest request;
    request._modeID        = "duel";
    request._region        = "eu";
    request._matchID       = 900;
    request._listOpenSlot  = { 1, 0 };
    request._averageRating = 1500;
    SW_REQUIRE_TRUE( maker.addBackfill( request ) == MatchmakingResult::Ok );
    MatchBackfillRequest wrongMode = request;
    wrongMode._modeID              = "other";
    SW_EXPECT_TRUE( maker.addBackfill( wrongMode ).hasError( OnlineError::kInvalidRequest ) );
    MatchBackfillRequest pastPortRange = request; // 칸마다는 범위 안이지만 끝 포트가 65535 를 넘는다 — 받으면 채운 사람의 포트가 낮은 포트로 감긴다
    pastPortRange._matchID             = 901;
    pastPortRange._port                = static_cast<uint16>( constant::network::kMaxPort - ServerDescriptor::kMaxPortCount + 2 );
    pastPortRange._portCount           = static_cast<uint8>( ServerDescriptor::kMaxPortCount );
    SW_EXPECT_TRUE( maker.addBackfill( pastPortRange ).hasError( OnlineError::kInvalidRequest ) );
    SW_REQUIRE_TRUE( maker.addTicket( makeTicket( 1, 1520, "eu", 0, 2 ) ) == MatchmakingResult::Ok ); // 빈 슬롯 하나에 둘은 안 들어간다
    SW_REQUIRE_TRUE( maker.addTicket( makeTicket( 2, 1510, "eu", 0 ) ) == MatchmakingResult::Ok );

    vector<MatchBackfilled> listBackfilled;
    maker.processBackfills( UnixMilliseconds{ 0 }, listBackfilled );
    SW_REQUIRE_EQUAL( size_t( 1 ), listBackfilled.size() );
    SW_EXPECT_EQUAL( uint64( 2 ), listBackfilled[0]._ticket._ticketID );
    SW_EXPECT_EQUAL( 0, listBackfilled[0]._team );
    SW_EXPECT_EQUAL( 0, getBackfillCount( maker ) );
    SW_EXPECT_TRUE( MatchmakerTestAccess::hasTicket( maker, 1 ) );
}

/** @brief [MatchMakerTest] 실력 차는 int32 로 빼지 않는다 — 통계를 int32 끝까지 자른 두 실력의 차가 감겨 창 안으로 들어오면 안 된다(경기 · 백필 모두) */
SW_TEST_CASE( MatchMakerTest, ExtremeRatingsDoNotWrapIntoTheWindow )
{
    Matchmaker maker = makeMaker( 2, 1 );
    SW_REQUIRE_TRUE( maker.addTicket( makeTicket( 1, INT32_MAX, "eu", 0 ) ) == MatchmakingResult::Ok );
    SW_REQUIRE_TRUE( maker.addTicket( makeTicket( 2, INT32_MIN, "eu", 0 ) ) == MatchmakingResult::Ok );
    vector<MatchFormed> listMatch;
    vector<MatchTicket> listTimedOut;
    maker.process( UnixMilliseconds{ 0 }, listMatch, listTimedOut );
    SW_EXPECT_TRUE( listMatch.empty() );

    MatchBackfillRequest request;
    request._modeID        = "duel";
    request._region        = "eu";
    request._matchID       = 900;
    request._listOpenSlot  = { 1, 0 };
    request._averageRating = INT32_MIN;
    SW_REQUIRE_TRUE( maker.addBackfill( request ) == MatchmakingResult::Ok );
    vector<MatchBackfilled> listBackfilled;
    maker.processBackfills( UnixMilliseconds{ 0 }, listBackfilled );
    SW_REQUIRE_EQUAL( size_t( 1 ), listBackfilled.size() ); // 같은 끝 실력(2)만 들어간다
    SW_EXPECT_EQUAL( uint64( 2 ), listBackfilled[0]._ticket._ticketID );
}

/** @brief [MatchMakerTest] 후보는 앵커에 가까운 실력 순, 거리가 같으면 오래 기다린 순이다 — 실력이 앵커 아래인 같은 실력 묶음 안에서도 오래 기다린 쪽이 먼저다 */
SW_TEST_CASE( MatchMakerTest, CandidatesComeByRatingDistanceThenAge )
{
    Matchmaker maker = makeMaker( 2, 1 );
    SW_REQUIRE_TRUE( maker.addTicket( makeTicket( 1, 1500, "eu", 0 ) ) == MatchmakingResult::Ok );
    SW_REQUIRE_TRUE( maker.addTicket( makeTicket( 2, 1560, "eu", 300 ) ) == MatchmakingResult::Ok );
    SW_REQUIRE_TRUE( maker.addTicket( makeTicket( 5, 1440, "eu", 250 ) ) == MatchmakingResult::Ok );
    SW_REQUIRE_TRUE( maker.addTicket( makeTicket( 3, 1440, "eu", 200 ) ) == MatchmakingResult::Ok );

    vector<MatchFormed> listMatch;
    vector<MatchTicket> listTimedOut;
    maker.process( UnixMilliseconds{ 1000 }, listMatch, listTimedOut );
    SW_REQUIRE_EQUAL( size_t( 1 ), listMatch.size() ); // 남은 2 · 5 는 실력 차 120 이 창 100 밖이다
    SW_REQUIRE_EQUAL( size_t( 2 ), listMatch[0]._listTicket.size() );
    SW_EXPECT_EQUAL( uint64( 1 ), listMatch[0]._listTicket[0]._ticketID );
    SW_EXPECT_EQUAL( uint64( 3 ), listMatch[0]._listTicket[1]._ticketID );
    SW_EXPECT_TRUE( MatchmakerTestAccess::hasTicket( maker, 2 ) && MatchmakerTestAccess::hasTicket( maker, 5 ) );
}

/** @brief [MatchMakerTest] 늦게 온 오래된 티켓이 앵커 · 백필의 앞이다 — 대기열은 넣을 때 기다린 순을 지키고 처리마다 다시 정렬하지 않는다 */
SW_TEST_CASE( MatchMakerTest, OutOfOrderTicketsKeepTheAgeOrder )
{
    Matchmaker maker = makeMaker( 2, 1 );
    SW_REQUIRE_TRUE( maker.addTicket( makeTicket( 1, 1500, "us", 500 ) ) == MatchmakingResult::Ok );
    SW_REQUIRE_TRUE( maker.addTicket( makeTicket( 2, 1500, "eu", 100 ) ) == MatchmakingResult::Ok );
    vector<MatchFormed> listMatch;
    vector<MatchTicket> listTimedOut;
    maker.process( UnixMilliseconds{ 20000 }, listMatch, listTimedOut ); // 둘 다 지역 완화 뒤다
    SW_REQUIRE_EQUAL( size_t( 1 ), listMatch.size() );
    SW_EXPECT_EQUAL( string( "eu" ), listMatch[0]._region ); // 앵커는 먼저 기다린 2 다

    Matchmaker           backfillMaker = makeMaker( 2, 1 );
    MatchBackfillRequest request;
    request._modeID        = "duel";
    request._region        = "eu";
    request._matchID       = 900;
    request._listOpenSlot  = { 1, 0 };
    request._averageRating = 1500;
    SW_REQUIRE_TRUE( backfillMaker.addBackfill( request ) == MatchmakingResult::Ok );
    SW_REQUIRE_TRUE( backfillMaker.addTicket( makeTicket( 7, 1500, "eu", 500 ) ) == MatchmakingResult::Ok );
    SW_REQUIRE_TRUE( backfillMaker.addTicket( makeTicket( 8, 1500, "eu", 100 ) ) == MatchmakingResult::Ok );
    vector<MatchBackfilled> listBackfilled;
    backfillMaker.processBackfills( UnixMilliseconds{ 1000 }, listBackfilled );
    SW_REQUIRE_EQUAL( size_t( 1 ), listBackfilled.size() );
    SW_EXPECT_EQUAL( uint64( 8 ), listBackfilled[0]._ticket._ticketID );
    SW_EXPECT_TRUE( MatchmakerTestAccess::hasTicket( backfillMaker, 7 ) );
}

/** @brief [MatchMakerTest] 티켓이 그대로면 창이 닿는 시각까지 앵커를 다시 짜 보지 않고, 그 시각에 바로 묶는다(결함: 틱마다 모드마다 앵커 전부를 다시 훑었다) */
SW_TEST_CASE( MatchMakerTest, UnchangedTicketsAreNotReexaminedUntilTheWindowReaches )
{
    Matchmaker maker = makeMaker( 2, 1 );
    SW_REQUIRE_TRUE( maker.addTicket( makeTicket( 1, 1500, "eu", 0 ) ) == MatchmakingResult::Ok );
    SW_REQUIRE_TRUE( maker.addTicket( makeTicket( 2, 1650, "eu", 300 ) ) == MatchmakingResult::Ok ); // 실력 차 150 — 1 의 창이 2 초에 닿는다
    vector<MatchFormed> listMatch;
    vector<MatchTicket> listTimedOut;
    maker.process( UnixMilliseconds{ 300 }, listMatch, listTimedOut );
    SW_EXPECT_EQUAL( uint64( 2 ), getAnchorAttemptCount( maker ) );
    for ( int64 now = 316; now < 2000; now += 16 )
    {
        maker.process( UnixMilliseconds{ now }, listMatch, listTimedOut );
    }
    maker.process( UnixMilliseconds{ 1999 }, listMatch, listTimedOut );
    SW_EXPECT_EQUAL( uint64( 2 ), getAnchorAttemptCount( maker ) );
    SW_EXPECT_TRUE( listMatch.empty() );
    maker.process( UnixMilliseconds{ 2000 }, listMatch, listTimedOut );
    SW_EXPECT_EQUAL( size_t( 1 ), listMatch.size() );
    SW_EXPECT_EQUAL( 0, maker.getTicketCount() );
}

/** @brief [MatchMakerTest] 새 티켓은 건너뛰던 앵커를 다시 깨운다 — 앵커는 여전히 가장 오래 기다린 티켓이다 */
SW_TEST_CASE( MatchMakerTest, ArrivingTicketWakesTheOldestAnchor )
{
    Matchmaker maker = makeMaker( 2, 1 );
    SW_REQUIRE_TRUE( maker.addTicket( makeTicket( 1, 1500, "eu", 0 ) ) == MatchmakingResult::Ok );
    vector<MatchFormed> listMatch;
    vector<MatchTicket> listTimedOut;
    maker.process( UnixMilliseconds{ 15000 }, listMatch, listTimedOut );
    SW_EXPECT_TRUE( listMatch.empty() );
    SW_REQUIRE_TRUE( maker.addTicket( makeTicket( 2, 1500, "us", 15000 ) ) == MatchmakingResult::Ok );
    maker.process( UnixMilliseconds{ 15000 }, listMatch, listTimedOut );
    SW_REQUIRE_EQUAL( size_t( 1 ), listMatch.size() );
    SW_EXPECT_EQUAL( string( "eu" ), listMatch[0]._region );
}

/** @brief [MatchMakerTest] 인원이 넘쳐 진 앵커는 티켓이 빠지면 다시 본다 — 1 · 2 · 2 명은 네 자리를 못 채우고, 혼자가 빠지면 2 · 2 가 묶인다 */
SW_TEST_CASE( MatchMakerTest, RemovedTicketRetriesAnOversizedPick )
{
    Matchmaker maker = makeMaker( 2, 2 );
    SW_REQUIRE_TRUE( maker.addTicket( makeTicket( 1, 1500, "eu", 0 ) ) == MatchmakingResult::Ok );
    SW_REQUIRE_TRUE( maker.addTicket( makeTicket( 2, 1500, "eu", 1, 2 ) ) == MatchmakingResult::Ok );
    SW_REQUIRE_TRUE( maker.addTicket( makeTicket( 3, 1500, "eu", 2, 2 ) ) == MatchmakingResult::Ok );
    vector<MatchFormed> listMatch;
    vector<MatchTicket> listTimedOut;
    maker.process( UnixMilliseconds{ 10 }, listMatch, listTimedOut );
    SW_EXPECT_TRUE( listMatch.empty() );
    SW_REQUIRE_TRUE( maker.removeTicket( 1 ) );
    maker.process( UnixMilliseconds{ 11 }, listMatch, listTimedOut );
    SW_REQUIRE_EQUAL( size_t( 1 ), listMatch.size() );
    SW_EXPECT_EQUAL( size_t( 2 ), listMatch[0]._listTicket.size() );
    SW_EXPECT_TRUE( maker.addTicket( makeTicket( 2, 1500, "eu", 20, 2 ) ) == MatchmakingResult::Ok ); // 경기에 쓴 티켓의 id 는 비었다
}

SW_TEST_FILE_END()
