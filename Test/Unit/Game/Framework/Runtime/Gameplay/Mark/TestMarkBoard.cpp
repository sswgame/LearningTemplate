// MarkBoardTest: 표식 규칙(수명 · 상한 · 도배 제한 · 같은 자리 거두기, nogpu).
#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Mark/MarkBoard.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestMarkBoard )

using namespace sw;

namespace
{
    /** @brief 도배 제한(0.5 초)을 넘길 만큼 흘립니다. */
    void passCooldown( MarkBoard& board )
    {
        (void)board.advance( GameSeconds{ 1.0f } );
    }
} // namespace

/** @brief [MarkBoardTest] 도배 간격 안의 누름은 거절하고, 상한을 넘으면 가장 오래된 것을 거둔다 */
SW_TEST_CASE( MarkBoardTest, RefusesTooSoonAndKeepsNewest )
{
    MarkRules rules;
    rules._maxMarks = 2;
    MarkBoard board;
    SW_EXPECT_TRUE( board.place( MarkKind::Enemy, float3{ 0.0f, 0.0f, 0.0f }, rules ) == MarkResult::Placed );
    SW_EXPECT_TRUE( board.place( MarkKind::Danger, float3{ 9.0f, 0.0f, 0.0f }, rules ) == MarkResult::TooSoon );
    passCooldown( board );
    SW_EXPECT_TRUE( board.place( MarkKind::Danger, float3{ 9.0f, 0.0f, 0.0f }, rules ) == MarkResult::Placed );
    passCooldown( board );
    SW_EXPECT_TRUE( board.place( MarkKind::Move, float3{ 18.0f, 0.0f, 0.0f }, rules ) == MarkResult::Placed );
    SW_REQUIRE_TRUE( board.getMarks().size() == 2 );
    SW_EXPECT_TRUE( board.getMarks().front()._kind == MarkKind::Danger );
}

/** @brief [MarkBoardTest] 같은 자리의 같은 종류는 거두고, 다른 종류는 따로 선다 */
SW_TEST_CASE( MarkBoardTest, SameKindAtSameSpotTogglesOff )
{
    const MarkRules rules;
    MarkBoard       board;
    SW_EXPECT_TRUE( board.place( MarkKind::Move, float3{ 0.0f, 0.0f, 0.0f }, rules ) == MarkResult::Placed );
    passCooldown( board );
    SW_EXPECT_TRUE( board.place( MarkKind::Enemy, float3{ 0.5f, 0.0f, 0.0f }, rules ) == MarkResult::Placed );
    passCooldown( board );
    SW_EXPECT_TRUE( board.place( MarkKind::Move, float3{ 1.0f, 0.0f, 0.0f }, rules ) == MarkResult::Removed );
    SW_REQUIRE_TRUE( board.getMarks().size() == 1 );
    SW_EXPECT_TRUE( board.getMarks().front()._kind == MarkKind::Enemy );
}

/** @brief [MarkBoardTest] 수명이 지나면 사라지고 그때만 바뀌었다고 알린다 */
SW_TEST_CASE( MarkBoardTest, ExpiresAfterLifetime )
{
    const MarkRules rules; // 수명 10 초
    MarkBoard       board;
    SW_EXPECT_TRUE( board.place( MarkKind::Help, float3{ 0.0f, 0.0f, 0.0f }, rules ) == MarkResult::Placed );
    SW_EXPECT_FALSE( board.advance( GameSeconds{ 9.0f } ) );
    SW_EXPECT_TRUE( board.advance( GameSeconds{ 2.0f } ) );
    SW_EXPECT_TRUE( board.getMarks().empty() );
}

SW_TEST_FILE_END()
