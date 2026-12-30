#include "pch.h"

#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Moderation/SessionKickServer.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Message/NetMessageRouter.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/LoopbackCluster.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestSessionKickServer )

// 허브 세션 투표 추방을 루프백으로 잇는다 — 요청 → 과반 → 사유 알림 → 재입장 거절. 연결 i 의 계정은 1000 + i 다.

using namespace sw;

namespace
{
    /** @struct SessionKickServerTestAccess @brief `SessionKickServer` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SessionKickServerTestAccess
    {
        static constexpr const utf8* kPeersField = "_pPeers";
        static constexpr const utf8* kBallotField = "_ballot";
        static constexpr const utf8* kGetMemberCount = "getMemberCount";

        static bool  isOpen( const SessionKickServer& self ) { return test::ReflectedFieldRead::readReference<INetPeers*>( self, kPeersField ) != nullptr; }
        static bool  isBanned( const SessionKickServer& self, AccountID accountID ) { return test::ReflectedFieldRead::readReference<VoteKickState>( self, kBallotField ).isBanned( accountID ); }
        static int32 getMemberCount( const SessionKickServer& self ) { return test::ReflectedMethod<int32()>::call( self, kGetMemberCount ); }
    };

    constexpr int32     kClientCount = 3;
    constexpr AccountID kFirstAccount{ 1000 };
    constexpr int32     kTargetIndex = 2; ///< 마지막에 들어온 사람이 대상이다

    struct SessionKickFixture
    {
        test::LoopbackCluster _cluster{ 41u };
        NetMessageRouter      _serverRouter;
        NetMessageRouter      _arrClientRouter[kClientCount];
        SessionKickServer  _server;
        SessionKickClient  _arrClient[kClientCount];

        explicit SessionKickFixture( int32 minVoteCount )
        {
            const NetEndpointDesc settings;
            (void)_cluster.addEndpoint( 4700, settings );
            for ( int32 index = 0; index < kClientCount; ++index )
            {
                (void)_cluster.addEndpoint( static_cast<uint16>( 4800 + index ), settings );
            }
            SW_EXPECT_TRUE( _cluster.connectClients( 60 ) );
            for ( int32 index = 0; index < kClientCount; ++index )
            {
                _arrClient[index].open( _arrClientRouter[index] );
            }
            SW_EXPECT_TRUE( _server.open( _cluster.getServer(), _serverRouter, minVoteCount, 8 ) );
        }

        int32 getConnectionID( int32 index ) { return _cluster.getClient( index ).getClientIndex().value(); }

        static AccountID getAccountID( int32 index ) { return kFirstAccount + static_cast<AccountID>( index ); }

        bool accept( int32 index ) { return _server.accept( getConnectionID( index ), getAccountID( index ) ); }

        /** @brief @p voterIndex 가 자기 명단의 @p memberIndex 번째를 내보내 달라고 청합니다. */
        bool request( int32 voterIndex, int32 memberIndex, KickReason reason ) { return _arrClient[voterIndex].request( _cluster.getClient( voterIndex ), memberIndex, reason ); }

        void run()
        {
            for ( int32 step = 0; step < 30; ++step )
            {
                _cluster.step();
                (void)_serverRouter.poll( _cluster.getServer() );
                for ( int32 index = 0; index < kClientCount; ++index )
                {
                    (void)_arrClientRouter[index].poll( _cluster.getClient( index ) );
                }
            }
        }

        void acceptEveryClient()
        {
            for ( int32 index = 0; index < kClientCount; ++index )
            {
                SW_EXPECT_TRUE( accept( index ) );
            }
            run();
        }
    };
} // namespace

/** @brief [SessionKickServerTest] 한 표로는 남고 두 표면 사유를 알리고 내보내며, 방에 사람이 있는 동안 그 계정은 다시 들이지 않는다. 방이 비면 차단도 사라진다. */
SW_TEST_CASE( SessionKickServerTest, MajorityRemovesWithReasonAndRefusesRejoin )
{
    SessionKickFixture fixture( 2 );
    fixture.acceptEveryClient();
    SW_REQUIRE_EQUAL( 2, fixture._arrClient[0].getMemberCount() );
    const int32 targetConnectionID = fixture.getConnectionID( kTargetIndex ); // 내보낸 뒤에는 클라이언트의 연결 번호가 없다

    SW_REQUIRE_TRUE( fixture.request( 0, 1, KickReason::Abuse ) );
    fixture.run();
    SW_EXPECT_FALSE( SessionKickServerTestAccess::isBanned( fixture._server, SessionKickFixture::getAccountID( kTargetIndex ) ) );
    SW_EXPECT_EQUAL( 0, fixture._arrClient[kTargetIndex].getRemovedCount() );

    SW_REQUIRE_TRUE( fixture.request( 1, 1, KickReason::Abuse ) );
    fixture.run();
    SW_EXPECT_TRUE( SessionKickServerTestAccess::isBanned( fixture._server, SessionKickFixture::getAccountID( kTargetIndex ) ) );
    SW_EXPECT_EQUAL( 1, fixture._arrClient[kTargetIndex].getRemovedCount() );
    SW_EXPECT_TRUE( fixture._arrClient[kTargetIndex].getRemovedReason() == KickReason::Abuse );
    SW_EXPECT_TRUE( fixture._arrClient[kTargetIndex].consumeRemoval() );
    SW_EXPECT_FALSE( fixture._arrClient[kTargetIndex].consumeRemoval() );

    fixture._server.leave( targetConnectionID );
    SW_EXPECT_FALSE( fixture._server.accept( targetConnectionID, SessionKickFixture::getAccountID( kTargetIndex ) ) );
    SW_EXPECT_EQUAL( 2, SessionKickServerTestAccess::getMemberCount( fixture._server ) );

    fixture._server.leave( fixture.getConnectionID( 0 ) );
    fixture._server.leave( fixture.getConnectionID( 1 ) );
    SW_EXPECT_FALSE( SessionKickServerTestAccess::isBanned( fixture._server, SessionKickFixture::getAccountID( kTargetIndex ) ) );
}

/** @brief [SessionKickServerTest] 사유 없는 요청은 표가 아니고, 떠난 사람의 표는 남지 않는다. */
SW_TEST_CASE( SessionKickServerTest, NoReasonAndDepartedVotesDoNotCount )
{
    SessionKickFixture fixture( 2 );
    fixture.acceptEveryClient();

    SW_REQUIRE_TRUE( fixture.request( 0, 1, KickReason::None ) );
    SW_REQUIRE_TRUE( fixture.request( 1, 1, KickReason::None ) );
    fixture.run();
    SW_EXPECT_FALSE( SessionKickServerTestAccess::isBanned( fixture._server, SessionKickFixture::getAccountID( kTargetIndex ) ) );

    SW_REQUIRE_TRUE( fixture.request( 0, 1, KickReason::Idle ) );
    fixture.run();
    fixture._server.leave( fixture.getConnectionID( 0 ) );
    SW_EXPECT_TRUE( fixture.accept( 0 ) ); // 다시 들어온 사람은 명단 끝이라 다른 사람의 0 번이 대상이 된다
    fixture.run();
    SW_REQUIRE_TRUE( fixture.request( 1, 0, KickReason::Idle ) );
    fixture.run();
    SW_EXPECT_FALSE( SessionKickServerTestAccess::isBanned( fixture._server, SessionKickFixture::getAccountID( kTargetIndex ) ) );
}

/** @brief [SessionKickServerTest] 방장의 요청은 한 표로 내보내고, 방장 아닌 사람의 요청은 표 하나다. */
SW_TEST_CASE( SessionKickServerTest, OwnerRemovesAloneOthersOnlyVote )
{
    struct OwnerCheck
    {
        AccountID _ownerID{ kInvalidAccountID };

        bool isOwner( AccountID callerID, AccountID /*targetID*/ ) const { return callerID == _ownerID; }
    };

    SessionKickFixture       fixture( 2 );
    const OwnerCheck owner{ SessionKickFixture::getAccountID( 0 ) };
    fixture._server.setOwnerCheck( SW_DELEGATE_METHOD( Delegate<bool( AccountID, AccountID )>, &OwnerCheck::isOwner, &owner ) );
    fixture.acceptEveryClient();

    SW_REQUIRE_TRUE( fixture.request( 1, 1, KickReason::Abuse ) );
    fixture.run();
    SW_EXPECT_FALSE( SessionKickServerTestAccess::isBanned( fixture._server, SessionKickFixture::getAccountID( kTargetIndex ) ) );

    SW_REQUIRE_TRUE( fixture.request( 0, 1, KickReason::Abuse ) );
    fixture.run();
    SW_EXPECT_TRUE( SessionKickServerTestAccess::isBanned( fixture._server, SessionKickFixture::getAccountID( kTargetIndex ) ) );
    SW_EXPECT_TRUE( fixture._arrClient[kTargetIndex].getRemovedReason() == KickReason::Abuse );
}

/** @brief [SessionKickServerTest] 하한 0 은 추방을 쓰지 않는 게임이다 — 세지도 거절하지도 않는다. */
SW_TEST_CASE( SessionKickServerTest, ZeroFloorTurnsItOff )
{
    SessionKickFixture fixture( 0 );
    SW_EXPECT_FALSE( SessionKickServerTestAccess::isOpen( fixture._server ) );
    SW_EXPECT_TRUE( fixture.accept( 0 ) );
    SW_EXPECT_EQUAL( 0, SessionKickServerTestAccess::getMemberCount( fixture._server ) );
}

SW_TEST_FILE_END()
