/**
 * @file TestRewindHistory.cpp
 * @brief 되감기 기록(`RewindHistory`): 뒤 → 앞 차이의 복원, 길이 · 메모리 한도.
 */
#include "pch.h"

#include "Engine/Gameplay/Time/RewindHistory.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestRewindHistory )

using namespace sw;

constexpr size_t kByteCountLimit = 1024 * 1024;

/** @brief [RewindHistoryTest] 길이가 달라지는 프레임도 거슬러 가면 앞 바이트 그대로 나오고, 가장 오래된 자리에서 멈춥니다. */
SW_TEST_CASE( RewindHistoryTest, StepBackRestoresEarlierBytes )
{
    const vector<uint8> first{ 1, 2, 3, 4 };
    const vector<uint8> second{ 1, 9, 3, 4 };
    const vector<uint8> third{ 1, 9, 3, 4, 5 };
    RewindHistory       history;
    history.setLimits( Duration::fromSeconds( 10 ), kByteCountLimit );
    vector<uint8> frame{ first };
    history.record( frame, Duration::zero() );
    frame                      = second;
    const uint8* const pSecond = frame.data();
    history.record( frame, Duration::fromMilliseconds( 100 ) );
    frame = third;
    history.record( frame, Duration::fromMilliseconds( 100 ) );
    SW_EXPECT_TRUE( frame.data() == pSecond ); // 앞 프레임의 버퍼가 돌아온다
    SW_EXPECT_TRUE( history.getLength() == Duration::fromMilliseconds( 200 ) );

    SW_EXPECT_TRUE( history.stepBack() );
    SW_EXPECT_TRUE( history.getNewest() == second );
    SW_EXPECT_TRUE( history.stepBack() );
    SW_EXPECT_TRUE( history.getNewest() == first );
    SW_EXPECT_FALSE( history.stepBack() );
    SW_EXPECT_TRUE( history.getLength() == Duration::zero() );
}

/** @brief [RewindHistoryTest] 길이나 바이트 한도를 넘으면 가장 오래된 것부터 버리고 최신 프레임은 남깁니다. */
SW_TEST_CASE( RewindHistoryTest, LimitsDropTheOldestFrames )
{
    RewindHistory history;
    history.setLimits( Duration::fromMilliseconds( 150 ), kByteCountLimit );
    for ( uint8 value = 0; value < 3; ++value )
    {
        vector<uint8> frame{ value };
        history.record( frame, Duration::fromMilliseconds( 100 ) );
    }
    SW_EXPECT_EQUAL( size_t{ 2 }, history.getFrameCount() );

    history.setLimits( Duration::fromSeconds( 10 ), 1 );
    SW_EXPECT_EQUAL( size_t{ 1 }, history.getFrameCount() );
    SW_EXPECT_TRUE( history.getNewest() == vector<uint8>{ 2 } );
}

SW_TEST_FILE_END()
