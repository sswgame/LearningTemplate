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

SW_TEST_FILE_END()
