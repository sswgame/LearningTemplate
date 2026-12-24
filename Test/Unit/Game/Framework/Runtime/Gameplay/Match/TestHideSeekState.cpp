#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Match/HideSeekState.h"
#include "Game/Framework/Runtime/Gameplay/Match/HideSeekUserMap.h"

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

/** @brief [HideSeekTest] 몸 색은 채널마다 허용 차이 안이어야 벽에 섞인다 */
SW_TEST_CASE( HideSeekTest, ColorMatchNeedsEveryChannel )
{
    const sw::float3 wall{ 0.8f, 0.2f, 0.2f };
    SW_EXPECT_TRUE( sw::HideSeekState::isColorMatch( sw::float3{ 0.75f, 0.25f, 0.2f }, wall, 0.1f ) );
    SW_EXPECT_FALSE( sw::HideSeekState::isColorMatch( sw::float3{ 0.8f, 0.2f, 0.4f }, wall, 0.1f ) );
}

/** @brief [HideSeekTest] 조용히 버티면 저절로 휘파람이 나고, 직접 불면 그 시간이 처음으로 돌아간다 */
SW_TEST_CASE( HideSeekTest, WhistleRevealsAndResets )
{
    const sw::Duration interval   = sw::Duration::fromSeconds( 2 );
    const sw::Duration revealTime = sw::Duration::fromSeconds( 1 );
    sw::float32        quiet      = 0.0f;
    sw::float32        revealLeft = 0.0f;
    sw::HideSeekState::advanceWhistle( interval, revealTime, 1.0f, quiet, revealLeft );
    SW_EXPECT_TRUE( revealLeft <= 0.0f );
    sw::HideSeekState::advanceWhistle( interval, revealTime, 1.0f, quiet, revealLeft );
    SW_EXPECT_TRUE( revealLeft > 0.0f );
    SW_EXPECT_TRUE( quiet <= 0.0f );
    sw::HideSeekState::advanceWhistle( interval, revealTime, 1.0f, quiet, revealLeft );
    SW_EXPECT_TRUE( revealLeft <= 0.0f );
    sw::HideSeekState::startReveal( revealTime, quiet, revealLeft );
    SW_EXPECT_TRUE( quiet <= 0.0f );
    SW_EXPECT_TRUE( revealLeft > 0.0f );
}

/** @brief [HideSeekTest] 사용자 맵은 쓴 대로 읽히고, 범위 밖 색 · 잘린 바이트는 거절한다 */
SW_TEST_CASE( HideSeekTest, UserMapRoundTripAndRejection )
{
    sw::HideSeekUserMap map;
    map._listProp.push_back( sw::HideSeekUserMapProp{ sw::float3{ 1.0f, 0.0f, -2.0f }, sw::float3{ 0.0f, 0.5f, 1.0f } } );
    sw::vector<sw::uint8> bytes;
    SW_EXPECT_TRUE( sw::StateIO::writeBytes( map, bytes ) );

    sw::HideSeekUserMap read;
    SW_EXPECT_TRUE( sw::StateIO::readBytes( bytes.data(), bytes.size(), read ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, read._listProp.size() );
    SW_EXPECT_TRUE( sw::HideSeekState::isColorMatch( read._listProp[0]._color, map._listProp[0]._color, 0.0f ) );
    SW_EXPECT_FALSE( sw::StateIO::readBytes( bytes.data(), bytes.size() - 1, read ) );

    map._listProp[0]._color._x = 2.0f;
    sw::vector<sw::uint8> badBytes;
    SW_EXPECT_TRUE( sw::StateIO::writeBytes( map, badBytes ) );
    SW_EXPECT_FALSE( sw::StateIO::readBytes( badBytes.data(), badBytes.size(), read ) );
}

SW_TEST_FILE_END()
