/**
 * @file TestWorldTimeDilation.cpp
 * @brief 월드(씬)만의 시간 배율(`GameObjectManager::setTimeDilation`)이 `update` 의 프레임 시간에 곱해지고, 0 이면 시간이 흐르지 않은 프레임이 된다.
 */
#include "pch.h"

#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestWorldTimeDilation )

using namespace sw;

/**
 * @brief [WorldTimeDilationTest] 배율 0 인 월드는 `update` 가 돌아도 시간이 흐른 프레임으로 세지 않고, 배율을 되돌리면 다시 센다. 범위 밖 배율은 거절하고 앞 값을 그대로 둔다.
 * @details 변이: `update` 가 배율을 곱하지 않으면 0 배율에서도 흐른 프레임 수가 늘어 단언이 진다.
 */
SW_TEST_CASE( WorldTimeDilationTest, ZeroDilationStopsTimeAndOutOfRangeIsRefused )
{
    GameObjectManager manager;
    const GameSeconds frame{ 1.0f / 60.0f };

    SW_EXPECT_TRUE( manager.setTimeDilation( 0.5f ) );
    manager.update( frame );
    SW_EXPECT_EQUAL( uint64{ 1 }, manager.getRunningUpdateCount() );

    SW_EXPECT_TRUE( manager.setTimeDilation( 0.0f ) );
    manager.update( frame );
    SW_EXPECT_EQUAL( uint64{ 1 }, manager.getRunningUpdateCount() ); // 멈춘 월드의 프레임은 시간이 흐르지 않았다
    SW_EXPECT_EQUAL( uint64{ 2 }, manager.getUpdateCount() );

    SW_EXPECT_FALSE( manager.setTimeDilation( -1.0f ) ); // 거절하면 0 이 남는다
    manager.update( frame );
    SW_EXPECT_EQUAL( uint64{ 1 }, manager.getRunningUpdateCount() );

    SW_EXPECT_TRUE( manager.setTimeDilation( 1.0f ) );
    manager.update( frame );
    SW_EXPECT_EQUAL( uint64{ 2 }, manager.getRunningUpdateCount() );
}

SW_TEST_FILE_END()
