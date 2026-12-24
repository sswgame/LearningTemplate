#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Match/HideSeekState.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestHideSeekState )

/** @brief [HideSeekTest] 모두 잡히면 술래 편, 시간이 다 되면 숨는 편이 이기고 한 번 정해진 승자는 바뀌지 않는다 */
SW_TEST_CASE( HideSeekTest, CaughtAllOrTimeUp )
{
    sw::HideSeekState caught;
    caught.advance( 10.0f, true, sw::StepSeconds{ 1.0f } );
    SW_EXPECT_EQUAL( sw::HideSeekState::kSeekerTeam, caught._winner );
    caught.advance( 0.5f, false, sw::StepSeconds{ 1.0f } );
    SW_EXPECT_EQUAL( sw::HideSeekState::kSeekerTeam, caught._winner );

    sw::HideSeekState hidden;
    hidden.advance( 10.0f, false, sw::StepSeconds{ 1.0f } );
    SW_EXPECT_FALSE( hidden.isOver() );
    hidden.addWrongPick( 9.0f );
    hidden.advance( 10.0f, false, sw::StepSeconds{ 1.0f } );
    SW_EXPECT_EQUAL( sw::HideSeekState::kHiderTeam, hidden._winner );
    SW_EXPECT_EQUAL( 1, hidden._wrongPickCount );
}

/** @brief [HideSeekTest] 첫 술래는 라운드마다 참가자 차례로 돌아간다 */
SW_TEST_CASE( HideSeekTest, FirstSeekerRotates )
{
    SW_EXPECT_EQUAL( 0, sw::HideSeekState::chooseFirstSeeker( 0, 3 ) );
    SW_EXPECT_EQUAL( 2, sw::HideSeekState::chooseFirstSeeker( 2, 3 ) );
    SW_EXPECT_EQUAL( 0, sw::HideSeekState::chooseFirstSeeker( 3, 3 ) );
}

SW_TEST_FILE_END()
