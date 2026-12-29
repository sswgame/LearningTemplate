#include "pch.h"

#include "Core/Math/VectorMath.h"

#include "Game/Samples/Hub/Shooter3D/KillcamShot.h"
#include "Game/Samples/Hub/Shooter3D/ShooterXrayComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Samples/Hub/Shooter3D/ShooterPlayerComponentTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestShooterXray )

using namespace sw;

namespace
{
    /** @struct ShooterXrayComponentTestAccess @brief `ShooterXrayComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ShooterXrayComponentTestAccess
    {
        static constexpr const utf8* kIsBroken = "isBroken";

        static bool isBroken( const float3& entry, const float3& exit, const float3& from, const float3& to, float32 radius ) { return test::ReflectedMethod<bool( const float3&, const float3&, const float3&, const float3&, float32 )>::callStatic<ShooterXrayComponent>( kIsBroken, entry, exit, from, to, radius ); }
    };
} // namespace

/** @brief [ShooterXrayTest] 조준경으로 먼 거리를 맞힌 혼자 하는 처치만 바로 다시 보입니다 */
SW_TEST_CASE( ShooterXrayTest, OnlyAimedLongSoloKillsReplayAtOnce )
{
    SW_EXPECT_TRUE( ShooterPlayerComponentTestAccess::isKillcamWorthy( true, 1.0f, 20.0f, 12.0f ) );
    SW_EXPECT_FALSE( ShooterPlayerComponentTestAccess::isKillcamWorthy( false, 1.0f, 20.0f, 12.0f ) ); // 네트 · 자동 플레이
    SW_EXPECT_FALSE( ShooterPlayerComponentTestAccess::isKillcamWorthy( true, 0.0f, 20.0f, 12.0f ) );  // 지향 사격
    SW_EXPECT_FALSE( ShooterPlayerComponentTestAccess::isKillcamWorthy( true, 1.0f, 5.0f, 12.0f ) );   // 가까운 난전
}

/** @brief [ShooterXrayTest] 탄이 지난 길 가까운 뼈만 부서지고, 기록한 뼈대는 월드 원점과 함께 옮겨진다 */
SW_TEST_CASE( ShooterXrayTest, BonesNearTheBulletPathBreakAndFollowTheOrigin )
{
    const float3 hit{ 0.0f, 1.5f, 10.0f };
    const float3 exit{ 0.0f, 1.5f, 11.5f };
    SW_EXPECT_TRUE( ShooterXrayComponentTestAccess::isBroken( hit, exit, float3{ 0.0f, 1.0f, 10.0f }, float3{ 0.0f, 2.0f, 10.0f }, 0.1f ) );
    SW_EXPECT_FALSE( ShooterXrayComponentTestAccess::isBroken( hit, exit, float3{ 0.5f, 1.0f, 10.0f }, float3{ 0.5f, 2.0f, 10.0f }, 0.1f ) );
    // 겉면에서 0.6 m 안쪽의 뼈(큰 몸의 몸통 뼈)도 탄이 지나면 부서진다. 탄이 닿기 전 · 지난 길 너머는 아니다
    SW_EXPECT_TRUE( ShooterXrayComponentTestAccess::isBroken( hit, exit, float3{ 0.0f, 1.0f, 10.6f }, float3{ 0.0f, 2.0f, 10.6f }, 0.1f ) );
    SW_EXPECT_FALSE( ShooterXrayComponentTestAccess::isBroken( hit, exit, float3{ 0.0f, 1.0f, 9.4f }, float3{ 0.0f, 2.0f, 9.4f }, 0.1f ) );
    SW_EXPECT_FALSE( ShooterXrayComponentTestAccess::isBroken( hit, exit, float3{ 0.0f, 1.0f, 12.0f }, float3{ 0.0f, 2.0f, 12.0f }, 0.1f ) );

    KillcamShot shot;
    shot.begin( float3{}, float3{ 0.0f, 0.0f, 1.0f } );
    KillcamHit killcamHit;
    killcamHit._position        = hit;
    killcamHit._distance        = 10.0f;
    killcamHit._listBoneSegment = { float3{ 0.0f, 1.0f, 10.0f }, float3{ 0.0f, 2.0f, 10.0f } };
    SW_REQUIRE_TRUE( shot.addHit( killcamHit ) );
    shot.applyWorldOffset( float3{ 100.0f, 0.0f, 0.0f } );
    SW_REQUIRE_EQUAL( size_t{ 2 }, shot.getHits()[0]._listBoneSegment.size() );
    SW_EXPECT_NEAR( 100.0f, shot.getHits()[0]._listBoneSegment[1]._x, 1e-5f );
}

SW_TEST_FILE_END()
