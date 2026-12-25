#include "pch.h"

#include "Game/Framework/Runtime/Online/Moderation/VoteKickState.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestVoteKickState )

using namespace sw;

/** @brief [KickBallotTest] 대상을 뺀 투표권자의 과반이어야 통과하고, 최소 표 수가 1 로 적혀도 한 사람은 내보내지 못한다 */
SW_TEST_CASE( KickBallotTest, NeedsMajorityAndAtLeastTwoVotes )
{
    VoteKickState alone;
    SW_EXPECT_FALSE( alone.cast( 1, 9, 1, 1 ) );
    VoteKickState ballot;
    SW_EXPECT_FALSE( ballot.cast( 1, 9, 4, 2 ) );
    SW_EXPECT_FALSE( ballot.cast( 2, 9, 4, 2 ) );
    SW_EXPECT_TRUE( ballot.cast( 3, 9, 4, 2 ) );
}

/** @brief [KickBallotTest] 한 사람의 표는 하나라 다시 던지면 옮겨 가고, 떠난 사람의 표와 그를 겨눈 표는 사라진다 */
SW_TEST_CASE( KickBallotTest, RevoteMovesTheVoteAndLeaverVotesAreDropped )
{
    VoteKickState ballot;
    SW_EXPECT_FALSE( ballot.cast( 1, 9, 3, 2 ) );
    SW_EXPECT_FALSE( ballot.cast( 1, 8, 3, 2 ) );
    SW_EXPECT_FALSE( ballot.cast( 2, 9, 3, 2 ) ); // 1 의 표는 8 로 옮겨 갔다
    ballot.removeVote( 2 );
    ballot.removeVote( 8 );
    SW_EXPECT_TRUE( ballot._listVote.empty() );
}

/** @brief [KickBallotTest] 차단 목록은 설정한 크기를 넘지 않고 가장 오래된 것부터 지운다 */
SW_TEST_CASE( KickBallotTest, BanListKeepsTheNewestWithinTheLimit )
{
    VoteKickState ballot;
    ballot.ban( 1, 2 );
    ballot.ban( 2, 2 );
    ballot.ban( 2, 2 );
    SW_EXPECT_EQUAL( size_t( 2 ), ballot._listBannedID.size() );
    ballot.ban( 3, 2 );
    SW_EXPECT_FALSE( ballot.isBanned( 1 ) );
    SW_EXPECT_TRUE( ballot.isBanned( 2 ) );
    SW_EXPECT_TRUE( ballot.isBanned( 3 ) );
}

SW_TEST_FILE_END()
