// ShooterEnemyBurstTest — 사격장 보스의 전용 공격 연사의 두 규칙: 어느 거리에서 휘두르기 대신 연사인가(서버의 시작 판단과 복제 모습의 클립 고르기가 같이 쓴다), 연사를 시작한 뒤 언제 몇 발이 나가는가. nogpu · 씬 없음.
#include "pch.h"

#include "Core/Time/Duration.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Samples/Hub/Shooter3D/ShooterEnemyComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestShooterEnemyBurst )

using namespace sw;

namespace
{
    /** @struct ShooterEnemyComponentTestAccess @brief `ShooterEnemyComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ShooterEnemyComponentTestAccess
    {
        static constexpr const utf8* kIsBurstDistance = "isBurstDistance";
        static constexpr const utf8* kCountBurstShotsDue = "countBurstShotsDue";

        static bool  isBurstDistance( float32 distance, float32 reach, float32 burstRange ) { return test::ReflectedMethod<bool( float32, float32, float32 )>::callStatic<ShooterEnemyComponent>( kIsBurstDistance, distance, reach, burstRange ); }
        static int32 countBurstShotsDue( GameSeconds elapsed, Duration windup, Duration shotInterval, int32 shotCount ) { return test::ReflectedMethod<int32( GameSeconds, Duration, Duration, int32 )>::callStatic<ShooterEnemyComponent>( kCountBurstShotsDue, elapsed, windup, shotInterval, shotCount ); }
    };
} // namespace

/**
 * @brief [ShooterEnemyBurstTest] 연사는 손 닿는 거리 밖 · 사거리 안의 띠에서만 고른다 — 손 닿는 거리 안은 휘두르기, 사거리 밖은 쫓기다. 사거리 0 인 적(보스가 아닌 적)은 띠가 없다
 * @details 변이: 손 닿는 거리 안도 연사로 보면 붙은 플레이어에게 휘두르지 않고, 사거리 0 을 띠로 보면 모든 적이 Burst 트리거(그래프에 없는 매개변수)를 건다.
 */
SW_TEST_CASE( ShooterEnemyBurstTest, BurstBandLiesBetweenTheReachAndTheRange )
{
    constexpr float32 kReach = 1.35f;
    constexpr float32 kRange = 16.0f;
    SW_EXPECT_FALSE( ShooterEnemyComponentTestAccess::isBurstDistance( 1.0f, kReach, kRange ) );
    SW_EXPECT_TRUE( ShooterEnemyComponentTestAccess::isBurstDistance( kReach, kReach, kRange ) );
    SW_EXPECT_TRUE( ShooterEnemyComponentTestAccess::isBurstDistance( 8.0f, kReach, kRange ) );
    SW_EXPECT_TRUE( ShooterEnemyComponentTestAccess::isBurstDistance( kRange, kReach, kRange ) );
    SW_EXPECT_FALSE( ShooterEnemyComponentTestAccess::isBurstDistance( 16.5f, kReach, kRange ) );
    // 연사가 없는 적: 어느 거리도 띠가 아니다.
    SW_EXPECT_FALSE( ShooterEnemyComponentTestAccess::isBurstDistance( 8.0f, kReach, 0.0f ) );
    SW_EXPECT_FALSE( ShooterEnemyComponentTestAccess::isBurstDistance( 0.0f, 0.0f, 0.0f ) );
}

/**
 * @brief [ShooterEnemyBurstTest] 예고가 끝나는 때 첫 발이 나가고 발 간격마다 한 발씩, 발 수에서 멈춘다. 긴 걸음 하나가 여러 발을 넘기면 그 수가 한꺼번에 나갈 몫이다
 * @details 변이: 예고를 빼면 겨누는 동작 없이 첫 틱에 맞고(엄폐로 피할 틈이 없다), 발 수에서 자르지 않으면 연사가 끝나는 틱에 여섯째 발이 나간다.
 */
SW_TEST_CASE( ShooterEnemyBurstTest, ShotsComeAfterTheWindupAtTheShotInterval )
{
    const Duration  windup       = Duration::fromMilliseconds( 700 );
    const Duration  shotInterval = Duration::fromMilliseconds( 120 );
    constexpr int32 kShotCount   = 5;
    const auto      countDue     = [&]( float32 elapsedSeconds )
    { return ShooterEnemyComponentTestAccess::countBurstShotsDue( GameSeconds{ elapsedSeconds }, windup, shotInterval, kShotCount ); };

    SW_EXPECT_EQUAL( 0, countDue( 0.0f ) );
    SW_EXPECT_EQUAL( 0, countDue( 0.69f ) );
    SW_EXPECT_EQUAL( 1, countDue( 0.71f ) );
    SW_EXPECT_EQUAL( 1, countDue( 0.81f ) );
    SW_EXPECT_EQUAL( 2, countDue( 0.83f ) );
    SW_EXPECT_EQUAL( 4, countDue( 1.07f ) ); // 0.70 · 0.82 · 0.94 · 1.06
    SW_EXPECT_EQUAL( kShotCount, countDue( 1.19f ) );
    SW_EXPECT_EQUAL( kShotCount, countDue( 10.0f ) );
    // 발 수가 0 이하이거나 간격이 0 이면: 쏠 것이 없거나, 예고 뒤 한꺼번에 나간다.
    SW_EXPECT_EQUAL( 0, ShooterEnemyComponentTestAccess::countBurstShotsDue( GameSeconds{ 5.0f }, windup, shotInterval, 0 ) );
    SW_EXPECT_EQUAL( kShotCount, ShooterEnemyComponentTestAccess::countBurstShotsDue( GameSeconds{ 0.75f }, windup, Duration::zero(), kShotCount ) );
}

SW_TEST_FILE_END()
