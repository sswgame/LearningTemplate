#include "pch.h"

#include "Game/Framework/Runtime/Character/Movement/MoveAnimationComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestMoveAnimation )
using namespace sw;

namespace
{
    /** @struct MoveAnimationComponentTestAccess @brief `MoveAnimationComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MoveAnimationComponentTestAccess
    {
        static constexpr const utf8* kSmoothSpeed = "smoothSpeed";

        static float32 smoothSpeed( float32 previousSpeed, float32 stepDistance, float32 deltaTime, Duration smoothingSeconds ) { return test::ReflectedMethod<float32( float32, float32, float32, Duration )>::callStatic<MoveAnimationComponent>( kSmoothSpeed, previousSpeed, stepDistance, deltaTime, smoothingSeconds ); }
    };
} // namespace

// MoveAnimationTest — 움직인 거리에서 고르게 한 속도(nogpu). 요 돌리기는 OrientationUtil::turnTowardAngle 테스트가 본다.

/**
 * @brief [MoveAnimationTest] 고르기 0 은 그 걸음의 속도 그대로, 고르기가 있으면 목표 쪽으로 일부만 가고 멈춘 프레임(시간 0)은 이전 값 그대로다
 */
SW_TEST_CASE( MoveAnimationTest, SmoothSpeedFollowsSteps )
{
    SW_EXPECT_NEAR( 2.0f, MoveAnimationComponentTestAccess::smoothSpeed( 0.0f, 0.2f, 0.1f, sw::Duration::zero() ), 1e-5f );
    const float32 smoothed = MoveAnimationComponentTestAccess::smoothSpeed( 0.0f, 0.2f, 0.1f, sw::Duration::fromSeconds( 0.15 ) );
    SW_EXPECT_TRUE( 0.0f < smoothed && smoothed < 2.0f );
    SW_EXPECT_NEAR( 1.5f, MoveAnimationComponentTestAccess::smoothSpeed( 1.5f, 0.0f, 0.0f, sw::Duration::fromSeconds( 0.15 ) ), 1e-6f );
}

SW_TEST_FILE_END()
