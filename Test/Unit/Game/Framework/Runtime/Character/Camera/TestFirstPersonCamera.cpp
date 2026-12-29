// FirstPersonCameraTest — 1인칭 카메라의 상태 바이트 읽기(nogpu).
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Character/Camera/FirstPersonCameraComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestFirstPersonCamera )

using namespace sw;

namespace
{
    /** @struct FirstPersonCameraComponentTestAccess @brief `FirstPersonCameraComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct FirstPersonCameraComponentTestAccess
    {
        static constexpr const utf8* kComputeViewModelLocalPosition = "computeViewModelLocalPosition";
        static constexpr const utf8* kComputeMagnifiedFieldOfView = "computeMagnifiedFieldOfView";

        static float3  computeViewModelLocalPosition( const float3& offset, float32 reach, const float3& kickOffset, float32 kick ) { return test::ReflectedMethod<float3( const float3&, float32, const float3&, float32 )>::callStatic<FirstPersonCameraComponent>( kComputeViewModelLocalPosition, offset, reach, kickOffset, kick ); }
        static Radians computeMagnifiedFieldOfView( Radians fieldOfView, float32 magnification ) { return test::ReflectedMethod<Radians( Radians, float32 )>::callStatic<FirstPersonCameraComponent>( kComputeMagnifiedFieldOfView, fieldOfView, magnification ); }
    };
} // namespace

/**
 * @brief [FirstPersonCameraTest] 끝이 잘린 상태 바이트는 거절하고, 앞 칸(눈 자리)만 읽힌 채 남지 않고 읽기 전 값으로 돌아간다
 */
SW_TEST_CASE( FirstPersonCameraTest, TruncatedStateLeavesEyeUntouched )
{
    GameObjectManager manager;
    GameObject*       pViewer = manager.createGameObject( hashed_string( "Viewer" ) );
    SW_REQUIRE_NOT_NULL( pViewer );
    FirstPersonCameraComponent* pCamera = pViewer->addComponent<FirstPersonCameraComponent>();
    SW_REQUIRE_NOT_NULL( pCamera );

    pCamera->setEyePosition( float3{ 1.0f, 2.0f, 3.0f } );
    Archive written;
    pCamera->writeState( written );

    pCamera->setEyePosition( float3{ 7.0f, 8.0f, 9.0f } );
    Archive truncated( written.getData(), written.getSize() - 1 );
    SW_EXPECT_FALSE( pCamera->readState( truncated ) );
    SW_EXPECT_EQUAL( 7.0f, pCamera->getEyePosition()._x );
    SW_EXPECT_EQUAL( 9.0f, pCamera->getEyePosition()._z );
}

/** @brief [FirstPersonCameraTest] 4 배 확대는 화면 높이의 탄젠트를 1/4 로 만들고, 1 배 아래는 확대하지 않습니다 */
SW_TEST_CASE( FirstPersonCameraTest, MagnificationNarrowsTheFieldOfView )
{
    const Radians fieldOfView = Radians::fromDegrees( 80.0f );
    const Radians magnified   = FirstPersonCameraComponentTestAccess::computeMagnifiedFieldOfView( fieldOfView, 4.0f );
    SW_EXPECT_NEAR( MathUtil::tan( fieldOfView.radians() * 0.5f ) / 4.0f, MathUtil::tan( magnified.radians() * 0.5f ), 1.0e-5f );
    SW_EXPECT_NEAR( fieldOfView.radians(), FirstPersonCameraComponentTestAccess::computeMagnifiedFieldOfView( fieldOfView, 0.5f ).radians(), 1.0e-5f );
}

namespace
{
    /**
     * @brief 사격장 1인칭에서 시점 총을 잡는 두 손의 자리입니다(카메라 공간 — 오른쪽 · 위 · 앞, m). 데이터에서 셈한 값이다.
     * @details 눈은 발 위 `Eyes` 소켓 높이(1.687), 어깨는 UBC 레퍼런스 포즈의 `upperarm_l` · `upperarm_r` 에 리그 `ViewTorsoTurn`(`spine_01` 둘레 숙임 20° · 돌림 30°)을 건 자리,
     *          소켓은 시점 총(요 180° · 스케일 0.5)에 실린 `gun_rifle.sockets.xml` 의 SupportHand · Grip, 팔은 `upperarm → lowerarm → hand` 0.2511 + 0.2436 이다.
     */
    struct ViewGunHands
    {
        static constexpr float32 kArmLength  = 0.4947f;
        static constexpr float32 kReachLimit = 0.03f;                                                         ///< 시나리오 `shooter_3d_body_shape_hands` 의 `Shooter.HandReachError` 한도
        static constexpr float32 kShortRatio = ( 0.2511f * 0.94f + 0.2436f * 0.94f * 0.94f ) / kArmLength; ///< `Arm.Length` 짧은 쪽 — 두 본의 0.94 가 손목까지 겹친다(0.912)

        float3 _offset{ 0.16f, -0.15f, 0.42f }; ///< 씬의 `_viewModelOffset`
        float3 _leftShoulder{ -0.1455f, -0.2348f, 0.1651f };
        float3 _rightShoulder{ 0.2217f, -0.2348f, -0.0469f };
        float3 _supportOnGun{ 0.0f, -0.005f, 0.13f };
        float3 _gripOnGun{ 0.0f, 0.0f, -0.025f };

        /** @brief 팔 길이 비 @p armRatio 인 몸이 비 @p reach 로 둔 시점 총을 잡을 때, 두 손 가운데 더 못 미치는 거리입니다(닿으면 0 — 리그 `reach_error`). */
        [[nodiscard]] float32 computeReachError( float32 armRatio, float32 reach ) const
        {
            const float3  gun   = FirstPersonCameraComponentTestAccess::computeViewModelLocalPosition( _offset, reach, float3{}, 0.0f );
            const float32 left  = ( gun + _supportOnGun - _leftShoulder ).getLength() - kArmLength * armRatio;
            const float32 right = ( gun + _gripOnGun - _rightShoulder ).getLength() - kArmLength * armRatio;
            return MathUtil::max( 0.0f, MathUtil::max( left, right ) );
        }
    };
} // namespace

/** @brief [FirstPersonCameraTest] 팔 길이 비는 오프셋 전체에 곱해 뷰 모델을 눈 쪽으로 당기고(화면 자리는 그대로), 반동은 그 자리에서 민다 */
SW_TEST_CASE( FirstPersonCameraTest, ReachPullsTheViewModelAlongTheEyeLine )
{
    const float3 offset{ 0.16f, -0.15f, 0.42f };
    const float3 kickOffset{ 0.0f, 0.005f, -0.05f };
    const float3 rest = FirstPersonCameraComponentTestAccess::computeViewModelLocalPosition( offset, 1.0f, kickOffset, 0.0f );
    SW_EXPECT_EQUAL( offset._x, rest._x ); // 기본 팔 · 반동 없음은 오프셋 그대로다(골든이 바뀌지 않는다)
    SW_EXPECT_EQUAL( offset._y, rest._y );
    SW_EXPECT_EQUAL( offset._z, rest._z );

    const float3 closer = FirstPersonCameraComponentTestAccess::computeViewModelLocalPosition( offset, 0.9f, kickOffset, 0.0f );
    SW_EXPECT_NEAR( closer.getLength(), offset.getLength() * 0.9f, 1.0e-6f );
    SW_EXPECT_NEAR( closer._x / closer._z, offset._x / offset._z, 1.0e-6f ); // 투영한 자리가 같다
    SW_EXPECT_NEAR( closer._y / closer._z, offset._y / offset._z, 1.0e-6f );

    const float3 kicked = FirstPersonCameraComponentTestAccess::computeViewModelLocalPosition( offset, 0.9f, kickOffset, 0.5f );
    SW_EXPECT_NEAR( ( kicked - closer - kickOffset * 0.5f ).getLength(), 0.0f, 1.0e-6f );
}

/**
 * @brief [FirstPersonCameraTest] 짧은 팔(체형 `Arm.Length` 짧은 쪽)은 제자리의 시점 총에 한도보다 멀고, 팔 길이 비만큼 당긴 총에는 한도 안으로 닿는다
 * @details 결함: 총을 당기지 않아 짧은 팔이 닿지 못했고, 닿게 하려고 체형 극값을 좁혀 두었다(시나리오 `shooter_3d_body_shape_hands` ⑸).
 */
SW_TEST_CASE( FirstPersonCameraTest, ShortArmsReachTheViewGunPulledByTheirRatio )
{
    const ViewGunHands hands;
    SW_EXPECT_TRUE( hands.computeReachError( 1.0f, 1.0f ) <= ViewGunHands::kReachLimit ); // 기본 팔은 닿는다(리그 값을 그렇게 맞췄다)
    SW_EXPECT_TRUE( hands.computeReachError( ViewGunHands::kShortRatio, 1.0f ) > ViewGunHands::kReachLimit );
    SW_EXPECT_TRUE( hands.computeReachError( ViewGunHands::kShortRatio, ViewGunHands::kShortRatio ) <= ViewGunHands::kReachLimit );
    // 당긴 총은 비가 0.80 까지 내려가도 한도 안이다 — 눈과 어깨가 떨어져 있어 비 0.01 마다 1 mm 쯤 남는다.
    for ( int32 percent = 80; percent <= 100; ++percent )
    {
        const float32 ratio = static_cast<float32>( percent ) * 0.01f;
        SW_EXPECT_TRUE( hands.computeReachError( ratio, ratio ) <= ViewGunHands::kReachLimit );
    }
}

SW_TEST_FILE_END()
