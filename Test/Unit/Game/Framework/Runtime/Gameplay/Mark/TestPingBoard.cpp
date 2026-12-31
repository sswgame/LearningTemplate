// MarkBoardTest: 표식 규칙(수명 · 상한 · 도배 제한 · 같은 자리 거두기, nogpu).
#include "pch.h"

#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"

#include "Game/Framework/Runtime/Gameplay/Mark/PingBoard.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestPingBoard )

using namespace sw;

namespace
{
    /** @brief 도배 제한(0.5 초)을 넘길 만큼 흘립니다. */
    void passCooldown( PingBoard& board )
    {
        (void)board.advance( GameSeconds{ 1.0f } );
    }
} // namespace

/** @brief [MarkBoardTest] 도배 간격 안의 누름은 거절하고, 상한을 넘으면 가장 오래된 것을 거둔다 */
SW_TEST_CASE( MarkBoardTest, RefusesTooSoonAndKeepsNewest )
{
    MarkRules rules;
    rules._maxMarks = 2;
    PingBoard board;
    SW_EXPECT_TRUE( board.place( PingType::Enemy, float3{ 0.0f, 0.0f, 0.0f }, rules ) == MarkResult::Placed );
    SW_EXPECT_TRUE( board.place( PingType::Danger, float3{ 9.0f, 0.0f, 0.0f }, rules ) == MarkResult::TooSoon );
    passCooldown( board );
    SW_EXPECT_TRUE( board.place( PingType::Danger, float3{ 9.0f, 0.0f, 0.0f }, rules ) == MarkResult::Placed );
    passCooldown( board );
    SW_EXPECT_TRUE( board.place( PingType::Move, float3{ 18.0f, 0.0f, 0.0f }, rules ) == MarkResult::Placed );
    SW_REQUIRE_TRUE( board.getMarks().size() == 2 );
    SW_EXPECT_TRUE( board.getMarks().front()._type == PingType::Danger );
}

/** @brief [MarkBoardTest] 같은 자리의 같은 종류는 거두고, 다른 종류는 따로 선다 */
SW_TEST_CASE( MarkBoardTest, SameTypeAtSameSpotTogglesOff )
{
    const MarkRules rules;
    PingBoard       board;
    SW_EXPECT_TRUE( board.place( PingType::Move, float3{ 0.0f, 0.0f, 0.0f }, rules ) == MarkResult::Placed );
    passCooldown( board );
    SW_EXPECT_TRUE( board.place( PingType::Enemy, float3{ 0.5f, 0.0f, 0.0f }, rules ) == MarkResult::Placed );
    passCooldown( board );
    SW_EXPECT_TRUE( board.place( PingType::Move, float3{ 1.0f, 0.0f, 0.0f }, rules ) == MarkResult::Removed );
    SW_REQUIRE_TRUE( board.getMarks().size() == 1 );
    SW_EXPECT_TRUE( board.getMarks().front()._type == PingType::Enemy );
}

/** @brief [MarkBoardTest] 수명이 지나면 사라지고 그때만 바뀌었다고 알린다 */
SW_TEST_CASE( MarkBoardTest, ExpiresAfterLifetime )
{
    const MarkRules rules; // 수명 10 초
    PingBoard       board;
    SW_EXPECT_TRUE( board.place( PingType::Help, float3{ 0.0f, 0.0f, 0.0f }, rules ) == MarkResult::Placed );
    SW_EXPECT_FALSE( board.advance( GameSeconds{ 9.0f } ) );
    SW_EXPECT_TRUE( board.advance( GameSeconds{ 2.0f } ) );
    SW_EXPECT_TRUE( board.getMarks().empty() );
}

/** @brief [MarkBoardTest] 대상을 건 표식은 자리를 따라 옮기고, 같은 대상을 다시 누르면 거두며, 대상이 사라지면 거둔다 */
SW_TEST_CASE( MarkBoardTest, TargetMarkFollowsAndDrops )
{
    const MarkRules        rules;
    const GameObjectHandle target = GameObjectHandle::fromValue( 7 );
    PingBoard              board;
    SW_EXPECT_TRUE( board.place( PingType::Enemy, float3{ 0.0f, 0.0f, 0.0f }, rules, target ) == MarkResult::Placed );
    SW_EXPECT_FALSE( board.updateTargetPosition( 0, float3{ 5.0f, 0.0f, 0.0f } ) );
    SW_EXPECT_NEAR( board.getMarks().front()._position._x, 5.0f, 0.001f );
    passCooldown( board );
    SW_EXPECT_TRUE( board.place( PingType::Enemy, float3{ 50.0f, 0.0f, 0.0f }, rules, target ) == MarkResult::Removed );
    passCooldown( board );
    SW_EXPECT_TRUE( board.place( PingType::Enemy, float3{ 0.0f, 0.0f, 0.0f }, rules, target ) == MarkResult::Placed );
    SW_EXPECT_TRUE( board.updateTargetPosition( 0, nullopt ) );
    SW_EXPECT_TRUE( board.getMarks().empty() );
}

/** @brief [MarkBoardTest] 표식판 상한을 넘게 적은 규칙은 읽기에서 거절한다 — 팀 표식 상태 본문의 크기가 이 수에서 나온다 */
SW_TEST_CASE( MarkBoardTest, RejectsMoreMarksThanTheBoardHolds )
{
    MarkRules rules;
    SW_EXPECT_TRUE( XMLSerializer::deserialize( &rules, *MarkRules::StaticType(), R"(<MarkRules _maxMarks="8"/>)" ).isRead() );
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_FALSE( XMLSerializer::deserialize( &rules, *MarkRules::StaticType(), R"(<MarkRules _maxMarks="9"/>)" ).isRead() );
}

SW_TEST_FILE_END()
