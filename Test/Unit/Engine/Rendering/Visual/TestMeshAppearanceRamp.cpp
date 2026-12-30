#include "pch.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestMeshAppearanceRamp )

// MeshAppearanceRampTest — 메시 디더 등장 램프: 시간 0 인 걸음은 램프를 끝내지 않고 1 에서만 끝난다. 기다리기와 다시 나타나기 요청(nogpu).

/**
 * @brief [MeshAppearanceRampTest] 0 에서 오르기 시작한 램프는 시간 0 인 걸음에 끝나지 않고 1 에 닿을 때 끝난다 — 예전에는 0 에서 끝난 것으로 굳어 플레이어 몸이 그림자만 남았다
 */
SW_TEST_CASE( MeshAppearanceRampTest, RisingRampFromZeroSurvivesZeroDeltaAndEndsAtOne )
{
    sw::MeshComponent::FadeRamp ramp;
    SW_EXPECT_EQUAL( 1.0f, ramp.getAlpha() );
    SW_EXPECT_FALSE( ramp.step( 1.0f ) ); // 시작하지 않은 램프는 할 일이 없다
    ramp.start( sw::Duration::fromMilliseconds( 250 ) );
    SW_EXPECT_TRUE( ramp.step( 0.0f ) );
    SW_EXPECT_EQUAL( 0.0f, ramp.getAlpha() );
    SW_EXPECT_TRUE( ramp.isPending() );
    SW_EXPECT_TRUE( ramp.step( 0.125f ) );
    SW_EXPECT_NEAR( 0.5f, ramp.getAlpha(), 1e-6f );
    ramp.start( sw::Duration::fromMilliseconds( 250 ) ); // 진행 중이면 지금 값에서 잇는다
    SW_EXPECT_NEAR( 0.5f, ramp.getAlpha(), 1e-6f );
    SW_EXPECT_FALSE( ramp.step( 0.5f ) );
    SW_EXPECT_EQUAL( 1.0f, ramp.getAlpha() );
    SW_EXPECT_FALSE( ramp.isPending() );
}

/**
 * @brief [MeshAppearanceRampTest] 기다리는 램프는 시간이 흘러도 0 에 머물고, 시간 0 으로 시작하면 바로 다 보이며, 다시 나타나기 요청은 한 번만 꺼내진다
 */
SW_TEST_CASE( MeshAppearanceRampTest, HeldRampWaitsForStartAndRestartRequestIsTakenOnce )
{
    sw::MeshComponent::FadeRamp ramp;
    ramp.start( sw::Duration::fromMilliseconds( 250 ) );
    ramp.hold();
    SW_EXPECT_TRUE( ramp.isHeld() );
    SW_EXPECT_TRUE( ramp.isPending() );
    SW_EXPECT_FALSE( ramp.step( 1.0f ) );
    SW_EXPECT_EQUAL( 0.0f, ramp.getAlpha() );

    ramp.start( sw::Duration::zero() );
    SW_EXPECT_EQUAL( 1.0f, ramp.getAlpha() );
    SW_EXPECT_FALSE( ramp.isPending() );

    SW_EXPECT_FALSE( ramp.takeRestartRequest() );
    ramp.requestRestart();
    SW_EXPECT_TRUE( ramp.takeRestartRequest() );
    SW_EXPECT_FALSE( ramp.takeRestartRequest() );
}

SW_TEST_FILE_END()
