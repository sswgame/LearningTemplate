// JoinedLobbyTest — 내 로비 모델: 내 계정이 든 스냅숏이 내 로비가 되고, 빠진 스냅숏이 로비를 비운다. 내보낸 사유가 있으면 한 번만 꺼내진다. 클라이언트 없이 응답 길로 값을 넣는다(nogpu).
#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/JoinedLobby.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchmakingProtocol.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestJoinedLobby )

using namespace sw;

namespace
{
    struct JoinedLobbyTestUtil
    {
        static constexpr AccountID kMyID    = 10;
        static constexpr AccountID kOtherID = 20;

        /** @brief 방장 @p kOtherID 의 로비 @p lobbyID 에 대한 답입니다. @p bJoined 면 나도 멤버입니다. */
        static OnlineResult<MatchmakingLobbyReply> makeReply( uint64 lobbyID, bool bJoined, KickReason removedReason = KickReason::None )
        {
            OnlineResult<MatchmakingLobbyReply> result;
            LobbySnapshot&                      lobby = result._reply._lobby;
            lobby._lobbyID                            = lobbyID;
            lobby._removedReason                      = removedReason;
            LobbyMember member;
            member._accountID = kOtherID;
            lobby._listMember.push_back( member );
            member._accountID = kMyID;
            if ( bJoined )
                lobby._listMember.push_back( member );
            return result;
        }
    };
    using Util = JoinedLobbyTestUtil;
} // namespace

/** @brief [JoinedLobbyTest] 내 계정이 든 답이 내 로비가 되고, 내보낸 답은 로비를 비우고 사유를 한 번만 꺼내 준다. 다시 들어가면 사유가 지워진다 */
SW_TEST_CASE( JoinedLobbyTest, RemovalEmptiesTheLobbyAndIsConsumedOnce )
{
    JoinedLobby model;
    model.setAccountID( Util::kMyID );
    model.onLobbyReply( Util::makeReply( 7, true ) );
    SW_EXPECT_EQUAL( uint64( 7 ), model.getLobby()._lobbyID );
    SW_EXPECT_FALSE( model.consumeRemoval() );

    const uint64 revisionBefore = model.getRevision();
    model.onLobbyReply( Util::makeReply( 7, false, KickReason::Idle ) );
    SW_EXPECT_TRUE( model.getLobby()._listMember.empty() );
    SW_EXPECT_TRUE( model.getRemovedReason() == KickReason::Idle );
    SW_EXPECT_TRUE( model.getRevision() > revisionBefore );
    SW_EXPECT_TRUE( model.consumeRemoval() );
    SW_EXPECT_FALSE( model.consumeRemoval() );
    SW_EXPECT_TRUE( model.getRemovedReason() == KickReason::Idle ); // 사유는 남는다

    model.onLobbyReply( Util::makeReply( 8, true ) );
    SW_EXPECT_TRUE( model.getRemovedReason() == KickReason::None );
}

/** @brief [JoinedLobbyTest] 스스로 나간 것은 내보냄으로 알리지 않고, 앞서 떠난 로비의 늦은 스냅숏은 지금 로비를 비우지 않는다 */
SW_TEST_CASE( JoinedLobbyTest, LateSnapshotOfAnotherLobbyIsIgnored )
{
    JoinedLobby model;
    model.setAccountID( Util::kMyID );
    model.onLobbyReply( Util::makeReply( 7, true ) );
    model.onLobbyReply( Util::makeReply( 7, false ) );
    SW_EXPECT_TRUE( model.getLobby()._listMember.empty() );
    SW_EXPECT_FALSE( model.consumeRemoval() );

    model.onLobbyReply( Util::makeReply( 8, true ) );
    model.onLobbyReply( Util::makeReply( 7, false, KickReason::Abuse ) );
    SW_EXPECT_EQUAL( uint64( 8 ), model.getLobby()._lobbyID );
    SW_EXPECT_FALSE( model.consumeRemoval() );
}

/** @brief [JoinedLobbyTest] 로그인 전의 스냅숏은 받지 않는다. 같은 계정을 다시 알리면 로비가 남고, 다른 계정이면 비운다 */
SW_TEST_CASE( JoinedLobbyTest, AnotherAccountStartsWithoutALobby )
{
    JoinedLobby model;
    model.onLobbyReply( Util::makeReply( 7, true ) );
    SW_EXPECT_TRUE( model.getLobby()._listMember.empty() );

    model.setAccountID( Util::kMyID );
    model.onLobbyReply( Util::makeReply( 7, true ) );
    model.setAccountID( Util::kMyID );
    SW_EXPECT_EQUAL( uint64( 7 ), model.getLobby()._lobbyID );

    model.setAccountID( 30 );
    SW_EXPECT_TRUE( model.getLobby()._listMember.empty() );
    model.onLobbyReply( Util::makeReply( 7, true ) ); // 앞 계정의 늦은 답
    SW_EXPECT_TRUE( model.getLobby()._listMember.empty() );
}

/** @brief [JoinedLobbyTest] 거절은 지금 로비를 두고 결과만 남기며 화면이 다시 그리게 한다 */
SW_TEST_CASE( JoinedLobbyTest, RefusalKeepsTheLobby )
{
    JoinedLobby model;
    model.setAccountID( Util::kMyID );
    model.onLobbyReply( Util::makeReply( 7, true ) );
    const uint64 revisionBefore = model.getRevision();

    OnlineResult<MatchmakingLobbyReply> refused;
    refused._errorCode = OnlineError::kUnavailable;
    model.onLobbyReply( refused );
    SW_EXPECT_TRUE( model.getLastResult().isFailed() );
    SW_EXPECT_EQUAL( uint64( 7 ), model.getLobby()._lobbyID );
    SW_EXPECT_TRUE( model.getRevision() > revisionBefore );
}

SW_TEST_FILE_END()
