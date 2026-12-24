// ShooterInvasionTest — 난입의 시간 규칙(`ShooterInvasion`): 예고 뒤 저격수가 서고, 시야가 이어진 조준만 발사가 되며, 쓰러뜨리면 끝난다.
#include "pch.h"

#include "Game/Samples/Hub/Shooter3D/ShooterInvasionComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestShooterInvasion )

using namespace sw;

namespace
{
    const Duration kWarning = Duration::fromSeconds( 2 );
    const Duration kAim = Duration::fromSeconds( 1 );
    const Duration kReload = Duration::fromSeconds( 3 );
} // namespace

/** @brief [ShooterInvasionTest] 부르기 전에는 아무 일도 없고, 부르면 예고 뒤에 한 번 세우라고 한다 */
SW_TEST_CASE( ShooterInvasionTest, WarningThenSpawnOnce )
{
    ShooterInvasion invasion;
    SW_EXPECT_TRUE( invasion.step( 10.0f, false, true, kWarning, kAim, kReload ) == ShooterInvasionAction::None );
    invasion.call();
    SW_EXPECT_TRUE( invasion.step( 1.0f, false, false, kWarning, kAim, kReload ) == ShooterInvasionAction::None );
    SW_EXPECT_TRUE( invasion.step( 1.0f, false, false, kWarning, kAim, kReload ) == ShooterInvasionAction::Spawn );
    SW_EXPECT_TRUE( invasion._state == ShooterInvasionState::Active );
}

/** @brief [ShooterInvasionTest] 시야가 끊기면 조준은 처음부터이고, 쏜 뒤에는 장전 동안 조준하지 않는다 */
SW_TEST_CASE( ShooterInvasionTest, BrokenSightRestartsTheAim )
{
    ShooterInvasion invasion;
    invasion.call();
    SW_REQUIRE_TRUE( invasion.step( kWarning.toSecondsFloat32(), false, false, kWarning, kAim, kReload ) == ShooterInvasionAction::Spawn );
    SW_EXPECT_TRUE( invasion.step( 0.75f, true, true, kWarning, kAim, kReload ) == ShooterInvasionAction::None );
    SW_EXPECT_TRUE( invasion.isAiming() );
    SW_EXPECT_TRUE( invasion.step( 0.75f, true, false, kWarning, kAim, kReload ) == ShooterInvasionAction::None );
    SW_EXPECT_FALSE( invasion.isAiming() );
    SW_EXPECT_TRUE( invasion.step( 0.75f, true, true, kWarning, kAim, kReload ) == ShooterInvasionAction::None );
    SW_EXPECT_TRUE( invasion.step( 0.25f, true, true, kWarning, kAim, kReload ) == ShooterInvasionAction::Shoot );
    SW_EXPECT_TRUE( invasion.step( 2.0f, true, true, kWarning, kAim, kReload ) == ShooterInvasionAction::None );
    SW_EXPECT_FALSE( invasion.isAiming() );
}

/** @brief [ShooterInvasionTest] 저격수를 쓰러뜨리면 끝나고 다시 불러도 오지 않는다 */
SW_TEST_CASE( ShooterInvasionTest, DeadInvaderResolvesTheRound )
{
    ShooterInvasion invasion;
    invasion.call();
    SW_REQUIRE_TRUE( invasion.step( kWarning.toSecondsFloat32(), false, false, kWarning, kAim, kReload ) == ShooterInvasionAction::Spawn );
    SW_EXPECT_TRUE( invasion.step( 0.1f, false, false, kWarning, kAim, kReload ) == ShooterInvasionAction::None );
    SW_EXPECT_TRUE( invasion._state == ShooterInvasionState::Resolved );
    invasion.call();
    SW_EXPECT_TRUE( invasion._state == ShooterInvasionState::Resolved );
}

SW_TEST_FILE_END()
