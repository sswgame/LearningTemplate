#include "pch.h"

#include "Engine/Rendering/Graphics/View/LODView.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/View/LODTestView.h"

SW_TEST_FILE_BEGIN( TestLODView )

using namespace sw;

SW_TEST_CASE( LODViewTest, ScreenSizeIsRadiusOverDistanceForNinetyDegrees )
{
    const LODView view = test::LODTestView::make( 100.0f );
    SW_EXPECT_NEAR( 0.1f, LODView::computeScreenSize( view, float3{ 0.0f, 0.0f, 0.0f }, 1.0f ), 1.0e-4f );
    SW_EXPECT_NEAR( 0.2f, LODView::computeScreenSize( view, float3{ 0.0f, 0.0f, 0.0f }, 2.0f ), 1.0e-4f );
}

SW_TEST_CASE( LODViewTest, OutsideFrustumIsZeroAndEyeInsideIsOne )
{
    const LODView view = test::LODTestView::make( 100.0f );
    SW_EXPECT_EQUAL( 0.0f, LODView::computeScreenSize( view, float3{ 0.0f, 0.0f, -30.0f }, 1.0f ) ); // 눈 뒤
    SW_EXPECT_EQUAL( 1.0f, LODView::computeScreenSize( view, float3{ 0.0f, 0.0f, -10.0f }, 1.0f ) ); // 눈이 구 안
}

/** @brief [LODViewTest] 구 중심이 카메라 뒤인데 절두체에 걸치면 허용 오차를 눈까지의 거리로 잰다(gpu_cull.hlsl computeViewDepth 와 같은 식). 눈이 구 안이면 0 이다 */
SW_TEST_CASE( LODViewTest, AllowedErrorBehindCameraUsesEyeDistance )
{
    const LODView view = test::LODTestView::make( 100.0f );
    SW_EXPECT_NEAR( 0.01f * MathUtil::sqrt( 1.01f ), LODView::computeAllowedError( view, float3{ 1.0f, 0.0f, -10.1f }, 0.9f, 0.01f ), 1.0e-5f );
    SW_EXPECT_EQUAL( 0.0f, LODView::computeAllowedError( view, float3{ 1.0f, 0.0f, -10.1f }, 1.1f, 0.01f ) );
}

SW_TEST_FILE_END()
