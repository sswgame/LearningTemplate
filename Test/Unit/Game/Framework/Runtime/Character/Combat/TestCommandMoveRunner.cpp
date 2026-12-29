#include "pch.h"

#include "Game/Framework/Runtime/Character/Combat/AwakeningGauge.h"
#include "Game/Framework/Runtime/Character/Combat/CommandMoveRunner.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestCommandMoveRunner )
using namespace sw;

namespace
{
    /** @struct CommandMoveRunnerTestAccess @brief `CommandMoveRunner` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CommandMoveRunnerTestAccess
    {
        static constexpr const utf8* kReset = "reset";

        static void reset( CommandMoveRunner& self ) { test::ReflectedMethod<void()>::call( self, kReset ); }
    };

    constexpr const utf8* kCommandMoveXML = R"(<MoveCatalog>
  <Move id="strike" recovery="15" command="1"><Cancel moves="rush,awaken,swap"/></Move>
  <Move id="rush" recovery="20" command="f,f+1"/>
  <Move id="awaken" command="1+2" effect="Awaken"/>
  <Move id="swap" command="3" effect="SwapWeapon"/>
</MoveCatalog>)";

    struct CommandMoveTestUtil
    {
        /** @brief 기술 표 @p pXML 을 읽어 러너에 겁니다. */
        [[nodiscard]] static bool setMoves( sw::CommandMoveRunner& outRunner, const utf8* pXML = kCommandMoveXML )
        {
            sw::MoveCatalog moves;
            return moves.loadFromDetachedText( pXML, "CommandMoveRunnerTest" ) && outRunner.setMoves( moves );
        }

        static sw::InputFrame makeFrame( uint8 direction, uint16 buttons = 0 )
        {
            sw::InputFrame frame;
            frame._direction = direction;
            frame._buttons   = buttons;
            return frame;
        }
    };
} // namespace

/** @brief [CommandMoveRunnerTest] 평타 후딜 중에 f,f+1 을 넣으면 캔슬해 rush 가 나가고, 캔슬 창에 없는 기술은 끼어들지 못한다 */
SW_TEST_CASE( CommandMoveRunnerTest, RushCancelsStrikeRecovery )
{
    sw::CommandMoveRunner runner;
    SW_REQUIRE_TRUE( CommandMoveTestUtil::setMoves( runner ) );

    const sw::optional<int32> strike = runner.step( CommandMoveTestUtil::makeFrame( 5, 1 ), 1 );
    SW_REQUIRE_TRUE( strike.has_value() );
    SW_EXPECT_TRUE( runner.getMove( *strike )._id == sw::hashed_string( "strike" ) );
    // 평타를 다시 눌러도 후딜 중이라(캔슬 목록에 없다) 나가지 않는다
    SW_EXPECT_FALSE( runner.step( CommandMoveTestUtil::makeFrame( 5, 0 ), 1 ).has_value() );
    SW_EXPECT_FALSE( runner.step( CommandMoveTestUtil::makeFrame( 5, 1 ), 1 ).has_value() );

    (void)runner.step( CommandMoveTestUtil::makeFrame( 6 ), 1 );
    (void)runner.step( CommandMoveTestUtil::makeFrame( 5 ), 1 );
    const sw::optional<int32> rush = runner.step( CommandMoveTestUtil::makeFrame( 6, 1 ), 1 );
    SW_REQUIRE_TRUE( rush.has_value() );
    SW_EXPECT_TRUE( runner.getMove( *rush )._id == sw::hashed_string( "rush" ) );
    SW_EXPECT_EQUAL( 1, runner.getCancelCount() );
}

/** @brief [CommandMoveRunnerTest] 결함: 버튼 둘이 한 걸음 어긋나면 평타만 나가고 1+2 가 완성되지 않았다 */
SW_TEST_CASE( CommandMoveRunnerTest, ButtonsOneStepApartCountAsTogether )
{
    sw::CommandMoveRunner runner;
    SW_REQUIRE_TRUE( CommandMoveTestUtil::setMoves( runner ) );
    (void)runner.step( CommandMoveTestUtil::makeFrame( 5, 1 ), 1 );
    const sw::optional<int32> awaken = runner.step( CommandMoveTestUtil::makeFrame( 5, 2 ), 1 );
    SW_REQUIRE_TRUE( awaken.has_value() );
    SW_EXPECT_TRUE( runner.getMove( *awaken )._effect == sw::CommandMoveEffect::Awaken );
}

/** @brief [CommandMoveRunnerTest] 무기 교체는 후딜 캔슬 목록에 든 평타의 후딜만 끊는다 */
SW_TEST_CASE( CommandMoveRunnerTest, SwapCancelsOnlyListedRecovery )
{
    sw::CommandMoveRunner runner;
    SW_REQUIRE_TRUE( CommandMoveTestUtil::setMoves( runner ) );
    (void)runner.step( CommandMoveTestUtil::makeFrame( 5, 1 ), 1 );
    (void)runner.step( CommandMoveTestUtil::makeFrame( 5 ), 1 );
    (void)runner.step( CommandMoveTestUtil::makeFrame( 5 ), 1 );
    const sw::optional<int32> swapped = runner.step( CommandMoveTestUtil::makeFrame( 5, 4 ), 1 );
    SW_REQUIRE_TRUE( swapped.has_value() );
    SW_EXPECT_TRUE( runner.getMove( *swapped )._effect == sw::CommandMoveEffect::SwapWeapon );
    SW_EXPECT_EQUAL( 1, runner.getCancelCount() );
    SW_EXPECT_FALSE( runner.step( CommandMoveTestUtil::makeFrame( 5 ), 1 ).has_value() ); // 한 번 누름은 한 번만 바꾼다

    // rush 의 후딜은 교체를 받지 않는다
    CommandMoveRunnerTestAccess::reset( runner );
    (void)runner.step( CommandMoveTestUtil::makeFrame( 6 ), 1 );
    (void)runner.step( CommandMoveTestUtil::makeFrame( 5 ), 1 );
    (void)runner.step( CommandMoveTestUtil::makeFrame( 6, 1 ), 1 );
    (void)runner.step( CommandMoveTestUtil::makeFrame( 5 ), 1 );
    (void)runner.step( CommandMoveTestUtil::makeFrame( 5 ), 1 );
    SW_EXPECT_FALSE( runner.step( CommandMoveTestUtil::makeFrame( 5, 4 ), 1 ).has_value() );
    SW_EXPECT_EQUAL( 0, runner.getCancelCount() );
}

/** @brief [CommandMoveRunnerTest] 읽지 못하는 커맨드가 있으면 목록 전체를 거절한다 */
SW_TEST_CASE( CommandMoveRunnerTest, UnreadableCommandRejectsTheList )
{
    SW_EXPECT_LOG( "CommandMove.BadCommand" );
    sw::CommandMoveRunner runner;
    SW_EXPECT_FALSE( CommandMoveTestUtil::setMoves( runner, R"(<MoveCatalog><Move id="strike" command="1"/><Move id="rush" command="zz"/></MoveCatalog>)" ) );
    SW_EXPECT_FALSE( runner.hasMoves() );
}

/** @brief [CommandMoveRunnerTest] 커맨드를 적은 기술만 커맨드로 나가고, 하나도 없는 표는 거절한다 */
SW_TEST_CASE( CommandMoveRunnerTest, OnlyMovesWithACommandAreBound )
{
    sw::CommandMoveRunner runner;
    SW_REQUIRE_TRUE( CommandMoveTestUtil::setMoves( runner, R"(<MoveCatalog><Move id="combo"/><Move id="rush" command="f,f+1" damageScale="2"/></MoveCatalog>)" ) );
    SW_REQUIRE_TRUE( runner.getMoveCount() == 1 );
    SW_EXPECT_TRUE( runner.getMove( 0 )._id == sw::hashed_string( "rush" ) );
    SW_EXPECT_NEAR( 2.0f, runner.getMove( 0 )._damageScale, 0.001f );

    SW_EXPECT_LOG( "CommandMove.NoMoves" );
    SW_EXPECT_FALSE( CommandMoveTestUtil::setMoves( runner, R"(<MoveCatalog><Move id="combo"/></MoveCatalog>)" ) );
    SW_EXPECT_FALSE( runner.hasMoves() );
}

/** @brief [AwakeningGaugeTest] 가득 차야 각성하고, 각성 중에는 차지 않으며 시간이 지나면 끝난다 */
SW_TEST_CASE( AwakeningGaugeTest, FillsActivatesAndExpires )
{
    sw::AwakeningRules rules;
    rules._capacity        = 50.0f;
    rules._gainPerHitDealt = 25.0f;
    rules._duration        = sw::Duration::fromSeconds( 1 );
    rules._damageScale     = 1.5f;
    sw::AwakeningGauge gauge;
    gauge.addHits( rules, 1 );
    SW_EXPECT_FALSE( gauge.tryActivate( rules ) );
    gauge.addHits( rules, 3 );
    SW_EXPECT_NEAR( 1.0f, gauge.getFill( rules ), 0.001f );
    SW_EXPECT_TRUE( gauge.tryActivate( rules ) );
    SW_EXPECT_NEAR( 1.5f, gauge.getDamageScale( rules ), 0.001f );
    gauge.addHits( rules, 4 );
    SW_EXPECT_NEAR( 0.0f, gauge.getFill( rules ), 0.001f );
    gauge.update( sw::GameSeconds{ 2.0f } );
    SW_EXPECT_FALSE( gauge.isActive() );
    SW_EXPECT_NEAR( 1.0f, gauge.getDamageScale( rules ), 0.001f );
}

SW_TEST_FILE_END()
