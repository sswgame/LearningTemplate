// ShooterGunKickTest — 사격 반동으로 총(1인칭 시점 총 · 몸의 총 쥔 손)이 밀리는 정도: 쏜 순간 반동에 비례해 밀리고 정해진 시간 안에 제자리로 돌아온다(nogpu, 에셋 없음).
// 밀린 총을 손이 따라가는지(손 IK · 리그 노드 순서)는 시나리오 game.shooter_3d.shooter_3d_body_views 가 본다.
#include "pch.h"

#include "Game/Samples/Hub/Shooter3D/ShooterPlayerComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Samples/Hub/Shooter3D/ShooterPlayerComponentTestAccess.h"

SW_TEST_FILE_BEGIN( TestShooterGunKick )

using namespace sw;

namespace
{
    constexpr float32 kFullRecoil  = 0.04f; ///< 가장 크게 밀리는 한 발의 반동(rad)
    constexpr float32 kRecoverTime = 0.12f; ///< 제자리로 돌아오는 시간(s)
    constexpr float32 kTolerance   = 1.0e-5f;
} // namespace

/** @brief [ShooterGunKickTest] 쏜 순간 반동의 비만큼 밀리고, 가장 큰 반동을 넘는 발은 1 에서 잘린다 */
SW_TEST_CASE( ShooterGunKickTest, KicksInProportionToTheShotRecoil )
{
    SW_EXPECT_NEAR( 1.0f, ShooterPlayerComponentTestAccess::computeKickAmount( kFullRecoil, kFullRecoil, 0.0f, kRecoverTime ), kTolerance );
    SW_EXPECT_NEAR( 0.25f, ShooterPlayerComponentTestAccess::computeKickAmount( kFullRecoil * 0.25f, kFullRecoil, 0.0f, kRecoverTime ), kTolerance );
    SW_EXPECT_NEAR( 1.0f, ShooterPlayerComponentTestAccess::computeKickAmount( kFullRecoil * 3.0f, kFullRecoil, 0.0f, kRecoverTime ), kTolerance );
    SW_EXPECT_NEAR( 0.0f, ShooterPlayerComponentTestAccess::computeKickAmount( 0.0f, kFullRecoil, 0.0f, kRecoverTime ), kTolerance ); // 반동이 없는 총은 밀리지 않는다
}

/** @brief [ShooterGunKickTest] 밀린 총은 돌아오는 시간 동안 줄기만 하다가 그 시간에 제자리(0)다 — 처음 절반에 더 많이 돌아온다 */
SW_TEST_CASE( ShooterGunKickTest, SettlesBackWithinTheRecoverTime )
{
    constexpr int32 kStepCount = 12;
    float32         previous   = ShooterPlayerComponentTestAccess::computeKickAmount( kFullRecoil, kFullRecoil, 0.0f, kRecoverTime );
    for ( int32 step = 1; step < kStepCount; ++step )
    {
        const float32 kick = ShooterPlayerComponentTestAccess::computeKickAmount( kFullRecoil, kFullRecoil, kRecoverTime * static_cast<float32>( step ) / static_cast<float32>( kStepCount ), kRecoverTime );
        SW_EXPECT_TRUE( kick < previous );
        SW_EXPECT_TRUE( kick > 0.0f );
        previous = kick;
    }
    SW_EXPECT_TRUE( ShooterPlayerComponentTestAccess::computeKickAmount( kFullRecoil, kFullRecoil, kRecoverTime * 0.5f, kRecoverTime ) < 0.5f );
    SW_EXPECT_EQUAL( 0.0f, ShooterPlayerComponentTestAccess::computeKickAmount( kFullRecoil, kFullRecoil, kRecoverTime, kRecoverTime ) );
    SW_EXPECT_EQUAL( 0.0f, ShooterPlayerComponentTestAccess::computeKickAmount( kFullRecoil, kFullRecoil, 10.0f, kRecoverTime ) ); // 쏜 적이 없는 플레이어의 첫 값
}

/** @brief [ShooterGunKickTest] 가장 큰 반동이나 돌아오는 시간이 0 인 설정은 밀지 않는다(0 으로 나누지 않는다) */
SW_TEST_CASE( ShooterGunKickTest, ZeroSettingsDoNotKick )
{
    SW_EXPECT_EQUAL( 0.0f, ShooterPlayerComponentTestAccess::computeKickAmount( kFullRecoil, 0.0f, 0.0f, kRecoverTime ) );
    SW_EXPECT_EQUAL( 0.0f, ShooterPlayerComponentTestAccess::computeKickAmount( kFullRecoil, kFullRecoil, 0.0f, 0.0f ) );
}

SW_TEST_FILE_END()
