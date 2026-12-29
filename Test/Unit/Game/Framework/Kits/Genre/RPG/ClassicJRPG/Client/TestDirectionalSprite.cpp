#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Game/Framework/Kits/Genre/RPG/ClassicJRPG/Client/DirectionalSpriteComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestDirectionalSprite )

// DirectionalSpriteTest — 카메라 각도로 고르는 방향 클립: 카메라에서 본 몸의 방향이 `FacingDirection` 넷 중 하나가 되고, 같은 몸도 카메라가 돌면 다른 클립이 된다. nogpu.

using namespace sw;

namespace
{
    /** @struct DirectionalSpriteComponentTestAccess @brief `DirectionalSpriteComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct DirectionalSpriteComponentTestAccess
    {
        static constexpr const utf8* kPickDirection = "pickDirection";

        static FacingDirection pickDirection( float32 facingYaw, float32 cameraYaw ) { return test::ReflectedMethod<FacingDirection( float32, float32 )>::callStatic<DirectionalSpriteComponent>( kPickDirection, facingYaw, cameraYaw ); }
    };

    constexpr float32 kNorth = 0.0f;              ///< +Z 를 본다(요 규칙 atan2( x, z ))
    constexpr float32 kEast  = MathUtil::kHalfPi; ///< +X
    constexpr float32 kSouth = MathUtil::kPi;     ///< -Z
    constexpr float32 kWest  = -MathUtil::kHalfPi;
} // namespace

/** @brief [DirectionalSpriteTest] 카메라가 +Z 를 볼 때: 카메라로 오는 몸은 Down, 멀어지는 몸은 Up, 화면 오른쪽(+X)으로 가는 몸은 Right, 왼쪽은 Left 다 */
SW_TEST_CASE( DirectionalSpriteTest, DirectionIsTheBodyFacingSeenFromTheCamera )
{
    SW_EXPECT_EQUAL( FacingDirection::Up, DirectionalSpriteComponentTestAccess::pickDirection( kNorth, kNorth ) );
    SW_EXPECT_EQUAL( FacingDirection::Down, DirectionalSpriteComponentTestAccess::pickDirection( kSouth, kNorth ) );
    SW_EXPECT_EQUAL( FacingDirection::Right, DirectionalSpriteComponentTestAccess::pickDirection( kEast, kNorth ) );
    SW_EXPECT_EQUAL( FacingDirection::Left, DirectionalSpriteComponentTestAccess::pickDirection( kWest, kNorth ) );
}

/** @brief [DirectionalSpriteTest] 같은 쪽(+X)을 보는 몸도 카메라가 돌면 클립이 바뀐다 — 뒤에서 보면 Up, 앞에서 보면 Down, 반대편에서 보면 Left 다 */
SW_TEST_CASE( DirectionalSpriteTest, TurningTheCameraChangesTheClipOfTheSameBody )
{
    SW_EXPECT_EQUAL( FacingDirection::Right, DirectionalSpriteComponentTestAccess::pickDirection( kEast, kNorth ) );
    SW_EXPECT_EQUAL( FacingDirection::Up, DirectionalSpriteComponentTestAccess::pickDirection( kEast, kEast ) );
    SW_EXPECT_EQUAL( FacingDirection::Down, DirectionalSpriteComponentTestAccess::pickDirection( kEast, kWest ) );
    SW_EXPECT_EQUAL( FacingDirection::Left, DirectionalSpriteComponentTestAccess::pickDirection( kEast, kSouth ) );
    // 한 바퀴 넘게 돈 각도도 같은 방향이다
    SW_EXPECT_EQUAL( FacingDirection::Right, DirectionalSpriteComponentTestAccess::pickDirection( kEast + MathUtil::kTwoPi, kNorth ) );
    SW_EXPECT_EQUAL( FacingDirection::Right, DirectionalSpriteComponentTestAccess::pickDirection( kEast, kNorth - MathUtil::kTwoPi ) );
}

/** @brief [DirectionalSpriteTest] 사분면의 경계(45 도) 안쪽은 가까운 축의 방향이다 — 비스듬한 카메라(요 45 도)에서도 넷으로 갈린다 */
SW_TEST_CASE( DirectionalSpriteTest, ObliqueAnglesSnapToTheNearestOfFourDirections )
{
    SW_EXPECT_EQUAL( FacingDirection::Up, DirectionalSpriteComponentTestAccess::pickDirection( 40.0f * MathUtil::kDegreeToRadian, kNorth ) );
    SW_EXPECT_EQUAL( FacingDirection::Right, DirectionalSpriteComponentTestAccess::pickDirection( 50.0f * MathUtil::kDegreeToRadian, kNorth ) );
    SW_EXPECT_EQUAL( FacingDirection::Right, DirectionalSpriteComponentTestAccess::pickDirection( 130.0f * MathUtil::kDegreeToRadian, kNorth ) );
    SW_EXPECT_EQUAL( FacingDirection::Down, DirectionalSpriteComponentTestAccess::pickDirection( 140.0f * MathUtil::kDegreeToRadian, kNorth ) );
    // 카메라 요 45 도: +X 로 걷는 몸은 화면 오른쪽 위(45 도)라 경계다 — 5 도씩 비켜서 본다
    constexpr float32 kCameraYaw = 45.0f * MathUtil::kDegreeToRadian;
    SW_EXPECT_EQUAL( FacingDirection::Up, DirectionalSpriteComponentTestAccess::pickDirection( 85.0f * MathUtil::kDegreeToRadian, kCameraYaw ) );
    SW_EXPECT_EQUAL( FacingDirection::Right, DirectionalSpriteComponentTestAccess::pickDirection( 95.0f * MathUtil::kDegreeToRadian, kCameraYaw ) );
    SW_EXPECT_EQUAL( FacingDirection::Left, DirectionalSpriteComponentTestAccess::pickDirection( -40.0f * MathUtil::kDegreeToRadian, kCameraYaw ) );
    SW_EXPECT_EQUAL( FacingDirection::Down, DirectionalSpriteComponentTestAccess::pickDirection( 225.0f * MathUtil::kDegreeToRadian, kCameraYaw ) );
}

/** @brief [DirectionalSpriteTest] 방향 애니메이션의 이름은 줄기 뒤에 `_` 와 방향의 열거자 이름이고(`walk_Down`), (방향, 움직임) 짝마다 번호가 다르다 — 뷰 둘이 이 꼴 하나를 쓴다 */
SW_TEST_CASE( DirectionalSpriteTest, AnimationNameIsStemThenDirection )
{
    string name = "walk";
    FacingDirectionInfo::appendAnimationSuffix( name, FacingDirection::Down );
    SW_EXPECT_EQUAL( string( "walk_Down" ), name );
    string idle = "idle";
    FacingDirectionInfo::appendAnimationSuffix( idle, FacingDirection::Left );
    SW_EXPECT_EQUAL( string( "idle_Left" ), idle );

    SW_EXPECT_TRUE( FacingDirectionInfo::makeAnimationKey( FacingDirection::Down, false ) != FacingDirectionInfo::makeAnimationKey( FacingDirection::Down, true ) );
    SW_EXPECT_TRUE( FacingDirectionInfo::makeAnimationKey( FacingDirection::Up, true ) != FacingDirectionInfo::makeAnimationKey( FacingDirection::Right, true ) );
}

SW_TEST_FILE_END()
