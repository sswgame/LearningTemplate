// TimedReactionTest — 기다렸다가 열린 동안 누르는 판정(낚시의 입질): 이른 누름 · 제때 · 놓침 · 긴 걸음 · 상태 왕복(nogpu).
#include "pch.h"

#include "Framework/TestCaseRegistration.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/TimedReaction.h"

SW_TEST_FILE_BEGIN( TestTimedReaction )

using namespace sw;

namespace
{
    constexpr Duration kDelay  = Duration::fromSeconds( 2 );
    constexpr Duration kWindow = Duration::fromSeconds( 1 );
} // namespace

/** @brief [TimedReactionTest] 열리기 전에 누르면 놓치고, 열린 동안 누르면 성공이며, 누르지 않으면 닫힌다. 어느 쪽이든 끝난다 */
SW_TEST_CASE( TimedReactionTest, OnlyAPressWhileOpenSucceeds )
{
    TimedReaction reaction;
    SW_EXPECT_FALSE( reaction.press() ); // 걸지 않았다
    reaction.start( kDelay );
    reaction.update( GameSeconds{ 1.0f }, kWindow );
    SW_EXPECT_TRUE( reaction.getPhase() == TimedReactionPhase::Waiting );
    SW_EXPECT_FALSE( reaction.press() );
    SW_EXPECT_FALSE( reaction.isActive() );

    reaction.start( kDelay );
    reaction.update( GameSeconds{ 2.0f }, kWindow );
    SW_REQUIRE_TRUE( reaction.isOpen() );
    reaction.update( GameSeconds{ 0.25f }, kWindow );
    SW_EXPECT_NEAR( 0.75f, reaction.getOpenRatio( kWindow ), 1.0e-5f );
    SW_EXPECT_TRUE( reaction.press() );
    SW_EXPECT_FALSE( reaction.isActive() );

    reaction.start( kDelay );
    reaction.update( GameSeconds{ 2.0f }, kWindow );
    reaction.update( GameSeconds{ 1.0f }, kWindow );
    SW_EXPECT_FALSE( reaction.isActive() );
    SW_EXPECT_FALSE( reaction.press() );
}

/** @brief [TimedReactionTest] 시간과 누름을 함께 받는 걸음은 시간을 먼저 흘린다. 막 열린 걸음의 누름은 성공이고 막 닫힌 걸음의 누름은 놓침이다 */
SW_TEST_CASE( TimedReactionTest, StepAdvancesTimeBeforeThePress )
{
    TimedReaction reaction;
    reaction.start( kDelay );
    SW_EXPECT_TRUE( reaction.updateWithPress( GameSeconds{ 2.0f }, kWindow, true ) );
    SW_EXPECT_FALSE( reaction.isActive() );

    reaction.start( kDelay );
    SW_EXPECT_FALSE( reaction.updateWithPress( GameSeconds{ 2.0f }, kWindow, false ) );
    SW_REQUIRE_TRUE( reaction.isOpen() );
    SW_EXPECT_FALSE( reaction.updateWithPress( GameSeconds{ 1.0f }, kWindow, true ) );
    SW_EXPECT_FALSE( reaction.isActive() );
}

/** @brief [TimedReactionTest] 기다림과 열린 시간을 함께 넘는 긴 걸음도 열린 단계를 건너뛰지 않고, 기다림이 0 이면 다음 걸음에 열린다 */
SW_TEST_CASE( TimedReactionTest, LongStepAndZeroDelayStillOpen )
{
    TimedReaction reaction;
    reaction.start( kDelay );
    reaction.update( GameSeconds{ 10.0f }, kWindow );
    SW_EXPECT_TRUE( reaction.press() );

    reaction.start( Duration::zero() );
    reaction.update( GameSeconds{ 0.1f }, kWindow );
    SW_EXPECT_TRUE( reaction.isOpen() );
}

/** @brief [TimedReactionTest] 열린 상태를 쓰고 읽으면 단계와 남은 시간이 이어진다 */
SW_TEST_CASE( TimedReactionTest, StateRoundTripKeepsTheOpenWindow )
{
    TimedReaction original;
    original.start( kDelay );
    original.update( GameSeconds{ 2.0f }, kWindow );
    original.update( GameSeconds{ 0.5f }, kWindow );
    Archive written;
    {
        StateIO io( written );
        io.reflected( original );
        SW_REQUIRE_TRUE( io.isOk() );
    }
    TimedReaction restored;
    Archive       reading( written.getData(), written.getSize() );
    StateIO       io( reading );
    io.reflected( restored );
    SW_REQUIRE_TRUE( io.isOk() );
    SW_EXPECT_TRUE( restored.isOpen() );
    SW_EXPECT_NEAR( 0.5f, restored.getOpenRatio( kWindow ), 1.0e-5f );
}

SW_TEST_FILE_END()
