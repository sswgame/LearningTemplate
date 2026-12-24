#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Dialogue/PersuasionPick.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestPersuasionPick )

SW_TEST_CASE( PersuasionPickTest, EachApproachOncePerRoundAndSharesRotate )
{
    const sw::optional<sw::PersuasionPick> first = sw::PersuasionPick::make( 0, sw::PersuasionApproach::Admire );
    SW_REQUIRE_TRUE( first.has_value() );
    SW_EXPECT_EQUAL( first->_share, 4 );
    SW_EXPECT_FALSE( sw::PersuasionPick::make( first->_round, sw::PersuasionApproach::Admire ).has_value() );

    int32 round = first->_round;
    for ( const sw::PersuasionApproach approach : { sw::PersuasionApproach::Joke, sw::PersuasionApproach::Boast, sw::PersuasionApproach::Coerce } )
    {
        const sw::optional<sw::PersuasionPick> picked = sw::PersuasionPick::make( round, approach );
        SW_REQUIRE_TRUE( picked.has_value() );
        round = picked->_round;
    }
    // 넷을 다 쓰면 판이 새로 열리고, 다섯째 고름에서 Admire 의 몫은 한 바퀴 돌아 다시 4 다
    const sw::optional<sw::PersuasionPick> next = sw::PersuasionPick::make( round, sw::PersuasionApproach::Admire );
    SW_REQUIRE_TRUE( next.has_value() );
    SW_EXPECT_EQUAL( next->_share, 4 );
}

SW_TEST_FILE_END()
