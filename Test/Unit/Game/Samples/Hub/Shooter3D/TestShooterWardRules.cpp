#include "pch.h"

#include "Core/Base/Duration.h"

#include "Game/Samples/Hub/Shooter3D/ShooterWardRules.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestShooterWardRules )

SW_TEST_CASE( ShooterWardRulesTest, HackSolvesWhenDialsMatchAndFailsOnTime )
{
    ShooterHackPuzzle puzzle;
    SW_EXPECT_FALSE( puzzle.start( {}, Duration::fromSeconds( 5 ) ) );
    SW_EXPECT_FALSE( puzzle.start( { 4 }, Duration::fromSeconds( 5 ) ) );
    SW_EXPECT_TRUE( puzzle.start( { 1, 2 }, Duration::fromSeconds( 5 ) ) );
    puzzle.rotate();
    puzzle.selectNext();
    puzzle.rotate();
    SW_EXPECT_TRUE( puzzle.getState() == ShooterHackState::Running );
    puzzle.rotate();
    SW_EXPECT_TRUE( puzzle.getState() == ShooterHackState::Solved );
    SW_EXPECT_FALSE( puzzle.update( GameSeconds{ 10.0f } ) );

    SW_EXPECT_TRUE( puzzle.start( { 3 }, Duration::fromSeconds( 1 ) ) );
    SW_EXPECT_FALSE( puzzle.update( GameSeconds{ 0.5f } ) );
    SW_EXPECT_TRUE( puzzle.update( GameSeconds{ 0.6f } ) );
    SW_EXPECT_TRUE( puzzle.getState() == ShooterHackState::Failed );
}

SW_TEST_CASE( ShooterWardRulesTest, GuardianAggroBodyGaugeAndStatic )
{
    SW_EXPECT_TRUE( ShooterWardRules::shouldTurnHostile( 2.0f, 2.0f, false ) );
    SW_EXPECT_FALSE( ShooterWardRules::shouldTurnHostile( 2.5f, 2.0f, false ) );
    SW_EXPECT_TRUE( ShooterWardRules::shouldTurnHostile( 2.5f, 2.0f, true ) );
    SW_EXPECT_TRUE( ShooterWardRules::computeLitSegments( 1.0f, 4 ) == 4 );
    SW_EXPECT_TRUE( ShooterWardRules::computeLitSegments( 0.01f, 4 ) == 1 );
    SW_EXPECT_TRUE( ShooterWardRules::computeLitSegments( 0.0f, 4 ) == 0 );
    SW_EXPECT_TRUE( ShooterWardRules::computeStaticLevel( 6.0f, 12.0f ) == 0.5f );
    SW_EXPECT_TRUE( ShooterWardRules::computeStaticLevel( 20.0f, 12.0f ) == 0.0f );
}

SW_TEST_FILE_END()
