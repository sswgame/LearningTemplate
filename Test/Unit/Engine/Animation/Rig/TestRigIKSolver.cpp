// 2 본 IK 풀이(`RigIKSolver::solveTwoBone`) — 곧게 편 사슬의 굽는 쪽, 닿지 않는 목표, 극점 방향, 부드러운 펴기를 풀이 함수에서 바로 본다(nogpu).
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Animation/Rig/RigIKSolver.h"
#include "Engine/Animation/Rig/RigPoseBuffer.h"
#include "Engine/Animation/Skeletal/Pose.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Animation/TestPlayable.h"

SW_TEST_FILE_BEGIN( TestRigIKSolver )

using namespace sw;

namespace
{
    constexpr uint32 kHip  = 0;
    constexpr uint32 kKnee = 1;
    constexpr uint32 kFoot = 2;

    const float3 kHipPosition{ 0.0f, 1.0f, 0.0f };
    const float3 kStraightKnee{ 0.0f, -0.5f, 0.0f };
    const float3 kStraightFoot{ 0.0f, -0.5f, 0.0f };
    /// 무릎이 앞(+Z)으로 조금 굽은 다리 — 굽은 쪽이 정해져 있다.
    const float3 kBentKnee{ 0.0f, -0.5f, 0.02f };
    const float3 kBentFoot{ 0.0f, -0.5f, -0.02f };
    /// 깊게 굽은 다리(마디 0.5 m 둘, 엉덩 ↔ 발 0.8 m) — 펼 여유가 있다.
    const float3 kFoldedKnee{ 0.0f, -0.4f, 0.3f };
    const float3 kFoldedFoot{ 0.0f, -0.4f, -0.3f };

    /** @brief 엉덩 → 무릎 → 발의 두 마디 사슬을 작업 포즈로 만듭니다(무릎 · 발은 부모 기준 이동). */
    void makeLeg( const float3& kneeOffset, const float3& footOffset, RigPoseBuffer& outPose )
    {
        Pose pose;
        pose.resize( 3 );
        pose.setBoneTransform( kHip, test::PlayableTestUtil::makeBoneTransform( kHipPosition ) );
        pose.setBoneTransform( kKnee, test::PlayableTestUtil::makeBoneTransform( kneeOffset ) );
        pose.setBoneTransform( kFoot, test::PlayableTestUtil::makeBoneTransform( footOffset ) );
        outPose.initialize( pose, vector<int32>{ -1, 0, 1 } );
    }

    float32 measureSegment( RigPoseBuffer& pose, uint32 from, uint32 to )
    {
        return ( pose.getModelPosition( to ) - pose.getModelPosition( from ) ).getLength();
    }

    /** @brief 엉덩 바로 아래 @p distance 만큼 떨어진 목표로 깊게 굽은 다리를 풀고, 엉덩 ↔ 발 거리를 반환합니다. */
    float32 solveBelowHip( float32 distance, const RigIKSolver::TwoBoneSettings& settings, bool& outReached )
    {
        RigPoseBuffer pose;
        makeLeg( kFoldedKnee, kFoldedFoot, pose );
        outReached = RigIKSolver::solveTwoBone( pose, kHip, kKnee, kFoot, kHipPosition - float3{ 0.0f, distance, 0.0f }, nullptr, settings, RigSolveSpace{} );
        return measureSegment( pose, kHip, kFoot );
    }

    /** @brief 엉덩에서 0.8 m, 곧은 아래에서 앞(+Z)으로 @p degrees 도 벗어난 목표입니다. */
    float3 makeTargetAtAngle( float32 degrees )
    {
        const float32 angle = degrees * MathUtil::kDegreeToRadian;
        return kHipPosition + float3{ 0.0f, -MathUtil::cos( angle ), MathUtil::sin( angle ) } * 0.8f;
    }

    /** @brief 무릎이 엉덩 → 목표 선에서 다리의 앞쪽으로 나온 거리입니다(뒤로 꺾이면 음수). 앞쪽은 목표를 따라 돈 +Z 다 — 다리가 크게 돌면 무릎의 Z 만으로는 앞뒤를 가릴 수 없다. */
    float32 measureKneeForward( RigPoseBuffer& pose, float32 degrees )
    {
        const float32 angle = degrees * MathUtil::kDegreeToRadian;
        return ( pose.getModelPosition( kKnee ) - kHipPosition ).dot( float3{ 0.0f, MathUtil::sin( angle ), MathUtil::cos( angle ) } );
    }
} // namespace

/**
 * @brief [RigIKSolverTest] 곧게 편 사슬 · 조금 거꾸로 꺾인 사슬은 굽는 쪽 방향으로 굽고, 방향이 없으면 지금 꺾인 쪽(잡음)을 따른다
 * @details theorangeduck "Simple Two Joint IK" 의 펴진 다리 문제다 — 지금 굽은 방향이 0 에 가까우면 그 부호가 무릎이 어느 쪽으로 나갈지를 정한다.
 */
SW_TEST_CASE( RigIKSolverTest, BendDirectionDecidesAStraightChain )
{
    const float3       target{ 0.0f, 0.2f, 0.0f }; // 엉덩에서 0.8 m — 굽혀야 닿는다
    RigIKSolver::TwoBoneSettings forward{};
    forward._bendDirection = float3{ 0.0f, 0.0f, 1.0f };
    RigIKSolver::TwoBoneSettings backward{};
    backward._bendDirection = float3{ 0.0f, 0.0f, -1.0f };

    RigPoseBuffer straight;
    makeLeg( kStraightKnee, kStraightFoot, straight );
    SW_EXPECT_TRUE( RigIKSolver::solveTwoBone( straight, kHip, kKnee, kFoot, target, nullptr, forward, RigSolveSpace{} ) );
    SW_EXPECT_TRUE( straight.getModelPosition( kKnee )._z > 0.05f );
    SW_EXPECT_NEAR( ( straight.getModelPosition( kFoot ) - target ).getLength(), 0.0f, 1.0e-3f );
    SW_EXPECT_NEAR( measureSegment( straight, kHip, kKnee ), 0.5f, 1.0e-3f );
    SW_EXPECT_NEAR( measureSegment( straight, kKnee, kFoot ), 0.5f, 1.0e-3f );

    makeLeg( kStraightKnee, kStraightFoot, straight );
    SW_EXPECT_TRUE( RigIKSolver::solveTwoBone( straight, kHip, kKnee, kFoot, target, nullptr, backward, RigSolveSpace{} ) );
    SW_EXPECT_TRUE( straight.getModelPosition( kKnee )._z < -0.05f );

    // 무릎이 뒤로 1 mm 꺾인 포즈(모캡 잡음): 방향이 없으면 그 1 mm 가 무릎을 뒤로 보내고, 방향이 있으면 앞으로 굽는다.
    const float3  backBentKnee{ 0.0f, -0.5f, -0.001f };
    const float3  backBentFoot{ 0.0f, -0.5f, 0.001f };
    RigPoseBuffer backBent;
    makeLeg( backBentKnee, backBentFoot, backBent );
    SW_EXPECT_TRUE( RigIKSolver::solveTwoBone( backBent, kHip, kKnee, kFoot, target, nullptr, RigIKSolver::TwoBoneSettings{}, RigSolveSpace{} ) );
    SW_EXPECT_TRUE( backBent.getModelPosition( kKnee )._z < -0.05f );
    makeLeg( backBentKnee, backBentFoot, backBent );
    SW_EXPECT_TRUE( RigIKSolver::solveTwoBone( backBent, kHip, kKnee, kFoot, target, nullptr, forward, RigSolveSpace{} ) );
    SW_EXPECT_TRUE( backBent.getModelPosition( kKnee )._z > 0.05f );
    SW_EXPECT_NEAR( ( backBent.getModelPosition( kFoot ) - target ).getLength(), 0.0f, 1.0e-3f );

    // 이미 굽은 사슬은 지금 평면을 지킨다 — 반대쪽 방향을 줘도 무릎은 굽어 있던 앞쪽에 남는다.
    RigPoseBuffer bent;
    makeLeg( float3{ 0.0f, -0.4f, 0.3f }, float3{ 0.0f, -0.4f, -0.3f }, bent );
    SW_EXPECT_TRUE( RigIKSolver::solveTwoBone( bent, kHip, kKnee, kFoot, target, nullptr, backward, RigSolveSpace{} ) );
    SW_EXPECT_TRUE( bent.getModelPosition( kKnee )._z > 0.05f );
}

/**
 * @brief [RigIKSolverTest] 목표가 엉덩 ↔ 발 선에서 앞 · 뒤로 벗어나도 무릎은 굽는 쪽 방향으로 굽는다
 * @details 결함: 굽은 정도를 목표 방향에 대해 재서, 목표가 앞으로 3 도만 벗어나도 곧은 허벅지가 뒤로 굽은 것으로 보여 무릎이 뒤로 꺾였다(계단을 오르는 발 디딤).
 *          뒤로 위 마디의 5 % 만큼 굽은 무릎은 굽는 쪽과 합이 0 이라 옆으로 튀었다.
 */
SW_TEST_CASE( RigIKSolverTest, BendDirectionHoldsWhenTheTargetSwingsAway )
{
    RigIKSolver::TwoBoneSettings forward{};
    forward._bendDirection = float3{ 0.0f, 0.0f, 1.0f };
    for ( const float32 kneeOffset : { 0.0f, 0.02f, -0.001f, -0.025f } )
    {
        for ( const float32 degrees : { -45.0f, -20.0f, 0.0f, 3.0f, 20.0f, 45.0f } )
        {
            RigPoseBuffer pose;
            makeLeg( float3{ 0.0f, -0.5f, kneeOffset }, float3{ 0.0f, -0.5f, -kneeOffset }, pose );
            const float3 target = makeTargetAtAngle( degrees );
            SW_EXPECT_TRUE( RigIKSolver::solveTwoBone( pose, kHip, kKnee, kFoot, target, nullptr, forward, RigSolveSpace{} ) );
            SW_EXPECT_TRUE( measureKneeForward( pose, degrees ) > 0.25f ); // 마디 0.5 m 둘로 0.8 m 에 닿으면 0.3 m 나온다
            SW_EXPECT_NEAR( ( pose.getModelPosition( kFoot ) - target ).getLength(), 0.0f, 1.0e-3f );
        }
    }
}

/**
 * @brief [RigIKSolverTest] 조준 오프셋은 목표가 다가와도 조준 축을 튀게 하지 않는다 — 오프셋 길이에서 원래 축으로 이어지고, 두 배 밖에서는 선이 목표를 지난다
 */
SW_TEST_CASE( RigIKSolverTest, OffsetAimAxisStaysContinuousNearTheTarget )
{
    const float3 axis{ 0.0f, 0.0f, 1.0f };
    const float3 offset{ 0.1f, 0.0f, 0.0f };
    float3       previous = axis;
    for ( uint32 step = 0; step <= 100; ++step )
    {
        const float32 distance = 0.09f + 0.002f * static_cast<float32>( step );
        const float3  aim      = RigIKSolver::computeOffsetAimAxis( axis, offset, distance );
        SW_EXPECT_TRUE( ( aim - previous ).getLength() < 0.03f );
        previous = aim;
    }
    const float3 aim = RigIKSolver::computeOffsetAimAxis( axis, offset, 0.5f ) * 0.5f;
    SW_EXPECT_NEAR( aim._x, 0.1f, 1.0e-5f ); // 원점에서 0.5 m 떨어진 점이 오프셋 선 위에 있다
}

/**
 * @brief [RigIKSolverTest] 닿지 않는 목표로는 늘어나지 않고 그 방향으로 곧게 뻗으며 false 를 반환한다
 */
SW_TEST_CASE( RigIKSolverTest, UnreachableTargetExtendsTowardIt )
{
    RigPoseBuffer pose;
    makeLeg( kBentKnee, kBentFoot, pose );
    const float32 reach = measureSegment( pose, kHip, kKnee ) + measureSegment( pose, kKnee, kFoot );
    const float3  target{ 0.0f, -3.0f, 0.5f };
    SW_EXPECT_FALSE( RigIKSolver::solveTwoBone( pose, kHip, kKnee, kFoot, target, nullptr, RigIKSolver::TwoBoneSettings{}, RigSolveSpace{} ) );

    const float3 expected = kHipPosition + ( target - kHipPosition ).normalized() * reach;
    SW_EXPECT_NEAR( ( pose.getModelPosition( kFoot ) - expected ).getLength(), 0.0f, 1.0e-3f );
    SW_EXPECT_TRUE( measureSegment( pose, kHip, kFoot ) <= reach );
    SW_EXPECT_NEAR( measureSegment( pose, kHip, kKnee ) + measureSegment( pose, kKnee, kFoot ), reach, 1.0e-3f );
    SW_EXPECT_NEAR( ( pose.getModelPosition( kHip ) - kHipPosition ).getLength(), 0.0f, 1.0e-6f ); // 뿌리는 그 자리다
}

/**
 * @brief [RigIKSolverTest] 극점은 가운데 관절을 뿌리 → 목표와 극점이 만드는 평면의 극점 쪽에 두고, 굽는 쪽 방향보다 앞선다
 */
SW_TEST_CASE( RigIKSolverTest, PoleSetsTheBendPlane )
{
    const float3       target{ 0.0f, 0.2f, 0.0f };
    RigIKSolver::TwoBoneSettings forward{};
    forward._bendDirection = float3{ 0.0f, 0.0f, 1.0f };

    for ( const float32 side : { 1.0f, -1.0f } )
    {
        RigPoseBuffer pose;
        makeLeg( kStraightKnee, kStraightFoot, pose );
        const float3 pole{ side, 0.5f, 0.0f };
        SW_EXPECT_TRUE( RigIKSolver::solveTwoBone( pose, kHip, kKnee, kFoot, target, &pole, forward, RigSolveSpace{} ) );
        const float3 knee = pose.getModelPosition( kKnee );
        SW_EXPECT_TRUE( knee._x * side > 0.05f );
        // 평면의 법선(뿌리 → 목표 × 뿌리 → 극점)은 Z 축이다 — 무릎은 평면 위에 있다.
        SW_EXPECT_NEAR( knee._z, 0.0f, 1.0e-3f );
        SW_EXPECT_NEAR( ( pose.getModelPosition( kFoot ) - target ).getLength(), 0.0f, 1.0e-3f );
    }

    // 극점이 목표 방향 위에 있으면 쪽을 정하지 못한다 — 굽는 쪽 방향을 쓴다.
    RigPoseBuffer pose;
    makeLeg( kStraightKnee, kStraightFoot, pose );
    const float3 polePastTarget{ 0.0f, -1.0f, 0.0f };
    SW_EXPECT_TRUE( RigIKSolver::solveTwoBone( pose, kHip, kKnee, kFoot, target, &polePastTarget, forward, RigSolveSpace{} ) );
    SW_EXPECT_TRUE( pose.getModelPosition( kKnee )._z > 0.05f );
}

/**
 * @brief [RigIKSolverTest] 부드러운 펴기는 시작 거리 안의 목표에는 그대로 닿고, 넘으면 지수로 눌러 사슬 길이에 다가가되 넘지 않는다
 * @details 누른 거리 = 시작 + 폭 × ( 1 - exp( -( 거리 - 시작 ) / 폭 ) ), 시작 = 길이 × 비율(애니메이션이 이미 편 거리보다 짧지 않다), 폭 = 길이 - 시작.
 *          끄면(비율 1) 끝까지 곧게 편다.
 */
SW_TEST_CASE( RigIKSolverTest, SoftRatioEasesIntoFullExtension )
{
    RigPoseBuffer reference;
    makeLeg( kFoldedKnee, kFoldedFoot, reference );
    const float32 reach = measureSegment( reference, kHip, kKnee ) + measureSegment( reference, kKnee, kFoot );

    RigIKSolver::TwoBoneSettings soft{};
    soft._softRatio         = 0.9f;
    const float32 softStart = reach * soft._softRatio;
    const float32 softRange = reach - softStart;

    bool bReached = false;
    SW_EXPECT_NEAR( solveBelowHip( 0.8f, soft, bReached ), 0.8f, 1.0e-3f ); // 시작 거리 안: 그대로 닿는다
    SW_EXPECT_TRUE( bReached );

    const float32 expected = softStart + softRange * ( 1.0f - MathUtil::exp( -( reach - softStart ) / softRange ) );
    SW_EXPECT_NEAR( solveBelowHip( reach, soft, bReached ), expected, 1.0e-3f );
    SW_EXPECT_FALSE( bReached ); // 누른 만큼 못 미친다

    // 멀어질수록 더 펴지되 사슬 길이를 넘지 않는다.
    float32 previous = solveBelowHip( 0.85f, soft, bReached );
    for ( const float32 distance : { 0.95f, 1.0f, 1.2f, 3.0f } )
    {
        const float32 extended = solveBelowHip( distance, soft, bReached );
        SW_EXPECT_TRUE( extended > previous );
        SW_EXPECT_TRUE( extended < reach );
        previous = extended;
    }

    // 끄면 같은 목표에서 끝까지 편다.
    const float32 hard = solveBelowHip( reach, RigIKSolver::TwoBoneSettings{}, bReached );
    SW_EXPECT_TRUE( hard > expected + 0.02f );

    // 애니메이션이 이미 시작 거리보다 더 편 다리는 지금 끝 자리가 목표면 그대로다 — 평지에 선 다리를 굽히지 않는다.
    RigPoseBuffer standing;
    makeLeg( kBentKnee, kBentFoot, standing );
    const float3  animatedFoot = standing.getModelPosition( kFoot );
    const float32 animated     = measureSegment( standing, kHip, kFoot );
    (void)RigIKSolver::solveTwoBone( standing, kHip, kKnee, kFoot, animatedFoot, nullptr, soft, RigSolveSpace{} );
    SW_EXPECT_NEAR( measureSegment( standing, kHip, kFoot ), animated, 1.0e-4f );
}

SW_TEST_FILE_END()
