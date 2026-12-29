#include "pch.h"

#include "Core/Serialization/BitWriter.h"
#include "Engine/World/Character/Hit/MeleeSweepHistory.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationClient.h"
#include "Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationServer.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationServerTestAccess.h"
#include "Unit/Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationTestFixture.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestReplicationIntent )

// 폰 게임의 입력 한 길 — 클라이언트의 의도와 맞음 주장이 서버의 꺼내기까지 같은 값으로 가고, 보던 틱이 서버 시계로 잘리는가.

using namespace sw;

namespace
{
    /** @struct ReplicationClientTestAccess @brief `ReplicationClient` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ReplicationClientTestAccess
    {
        static constexpr const utf8* kSendInput = "sendInput";
        static constexpr const utf8* kGetRenderTick = "getRenderTick";

        static bool    sendInput( ReplicationClient& self, uint32 tick, span<const uint8> inputs ) { return test::ReflectedMethod<bool( uint32, span<const uint8> )>::call( self, kSendInput, tick, inputs ); }
        static float64 getRenderTick( const ReplicationClient& self ) { return test::ReflectedMethod<float64()>::call( self, kGetRenderTick ); }
    };

    /** @brief 서버 하나와 클라이언트 하나를 루프백으로 잇습니다. */
    struct ReplicationIntentTestFixture : test::ReplicationTestFixture
    {
        ReplicationIntentTestFixture()
            : ReplicationTestFixture{ 7u, 4100, 4200 }
        {
        }

        /** @brief 서버 틱 @p tick 의 스냅샷을 보내 클라이언트가 받게 합니다(소유자 상태 없이 시계만 맞춘다). */
        void sendSnapshot( uint32 tick )
        {
            _server.beginTick( tick );
            _server.endTick();
            _server.sendSnapshots();
            pollUntilDelivered();
        }

        static ControlIntent makeIntent()
        {
            ControlIntent intent;
            intent._move         = float2{ 0.0f, 1.0f };
            intent._controlYaw   = 0.75f;
            intent._controlPitch = -0.25f;
            intent.setButton( 2, true );
            intent.addTrigger( 2, 0.5f, 0.125f, ControlViewTick::makePresent() );
            return intent;
        }
    };
} // namespace

/** @brief [ReplicationIntentTest] 의도와 주장이 선을 지나 quantize 한 값 그대로 온다. */
SW_TEST_CASE( ReplicationIntentTest, IntentAndClaimsRoundTrip )
{
    ReplicationIntentTestFixture fixture;
    const ControlIntent      sent = ReplicationIntentTestFixture::makeIntent();
    vector<MeleeHitClaim>    listSentClaim;
    listSentClaim.push_back( MeleeHitClaim{ 1, 7 } );
    listSentClaim.push_back( MeleeHitClaim{ 1, 9 } );
    SW_REQUIRE_TRUE( fixture._client.sendIntent( 1, sent, listSentClaim ) );
    fixture.pollUntilDelivered();

    fixture._server.beginTick( 10 );
    ControlIntent         received;
    bool                  bExact = false;
    vector<MeleeHitClaim> listClaim;
    SW_REQUIRE_TRUE( ReplicationServerTestAccess::popIntent( fixture._server, fixture._connectionID, 1, received, bExact, listClaim ) );
    ControlIntent expected = sent;
    expected.quantize();
    expected.clampViewTicks( 10.0, 10.0 ); // 지금을 보던 의도다 — 서버 틱 10 이 지금이다
    SW_EXPECT_TRUE( bExact );
    SW_EXPECT_TRUE( received == expected );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listClaim.size() );
    SW_EXPECT_EQUAL( 1u, listClaim[0]._step );
    SW_EXPECT_EQUAL( uint64{ 7 }, listClaim[0]._targetID );
    SW_EXPECT_EQUAL( uint64{ 9 }, listClaim[1]._targetID );
}

/** @brief [ReplicationIntentTest] 첫 입력이 오기 전에 꺼내 봐도 창이 밀리지 않는다 — 서버는 입력이 올 때까지 같은 틱을 다시 묻는다. */
SW_TEST_CASE( ReplicationIntentTest, PopBeforeFirstInputKeepsTheWindow )
{
    ReplicationIntentTestFixture fixture;
    fixture._server.beginTick( 10 );
    ControlIntent         received;
    bool                  bExact = false;
    vector<MeleeHitClaim> listClaim;
    SW_EXPECT_FALSE( ReplicationServerTestAccess::popIntent( fixture._server, fixture._connectionID, 1, received, bExact, listClaim ) );

    SW_REQUIRE_TRUE( fixture._client.sendIntent( 1, ReplicationIntentTestFixture::makeIntent(), {} ) );
    fixture.pollUntilDelivered();
    SW_REQUIRE_TRUE( ReplicationServerTestAccess::popIntent( fixture._server, fixture._connectionID, 1, received, bExact, listClaim ) );
    SW_EXPECT_TRUE( bExact );
    SW_EXPECT_TRUE( received.wasTriggered( 2 ) );
}

/** @brief [ReplicationIntentTest] 첫 입력의 틱은 1 이 아닐 수 있다(접속 전에도 틱을 센다) — 받은 가장 오래된 틱을 알려 준다. */
SW_TEST_CASE( ReplicationIntentTest, OldestInputTickFollowsTheFirstReceived )
{
    ReplicationIntentTestFixture fixture;
    SW_EXPECT_FALSE( ReplicationServerTestAccess::findOldestInputTick( fixture._server, fixture._connectionID ).has_value() );
    SW_REQUIRE_TRUE( fixture._client.sendIntent( 40, ReplicationIntentTestFixture::makeIntent(), {} ) );
    fixture.pollUntilDelivered();
    const sw::optional<uint32> oldestTick = ReplicationServerTestAccess::findOldestInputTick( fixture._server, fixture._connectionID );
    SW_REQUIRE_TRUE( oldestTick.has_value() );
    SW_EXPECT_EQUAL( 40u, *oldestTick );
}

/** @brief [ReplicationIntentTest] 되풀이한 입력은 눌림과 시선만 잇고 발동과 주장을 지운다 — 한 번 맞음이 두 번 되지 않게. */
SW_TEST_CASE( ReplicationIntentTest, RepeatedInputClearsTriggersAndClaims )
{
    ReplicationIntentTestFixture fixture;
    vector<MeleeHitClaim>    listSentClaim;
    listSentClaim.push_back( MeleeHitClaim{ 1, 7 } );
    SW_REQUIRE_TRUE( fixture._client.sendIntent( 1, ReplicationIntentTestFixture::makeIntent(), listSentClaim ) );
    fixture.pollUntilDelivered();
    fixture._server.beginTick( 10 );
    ControlIntent         received;
    bool                  bExact = false;
    vector<MeleeHitClaim> listClaim;
    SW_REQUIRE_TRUE( ReplicationServerTestAccess::popIntent( fixture._server, fixture._connectionID, 1, received, bExact, listClaim ) );

    SW_REQUIRE_TRUE( ReplicationServerTestAccess::popIntent( fixture._server, fixture._connectionID, 2, received, bExact, listClaim ) );
    SW_EXPECT_FALSE( bExact );
    SW_EXPECT_TRUE( received.isDown( 2 ) );
    SW_EXPECT_FALSE( received.wasTriggered( 2 ) );
    SW_EXPECT_NEAR( 0.75f, received._controlYaw, 1e-3f );
    SW_EXPECT_TRUE( listClaim.empty() );
}

/** @brief [ReplicationIntentTest] 입력 하나의 주장 상한을 넘으면 보내지 않는다. */
SW_TEST_CASE( ReplicationIntentTest, TooManyClaimsAreRefused )
{
    ReplicationIntentTestFixture    fixture;
    const vector<MeleeHitClaim> listClaim( static_cast<size_t>( NetClientServerMessage::kMaxClaimsPerIntent + 1 ), MeleeHitClaim{ 1, 7 } );
    SW_EXPECT_LOG( "ReplicationClient.ReplicationClientTooManyClaims" );
    SW_EXPECT_FALSE( fixture._client.sendIntent( 1, ReplicationIntentTestFixture::makeIntent(), listClaim ) );
}

/**
 * @brief [ReplicationIntentTest] 보던 틱은 서버 시계로 자른다. 입력 틱으로 자르던 때는 입력 틱이 1 인 늦게 붙은 클라이언트의 보던 틱이 1 로 잘려 랙 보정이 맨 끝 틱으로 되감았다.
 */
SW_TEST_CASE( ReplicationIntentTest, ViewTickIsClampedOnTheServerClock )
{
    ReplicationIntentTestFixture fixture;
    fixture.sendSnapshot( 500 );
    fixture._client.onPollFinished();
    SW_REQUIRE_TRUE( test::ReplicationTestAccess::hasSnapshot( fixture._client ) );
    const float64 renderTick = ReplicationClientTestAccess::getRenderTick( fixture._client );
    SW_REQUIRE_TRUE( renderTick > 400.0f ); // 보간 지연만큼 500 의 과거다

    const vector<MeleeHitClaim> listNoClaim;
    ControlIntent               seen = ReplicationIntentTestFixture::makeIntent();
    seen.setViewTick( fixture._client.getViewTick() );
    SW_REQUIRE_TRUE( fixture._client.sendIntent( 1, seen, listNoClaim ) );
    SW_REQUIRE_TRUE( fixture._client.sendIntent( 2, seen, listNoClaim ) );
    fixture.pollUntilDelivered();

    fixture._server.beginTick( 501 );
    ControlIntent         received;
    bool                  bExact = false;
    vector<MeleeHitClaim> listClaim;
    SW_REQUIRE_TRUE( ReplicationServerTestAccess::popIntent( fixture._server, fixture._connectionID, 1, received, bExact, listClaim ) );
    SW_EXPECT_NEAR( renderTick, received._viewTick.getServerTick( 0.0 ), 0.01 );

    // 한도보다 오래된 시점은 한도까지만 되감는다(기본 32 틱).
    fixture._server.beginTick( 1000 );
    SW_REQUIRE_TRUE( ReplicationServerTestAccess::popIntent( fixture._server, fixture._connectionID, 2, received, bExact, listClaim ) );
    SW_EXPECT_NEAR( 968.0, received._viewTick.getServerTick( 0.0 ), 0.01 );
}

/**
 * @brief [ReplicationIntentTest] 33 ms 늦게 보낸 발동도 누른 순간 보던 시각으로 온다 — 두 입력을 몰아 보내도 앞 발동은 자기 시각이고, 지어낸 시각은 앞서 본 시각과 이 입력의 시각 사이로 잘린다
 */
SW_TEST_CASE( ReplicationIntentTest, TriggersKeepTheTickTheySawAndForgedOnesAreClamped )
{
    ReplicationIntentTestFixture fixture;
    ControlIntent            first = ReplicationIntentTestFixture::makeIntent();
    first._listTrigger.clear();
    first._viewTick = ControlViewTick::makeSeen( 490.0 );
    first.addTrigger( 2, 0.5f, 0.125f, ControlViewTick::makeSeen( 489.0 ) ); // 한 프레임 앞에서 눌렀다
    ControlIntent second = first;
    second._listTrigger.clear();
    second._viewTick = ControlViewTick::makeSeen( 492.0 );
    second.addTrigger( 2, 0.6f, 0.125f, ControlViewTick::makeSeen( 491.0 ) );
    second.addTrigger( 2, 0.7f, 0.125f, ControlViewTick::makeSeen( 470.0 ) ); // 앞 입력보다 과거를 봤다고 지어냈다
    second.addTrigger( 2, 0.8f, 0.125f, ControlViewTick::makePresent() );     // 이 입력보다 앞을 봤다고 지어냈다
    SW_REQUIRE_TRUE( fixture._client.sendIntent( 1, first, {} ) );
    SW_REQUIRE_TRUE( fixture._client.sendIntent( 2, second, {} ) );
    fixture.pollUntilDelivered();
    fixture._server.beginTick( 500 );
    ControlIntent         received;
    bool                  bExact = false;
    vector<MeleeHitClaim> listClaim;
    SW_REQUIRE_TRUE( ReplicationServerTestAccess::popIntent( fixture._server, fixture._connectionID, 1, received, bExact, listClaim ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, received._listTrigger.size() );
    SW_EXPECT_NEAR( 489.0, received._listTrigger[0].getViewTick().getServerTick( 0.0 ), 1e-6 );
    SW_REQUIRE_TRUE( ReplicationServerTestAccess::popIntent( fixture._server, fixture._connectionID, 2, received, bExact, listClaim ) );
    SW_REQUIRE_EQUAL( size_t{ 3 }, received._listTrigger.size() );
    SW_EXPECT_NEAR( 491.0, received._listTrigger[0].getViewTick().getServerTick( 0.0 ), 1e-6 );
    SW_EXPECT_NEAR( 490.0, received._listTrigger[1].getViewTick().getServerTick( 0.0 ), 1e-6 );
    SW_EXPECT_NEAR( 492.0, received._listTrigger[2].getViewTick().getServerTick( 0.0 ), 1e-6 );
}

/** @brief [ReplicationIntentTest] 화면 시각은 프레임 안에서 움직이지 않는다 — 월드의 시계가 흘러도 라우터가 다음 프레임을 열 때까지 같은 값이다. */
SW_TEST_CASE( ReplicationIntentTest, RenderTickMovesOnlyBetweenFrames )
{
    ReplicationIntentTestFixture fixture;
    fixture.sendSnapshot( 100 );
    fixture._client.onPollFinished();
    const float64 renderTick = ReplicationClientTestAccess::getRenderTick( fixture._client );
    fixture._worldClock.advance( GameSeconds{ 1.0f / 30.0f } );
    SW_EXPECT_NEAR( renderTick, ReplicationClientTestAccess::getRenderTick( fixture._client ), 1e-9 );
    fixture._client.onPollFinished();
    SW_EXPECT_NEAR( renderTick + 1.0, ReplicationClientTestAccess::getRenderTick( fixture._client ), 1e-3 );
}

/** @brief [ReplicationIntentTest] 의도를 낸 폰의 복제 객체 id 가 함께 온다 — 빙의가 바뀌는 사이의 의도를 다른 폰의 버튼으로 읽지 않게. */
SW_TEST_CASE( ReplicationIntentTest, PawnNetObjectTravelsWithTheIntent )
{
    ReplicationIntentTestFixture fixture;
    SW_REQUIRE_TRUE( fixture._client.sendIntent( 1, ReplicationIntentTestFixture::makeIntent(), {}, 200001u ) );
    fixture.pollUntilDelivered();
    fixture._server.beginTick( 10 );
    fixture._server.accumulateInputBudget( 1.0f );
    ControlIntent              received;
    uint32                     pawnNetObjectID = 0;
    vector<MeleeHitClaim>      listClaim;
    const sw::optional<uint32> tick = fixture._server.popNextIntent( fixture._connectionID, received, pawnNetObjectID, listClaim );
    SW_REQUIRE_TRUE( tick.has_value() );
    SW_EXPECT_EQUAL( 1u, *tick );
    SW_EXPECT_EQUAL( 200001u, pawnNetObjectID );
}

/** @brief [ReplicationIntentTest] 입력은 흐른 시간의 몫만큼만 꺼낸다 — 빠른 시계로 입력을 몰아 보낸 클라이언트(속도 치트)도 걸음 수는 시간이 정한다. */
SW_TEST_CASE( ReplicationIntentTest, InputBudgetBoundsTheStepRate )
{
    ReplicationIntentTestFixture fixture;
    for ( uint32 tick = 1; tick <= 20; ++tick )
    {
        SW_REQUIRE_TRUE( fixture._client.sendIntent( tick, ReplicationIntentTestFixture::makeIntent(), {} ) );
        fixture.poll();
    }
    fixture.pollUntilDelivered();
    fixture._server.beginTick( 10 );
    ControlIntent         received;
    uint32                pawnNetObjectID = 0;
    vector<MeleeHitClaim> listClaim;
    SW_EXPECT_FALSE( fixture._server.popNextIntent( fixture._connectionID, received, pawnNetObjectID, listClaim ).has_value() ); // 시간이 흐르지 않았다

    const ReplicationServerDesc settings;
    fixture._server.accumulateInputBudget( settings._netTickInterval.toSecondsFloat32() * 4.0f ); // 여유 5 % 는 한 틱에 못 미친다
    int32 popCount = 0;
    while ( fixture._server.popNextIntent( fixture._connectionID, received, pawnNetObjectID, listClaim ).has_value() )
    {
        ++popCount;
    }
    SW_EXPECT_EQUAL( 4, popCount );
    SW_EXPECT_EQUAL( 5u, *ReplicationServerTestAccess::findOldestInputTick( fixture._server, fixture._connectionID ) ); // 남은 입력은 버리지 않고 다음 몫을 기다린다

    fixture._server.accumulateInputBudget( 100.0f ); // 오래 멈췄다 와도 몫은 상한까지다
    popCount = 0;
    while ( fixture._server.popNextIntent( fixture._connectionID, received, pawnNetObjectID, listClaim ).has_value() )
    {
        ++popCount;
    }
    SW_EXPECT_EQUAL( settings._maxInputCatchUpTicks, popCount );
}

/** @brief [ReplicationIntentTest] 클라이언트가 멈췄다 다시 보내면(서버 틱은 그 사이 흘렀다) 늦은 입력이 버려지지 않고 이어 꺼내진다. */
SW_TEST_CASE( ReplicationIntentTest, LateInputIsConsumedAfterAStall )
{
    ReplicationIntentTestFixture fixture;
    SW_REQUIRE_TRUE( fixture._client.sendIntent( 1, ReplicationIntentTestFixture::makeIntent(), {} ) );
    fixture.pollUntilDelivered();
    fixture._server.beginTick( 10 );
    fixture._server.accumulateInputBudget( 0.1f );
    ControlIntent         received;
    uint32                pawnNetObjectID = 0;
    vector<MeleeHitClaim> listClaim;
    SW_REQUIRE_TRUE( fixture._server.popNextIntent( fixture._connectionID, received, pawnNetObjectID, listClaim ).has_value() );
    for ( uint32 serverTick = 11; serverTick < 60; ++serverTick )
    {
        fixture._server.beginTick( serverTick );
        fixture._server.accumulateInputBudget( 1.0f / 30.0f );
        SW_EXPECT_FALSE( fixture._server.popNextIntent( fixture._connectionID, received, pawnNetObjectID, listClaim ).has_value() );
    }
    SW_REQUIRE_TRUE( fixture._client.sendIntent( 2, ReplicationIntentTestFixture::makeIntent(), {} ) );
    fixture.pollUntilDelivered();
    const sw::optional<uint32> tick = fixture._server.popNextIntent( fixture._connectionID, received, pawnNetObjectID, listClaim );
    SW_REQUIRE_TRUE( tick.has_value() );
    SW_EXPECT_EQUAL( 2u, *tick );
}

/**
 * @brief [ReplicationIntentTest] 깨진 의도는 되풀이 입력으로 남지 않고, 한 연결이 거듭 보내면 서버가 그 연결을 끊는다
 * @details 음성 대조: 깨진 바이트를 `_lastInput` 에 두면 새 입력이 없는 틱마다 같은 경고가 나고, 횟수를 세지 않으면 연결이 그대로 남는다.
 */
SW_TEST_CASE( ReplicationIntentTest, RepeatedMalformedIntentsDisconnect )
{
    ReplicationIntentTestFixture fixture;
    const uint8              arrGarbage[]{ 0xFF };
    fixture._server.beginTick( 10 );
    ControlIntent         received;
    bool                  bExact = false;
    vector<MeleeHitClaim> listClaim;
    SW_EXPECT_LOG( "ReplicationServer.ReplicationServerConnectionSentMalformed" ); // 연결마다 처음 한 번만 남긴다
    SW_EXPECT_LOG( "ReplicationServer.MalformedIntentDisconnect" );
    for ( uint32 tick = 1; tick <= ReplicationServer::kMaxMalformedIntentCount; ++tick )
    {
        SW_REQUIRE_TRUE( ReplicationClientTestAccess::sendInput( fixture._client, tick, span<const uint8>{ arrGarbage, sizeof( arrGarbage ) } ) );
        fixture.pollUntilDelivered();
        SW_EXPECT_FALSE( ReplicationServerTestAccess::popIntent( fixture._server, fixture._connectionID, tick, received, bExact, listClaim ) );
        if ( tick == 1 )
        {
            // 새 입력이 없는 다음 틱은 깨진 바이트를 되풀이하지 않는다(받은 입력이 없는 것과 같다).
            SW_EXPECT_FALSE( ReplicationServerTestAccess::popIntent( fixture._server, fixture._connectionID, tick, received, bExact, listClaim ) );
        }
    }
    SW_EXPECT_TRUE( fixture._cluster.getServer().getConnectionState( fixture._connectionID ) != NetConnectionState::Connected );
}

/**
 * @brief [ReplicationIntentTest] 주장은 부른 쪽 목록에 그 자리에서 채운다. 연결마다 틱마다 부르는 길이라 새 목록을 할당하지 않는다.
 * @details 음성 대조: 지역 목록에 읽어 옮겨 넣으면 두 번째 꺼내기에서 목록의 저장소 주소가 바뀐다.
 */
SW_TEST_CASE( ReplicationIntentTest, ClaimListStorageIsReusedAcrossPops )
{
    ReplicationIntentTestFixture fixture;
    vector<MeleeHitClaim>    listSentClaim;
    listSentClaim.push_back( MeleeHitClaim{ 1, 7 } );
    listSentClaim.push_back( MeleeHitClaim{ 1, 9 } );
    SW_REQUIRE_TRUE( fixture._client.sendIntent( 1, ReplicationIntentTestFixture::makeIntent(), listSentClaim ) );
    SW_REQUIRE_TRUE( fixture._client.sendIntent( 2, ReplicationIntentTestFixture::makeIntent(), listSentClaim ) );
    fixture.pollUntilDelivered();
    fixture._server.beginTick( 10 );
    ControlIntent         received;
    bool                  bExact = false;
    vector<MeleeHitClaim> listClaim;
    SW_REQUIRE_TRUE( ReplicationServerTestAccess::popIntent( fixture._server, fixture._connectionID, 1, received, bExact, listClaim ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listClaim.size() );
    const MeleeHitClaim* const pStorage = listClaim.data();
    SW_REQUIRE_TRUE( ReplicationServerTestAccess::popIntent( fixture._server, fixture._connectionID, 2, received, bExact, listClaim ) );
    SW_EXPECT_TRUE( bExact );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listClaim.size() );
    SW_EXPECT_TRUE( listClaim.data() == pStorage );
}

/** @brief [ReplicationIntentTest] 주장이 중간에 끊긴 입력은 거절하고, 앞서 읽은 주장을 목록에 남기지 않는다. */
SW_TEST_CASE( ReplicationIntentTest, TruncatedClaimsLeaveNoPartialClaims )
{
    ReplicationIntentTestFixture fixture;
    BitWriter                writer;
    SW_REQUIRE_TRUE( ReplicationIntentTestFixture::makeIntent().write( writer ) );
    writer.writeVarUint( 2u ); // 둘이라 적고 하나만 싣는다
    MeleeHitClaim{ 1, 7 }.write( writer );
    SW_REQUIRE_TRUE( ReplicationClientTestAccess::sendInput( fixture._client, 1, span<const uint8>{ writer.getBytes().data(), static_cast<size_t>( writer.getByteCount() ) } ) );
    fixture.pollUntilDelivered();
    fixture._server.beginTick( 10 );
    ControlIntent         received;
    bool                  bExact = false;
    vector<MeleeHitClaim> listClaim;
    listClaim.push_back( MeleeHitClaim{ 3, 11 } ); // 지난 틱에 꺼낸 주장
    SW_EXPECT_LOG( "ReplicationServer.ReplicationServerConnectionSentMalformedClaims" );
    SW_EXPECT_FALSE( ReplicationServerTestAccess::popIntent( fixture._server, fixture._connectionID, 1, received, bExact, listClaim ) );
    SW_EXPECT_TRUE( listClaim.empty() );
}

SW_TEST_FILE_END()
