// PairedAnimationNetStateTest — 페어드 애니메이션 세션 상태의 바이트는 칸 선언(`PairedAnimationSessionStateBody`)이 정한다.
// 왕복하면 경로 · 역할 번호 · 스냅숏이 같고, 빈 경로 · 너무 긴 경로 · 잘린 바이트는 쓰지도 읽지도 않는다(nogpu, 에셋 없음).
#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetPairedAnimation/PairedAnimationReplicationServer.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestPairedAnimationNetState )

using namespace sw;

/** @brief [PairedAnimationNetStateTest] 세션 상태가 같은 값으로 돌아오고, 빈 경로 · 너무 긴 경로는 쓰지 않으며, 잘린 바이트는 읽지 않는다. */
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

    PairedAnimationSessionStateBody longPath = body;
    longPath._assetPath.assign( static_cast<size_t>( PairedAnimationSessionStateBody::kMaxAssetPathBytes ) + 1, 'a' );
    test::NetBodyTestUtil::expectWriteRefused<Message::Table::MessageOf<NetPairedAnimationSessionStateMessage>>( longPath );

    // 스냅숏도 칸 선언이다 — 시각이 유한하지 않으면 바이트를 내지 않는다.
    PairedAnimationSessionSnapshot brokenTime = sent._snapshot;
    brokenTime._anchorTime                    = std::numeric_limits<float32>::quiet_NaN();
    vector<uint8> snapshotBytes;
    SW_EXPECT_FALSE( brokenTime.writeBytes( snapshotBytes ) );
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

/** @brief [PairedAnimationNetStateTest] 역할 수에 상한이 없다 — 예전 상한(역할 64, 스냅숏 2048 바이트)을 넘는 세션도 메시지 하나로 왕복한다. */
SW_TEST_CASE( PairedAnimationNetStateTest, MoreRolesThanTheOldCapRoundTrip )
{
    constexpr size_t        kRoleCount = 1000;
    PairedAnimationNetState sent;
    sent._assetPath           = "Character/Paired/Takedown.pairedanim.json";
    sent._snapshot._sessionID = 9;
    for ( size_t index = 0; index < kRoleCount; ++index )
    {
        sent._listRoleNetID.push_back( NetObjectID{ index + 1 } );
        PairedAnimationRoleSnapshot role;
        role._phase           = PairedAnimationRolePhase::Playing;
        role._entryAnchorTime = static_cast<float32>( index );
        sent._snapshot._listRole.push_back( role );
    }
    PairedAnimationSessionStateBody body;
    SW_REQUIRE_TRUE( sent.tryMakeBody( body ) );
    SW_EXPECT_TRUE( body._snapshotBytes.size() > size_t{ 2048 } );
    using StateMessage        = NetPairedAnimationMessage::Table::MessageOf<NetPairedAnimationSessionStateMessage>;
    const vector<uint8> bytes = test::NetBodyTestUtil::write<StateMessage>( body );
    PairedAnimationSessionStateBody receivedBody;
    SW_REQUIRE_TRUE( test::NetBodyTestUtil::read<StateMessage>( bytes, bytes.size(), receivedBody ) );
    PairedAnimationNetState received;
    SW_REQUIRE_TRUE( PairedAnimationNetState::tryFromBody( receivedBody, received ) );
    SW_EXPECT_TRUE( received._listRoleNetID == sent._listRoleNetID );
    SW_REQUIRE_EQUAL( kRoleCount, received._snapshot._listRole.size() );
    SW_EXPECT_EQUAL( 999.0f, received._snapshot._listRole.back()._entryAnchorTime );
}

SW_TEST_FILE_END()
