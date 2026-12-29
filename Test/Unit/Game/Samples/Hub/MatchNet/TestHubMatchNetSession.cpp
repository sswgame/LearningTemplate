// HubMatchNetSessionTest — 레이드의 원격 조작은 보낸 연결의 자리로만 공격대원을 정하고, 자리 없는 연결 · 떠난 연결 · 상한을 넘는 조작은 버린다(nogpu, 루프백 포트 0).
#include "pch.h"

#define SW_TEST_INTERNAL // 세션을 직접 세우느라 엔진 서비스(`AssetComposition`)를 찾는다
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Compose/AssetComposition.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"
#include "Engine/System/Config/Network/ServerConfig.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Samples/Hub/MatchNet/HubMatchNetSession.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/Session/LoopbackServerConfig.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"
#include "Unit/Engine/Network/Session/NetSessionSubsystemTestAccess.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestHubMatchNetSession )

using namespace sw;

namespace
{
    constexpr size_t kMemberCount = 4; ///< 공격대원 수. 0 번은 호스트다

    /** @brief 연결 @p connectionID 가 스킬 칸 @p skill 을 누른 조작을 보낸 것처럼 넣습니다. */
    void receiveSkill( HubMatchNetSession& link, int32 connectionID, uint8 skill )
    {
        NetMessageContext context;
        context._connectionID = connectionID;
        BossRaidMemberInput input;
        input._skill = skill;
        SW_EXPECT_TRUE( link.receive( NetMessageKey<HubMatchNetRaidInputMessage>{}, context, input ) == NetHandleResult::Handled );
    }
} // namespace

/** @brief [HubMatchNetSessionTest] 자기장 본문은 그대로 돌아오고 잘린 바이트 · 남는 바이트를 거절하며, 음수 반지름 · 단계 상한 초과 · 유한하지 않은 자리는 쓰지도 읽지도 않는다 */
SW_TEST_CASE( HubMatchNetSessionTest, ZoneBodyIsStrict )
{
    using Util = test::NetBodyTestUtil;

    BattleRoyaleZoneState state;
    state._phaseIndex = 2;
    state._stage      = BattleRoyaleZonePhase::Shrinking;
    state._center     = float2{ 450.0f, 512.5f };
    state._radius     = 100.0f;
    state._nextRadius = 50.0f;
    Util::expectStrict<HubMatchNetMessage::Table::MessageOf<HubMatchNetZoneMessage>>( state );

    SW_EXPECT_LOG( "Net.MessageBodyOutOfRange" );
    BattleRoyaleZoneState negative = state;
    negative._radius               = -1.0f;
    Util::expectWriteRefused<HubMatchNetMessage::Table::MessageOf<HubMatchNetZoneMessage>>( negative );
    BattleRoyaleZoneState late = state;
    late._phaseIndex           = 2000;
    Util::expectWriteRefused<HubMatchNetMessage::Table::MessageOf<HubMatchNetZoneMessage>>( late );
    BattleRoyaleZoneState nowhere = state;
    nowhere._center._x            = std::numeric_limits<float32>::infinity();
    Util::expectWriteRefused<HubMatchNetMessage::Table::MessageOf<HubMatchNetZoneMessage>>( nowhere );
}

/** @brief [HubMatchNetSessionTest] 원격 연결은 호스트(0)를 뺀 빈 공격대원을 차례로 맡고, 조작은 보낸 연결의 공격대원에만 실린다. 자리가 없는 연결의 조작은 버린다 */
SW_TEST_CASE( HubMatchNetSessionTest, RaidInputGoesToTheSeatOfItsConnection )
{
    NetSessionSubsystem session{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    session.setRunWireContent( NetSessionWireContent{} );
    ServerConfig     config = test::LoopbackServerConfig::make();
    NetSessionParams params;
    SW_REQUIRE_TRUE( NetSessionSubsystemTestAccess::tryMakeServerParams( session, config, params ) );
    SW_REQUIRE_TRUE( session.initialize( params ) );
    SW_REQUIRE_TRUE( session.startListening() );
    SubsystemCollection scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed<NetSessionSubsystem>( &session ) );
    game::ScopedGameScope scopedScope( scope );

    HubMatchNetSession link;
    SW_REQUIRE_TRUE( link.open() );
    vector<HubMatchNetSession::RaidMemberInput> listInput;
    session.getPeers().setInWorld( 0, true );
    session.getPeers().setInWorld( 1, true );
    receiveSkill( link, 1, 1 ); // 아직 판을 받지 못해 자리가 없다
    link.takeRaidInputs( listInput );
    SW_EXPECT_TRUE( listInput.empty() );

    link.sendRaid( BossRaidSnapshot{}, vector<uint32>( kMemberCount, 0u ), false );
    SW_EXPECT_FALSE( link.isRaidMemberSeated( 0 ) ); // 호스트 몫
    SW_EXPECT_TRUE( link.isRaidMemberSeated( 1 ) && link.isRaidMemberSeated( 2 ) );
    SW_EXPECT_FALSE( link.isRaidMemberSeated( 3 ) );

    session.getPeers().setInWorld( 2, true );
    session.getPeers().setInWorld( 3, true );
    link.sendRaid( BossRaidSnapshot{}, vector<uint32>( kMemberCount, 0u ), false );
    SW_EXPECT_TRUE( link.isRaidMemberSeated( 3 ) );
    receiveSkill( link, 1, 5 );
    receiveSkill( link, 3, 6 ); // 자리가 다 찼다 — 구경만 한다
    receiveSkill( link, 0, 7 );
    link.takeRaidInputs( listInput );
    SW_REQUIRE_EQUAL( 2u, listInput.size() );
    SW_EXPECT_TRUE( listInput[0]._member == 2 && listInput[0]._input._skill == 5 );
    SW_EXPECT_TRUE( listInput[1]._member == 1 && listInput[1]._input._skill == 7 );

    link.close();
    session.shutdown();
}

/** @brief [HubMatchNetSessionTest] 떠난 연결은 자리를 비우고 꺼내지 않은 조작도 함께 사라지며, 남은 사람의 자리는 그대로이고 빈 자리는 다음 사람이 맡는다. 대기 조작은 상한까지만 쌓인다 */
SW_TEST_CASE( HubMatchNetSessionTest, LeavingFreesTheRaidSeatAndPendingInputIsBounded )
{
    constexpr size_t kMaxPending = 64; ///< `HubMatchNetSession.cpp` 의 `kMaxPendingRaidInput`

    NetSessionSubsystem session{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    session.setRunWireContent( NetSessionWireContent{} );
    ServerConfig     config = test::LoopbackServerConfig::make();
    NetSessionParams params;
    SW_REQUIRE_TRUE( NetSessionSubsystemTestAccess::tryMakeServerParams( session, config, params ) );
    SW_REQUIRE_TRUE( session.initialize( params ) );
    SW_REQUIRE_TRUE( session.startListening() );
    SubsystemCollection scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed<NetSessionSubsystem>( &session ) );
    game::ScopedGameScope scopedScope( scope );

    HubMatchNetSession link;
    SW_REQUIRE_TRUE( link.open() );
    session.getPeers().setInWorld( 0, true );
    session.getPeers().setInWorld( 1, true );
    link.sendRaid( BossRaidSnapshot{}, vector<uint32>( kMemberCount, 0u ), false );

    receiveSkill( link, 0, 1 );
    receiveSkill( link, 1, 2 );
    session.getPeers().setInWorld( 0, false );
    link.onPeerLeftWorld( 0 );
    SW_EXPECT_FALSE( link.isRaidMemberSeated( 1 ) );
    vector<HubMatchNetSession::RaidMemberInput> listInput;
    link.takeRaidInputs( listInput );
    SW_REQUIRE_EQUAL( 1u, listInput.size() );
    SW_EXPECT_TRUE( listInput[0]._member == 2 && listInput[0]._input._skill == 2 );

    session.getPeers().setInWorld( 2, true );
    link.sendRaid( BossRaidSnapshot{}, vector<uint32>( kMemberCount, 0u ), false );
    receiveSkill( link, 2, 3 );
    receiveSkill( link, 1, 4 );
    link.takeRaidInputs( listInput );
    SW_REQUIRE_EQUAL( 2u, listInput.size() );
    SW_EXPECT_EQUAL( 1, listInput[0]._member );
    SW_EXPECT_EQUAL( 2, listInput[1]._member );

    for ( size_t count = 0; count < kMaxPending + 10; ++count )
    {
        receiveSkill( link, 1, 1 );
    }
    link.takeRaidInputs( listInput );
    SW_EXPECT_EQUAL( kMaxPending, listInput.size() );

    link.close();
    session.shutdown();
}

/** @brief [HubMatchNetSessionTest] 항해 선원의 조작은 보낸 연결과 함께 나오고, 떠난 선원은 꺼내지 않은 조작 대신 떠났다는 알림만 남긴다(남은 선원의 조작은 그대로) */
SW_TEST_CASE( HubMatchNetSessionTest, SeaInputKeepsItsConnection )
{
    HubMatchNetSession link;
    NetMessageContext  context;
    SeaCrewInput       input;
    input._walkX = 1.0f;
    for ( const int32 connectionID : { 0, 1 } )
    {
        context._connectionID = connectionID;
        SW_EXPECT_TRUE( link.receive( NetMessageKey<HubMatchNetSeaInputMessage>{}, context, input ) == NetHandleResult::Handled );
    }
    link.onPeerLeftWorld( 0 );
    vector<HubMatchNetSession::RemoteSeaInput> listInput;
    link.takeSeaInputs( listInput );
    SW_REQUIRE_EQUAL( 2u, listInput.size() );
    SW_EXPECT_TRUE( listInput[0]._connection == 1 && listInput[0]._bLeft == SW_FALSE && listInput[0]._input._walkX == 1.0f );
    SW_EXPECT_TRUE( listInput[1]._connection == 0 && listInput[1]._bLeft == SW_TRUE );
}

/** @brief [HubMatchNetSessionTest] 첫 조작은 바로 올리고, 바뀐 조작은 50 ms 를 띄우고, 바뀌지 않은 조작도 1 초마다 다시 올린다. 넣지 못한 조작은 다음 걸음에 다시 올린다 */
SW_TEST_CASE( HubMatchNetSessionTest, InputIsPacedAndRefreshed )
{
    HubInputPacer pacer;
    SW_EXPECT_TRUE( pacer.isDue( false ) );
    pacer.markSent();
    SW_EXPECT_FALSE( pacer.isDue( true ) );
    pacer.advance( GameSeconds{ 0.06f } );
    SW_EXPECT_TRUE( pacer.isDue( true ) );
    SW_EXPECT_FALSE( pacer.isDue( false ) );
    pacer.advance( GameSeconds{ 0.95f } );
    SW_EXPECT_TRUE( pacer.isDue( false ) );
    pacer.advance( GameSeconds{ 0.01f } );
    SW_EXPECT_TRUE( pacer.isDue( false ) ); // 신뢰 창이 차 넣지 못했다
    pacer.markSent();
    SW_EXPECT_FALSE( pacer.isDue( false ) );
    pacer.reset();
    SW_EXPECT_TRUE( pacer.isDue( false ) );
}

SW_TEST_FILE_END()
