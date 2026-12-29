// DialogueCameraTest — 대화 카메라의 샷 계산: 화자를 보는가, 화자와 상대가 바뀌어도 대화선의 같은 쪽에 머무는가(nogpu). 시점이 실제로 바뀌고 돌아오는지는 시나리오 customize_race 가 본다.
#include "pch.h"

#include "Core/Math/VectorMath.h"

#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Gameplay/Dialogue/DialogueCameraComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestDialogueCamera )

using namespace sw;

namespace
{
    /** @struct DialogueCameraComponentTestAccess @brief `DialogueCameraComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct DialogueCameraComponentTestAccess
    {
        static constexpr const utf8* kTryComputeShot = "tryComputeShot";

        static bool tryComputeShot( const DialogueCameraComponent& self, const float3& speakerHead, const float3& listenerHead, float3& inoutSide, CameraViewOverride& outShot ) { return test::ReflectedMethod<bool( const float3&, const float3&, float3&, CameraViewOverride& )>::call( self, kTryComputeShot, speakerHead, listenerHead, inoutSide, outShot ); }
    };
} // namespace

/** @brief [DialogueCameraTest] 첫 샷은 보던 쪽에서, 되받는 샷도 같은 쪽에서 화자를 본다. 머리가 겹치면 샷이 없다 */
SW_TEST_CASE( DialogueCameraTest, ShotKeepsOneSideOfTheLine )
{
    GameObject              owner;
    DialogueCameraComponent camera{ owner };

    const float3       left{ -2.0f, 1.55f, 0.0f };
    const float3       right{ 0.0f, 1.55f, 0.0f };
    float3             side{ 0.0f, 0.0f, -5.0f }; // 보던 카메라가 있던 쪽(-Z)
    CameraViewOverride first{};
    CameraViewOverride second{};
    SW_REQUIRE_TRUE( DialogueCameraComponentTestAccess::tryComputeShot( camera, left, right, side, first ) );
    SW_EXPECT_TRUE( first._position._z < 0.0f );
    SW_EXPECT_TRUE( first._position._x > left._x ); // 상대 쪽에서 화자를 본다
    SW_EXPECT_TRUE( first._euler._y < 0.0f );       // 요 0 은 +Z, -X 쪽 화자는 음의 요

    SW_REQUIRE_TRUE( DialogueCameraComponentTestAccess::tryComputeShot( camera, right, left, side, second ) );
    SW_EXPECT_TRUE( second._position._z < 0.0f ); // 180 도 규칙
    SW_EXPECT_TRUE( second._position._x < right._x );
    SW_EXPECT_TRUE( second._euler._y > 0.0f );

    CameraViewOverride none{};
    SW_EXPECT_FALSE( DialogueCameraComponentTestAccess::tryComputeShot( camera, left, left, side, none ) );
}

SW_TEST_FILE_END()
