// PairedAnimationNetStateTest — 페어드 애니메이션 세션 상태의 바이트는 칸 선언(`PairedAnimationSessionStateBody`)이 정한다.
// 왕복하면 경로 · 역할 번호 · 스냅숏이 같고, 빈 경로 · 상한을 넘는 역할 수 · 잘린 바이트는 쓰지도 읽지도 않는다(nogpu, 에셋 없음).
#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetPairedAnimation/PairedAnimationReplicationServer.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"

SW_TEST_FILE_BEGIN( TestPairedAnimationNetState )

using namespace sw;

/** @brief [PairedAnimationNetStateTest] 세션 상태가 같은 값으로 돌아오고, 빈 경로 · 역할 수 상한 초과는 쓰지 않으며, 잘린 바이트는 읽지 않는다. */
SW_TEST_CASE( PairedAnimationNetStateTest, StateRoundTripsAndRejectsOverLimits )
{
    SW_EXPECT_LOG( "Net.MessageBodyOutOfRange" );
    using Message = NetPairedAnimationMessage;
    PairedAnimationNetState sent;
    sent._assetPath                 = "Character/Paired/Takedown.pairedanim.json";
    sent._listRoleNetID             = { 0x1122334455667788ull, 0, 42 };
    sent._snapshot._sessionID       = 9;
    sent._snapshot._anchorTime      = 0.75f;
    sent._snapshot._nextNotifyIndex = 2;
    PairedAnimationRoleSnapshot role;
    role._phase           = PairedAnimationRolePhase::Playing;
    role._entryAnchorTime = 0.25f;
    sent._snapshot._listRole.push_back( role );
    PairedAnimationSessionStateBody body;
    SW_REQUIRE_TRUE( sent.tryMakeBody( body ) );
    test::NetBodyTestUtil::expectStrict<Message::Table::MessageOf<NetPairedAnimationSessionStateMessage>>( body );
    test::NetBodyTestUtil::expectStrict<Message::Table::MessageOf<NetPairedAnimationSessionEndMessage>>( PairedAnimationSessionEndBody{ 9u } );

    PairedAnimationNetState received;
    SW_REQUIRE_TRUE( PairedAnimationNetState::tryFromBody( body, received ) );
    SW_EXPECT_TRUE( received._assetPath == sent._assetPath );
    SW_EXPECT_TRUE( received._listRoleNetID == sent._listRoleNetID );
    SW_EXPECT_EQUAL( uint32{ 9 }, received._snapshot._sessionID );
    SW_EXPECT_EQUAL( 0.75f, received._snapshot._anchorTime );
    SW_REQUIRE_EQUAL( size_t{ 1 }, received._snapshot._listRole.size() );
    SW_EXPECT_TRUE( received._snapshot._listRole[0]._phase == PairedAnimationRolePhase::Playing );

    PairedAnimationNetState noPath = sent;
    noPath._assetPath.clear();
    PairedAnimationSessionStateBody noPathBody;
    SW_EXPECT_FALSE( noPath.tryMakeBody( noPathBody ) );

    PairedAnimationSessionStateBody crowded = body;
    crowded._listRoleNetID.assign( static_cast<size_t>( PairedAnimationSessionStateBody::kMaxRoleCount ) + 1, NetObjectID{ 1 } );
    test::NetBodyTestUtil::expectWriteRefused<Message::Table::MessageOf<NetPairedAnimationSessionStateMessage>>( crowded );
    PairedAnimationSessionStateBody longPath = body;
    longPath._assetPath.assign( static_cast<size_t>( PairedAnimationSessionStateBody::kMaxAssetPathBytes ) + 1, 'a' );
    test::NetBodyTestUtil::expectWriteRefused<Message::Table::MessageOf<NetPairedAnimationSessionStateMessage>>( longPath );

    // 스냅숏도 칸 선언이다 — 역할 상한을 넘거나 시각이 유한하지 않으면 바이트를 내지 않는다.
    PairedAnimationSessionSnapshot crowdedSnapshot = sent._snapshot;
    crowdedSnapshot._listRole.resize( static_cast<size_t>( PairedAnimationSessionSnapshot::kMaxRoleCount ) + 1 );
    vector<uint8> snapshotBytes;
    SW_EXPECT_FALSE( crowdedSnapshot.writeBytes( snapshotBytes ) );
    SW_EXPECT_TRUE( snapshotBytes.empty() );

    // 깨진 스냅숏 · 스냅숏과 다른 세션 번호는 거절하고 비운다
    PairedAnimationSessionStateBody broken = body;
    broken._snapshotBytes.pop_back();
    PairedAnimationNetState cleared = sent;
    SW_EXPECT_FALSE( PairedAnimationNetState::tryFromBody( broken, cleared ) );
    SW_EXPECT_TRUE( cleared._assetPath.empty() );
    PairedAnimationSessionStateBody otherSession = body;
    otherSession._sessionID                      = 10;
    SW_EXPECT_FALSE( PairedAnimationNetState::tryFromBody( otherSession, cleared ) );
}

SW_TEST_FILE_END()
