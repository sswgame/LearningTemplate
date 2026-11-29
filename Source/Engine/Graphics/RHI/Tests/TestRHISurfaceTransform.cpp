#include "pch.h"

#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Graphics/RHI/RHISurfaceTransform.h"

#include <type_traits>

// 논리 크기와 실제 이미지 크기는 서로 넘겨지지 않는다. 옮기는 길은 RHISurfaceRotation 하나다.
static_assert( std::is_convertible_v<sw::RHILogicalExtent, sw::RHIPhysicalExtent> == false, "논리 크기를 실제 이미지 크기 자리에 넘길 수 없어야 한다" );
static_assert( std::is_convertible_v<sw::RHIPhysicalExtent, sw::RHILogicalExtent> == false, "실제 이미지 크기를 논리 크기 자리에 넘길 수 없어야 한다" );
static_assert( std::is_convertible_v<sw::RHILogicalRect, sw::RHIPhysicalRect> == false, "논리 사각형을 실제 이미지 사각형 자리에 넘길 수 없어야 한다" );
static_assert( std::is_convertible_v<sw::RHILogicalRect, sw::RHIScissorRect> == false, "논리 사각형을 명령 목록의 가위 자리에 넘길 수 없어야 한다" );
static_assert( std::is_same_v<sw::RHIScissorRect, sw::RHIPhysicalRect>, "가위는 실제 이미지 사각형이어야 mapLogicalRect 결과를 그대로 넘긴다" );
static_assert( std::is_convertible_v<sw::RHILogicalViewport, sw::RHIViewport> == false, "논리 뷰포트를 명령 목록의 뷰포트 자리에 넘길 수 없어야 한다" );

namespace
{
    constexpr sw::RHILogicalExtent kLandscape{ 2400, 1080 };
} // namespace

/**
 * @brief [RHISurfaceTransformTest] 90 · 270 회전만 실제 이미지의 너비 · 높이를 맞바꾼다(화면 쓰기의 렌더 영역 크기)
 */
SW_TEST_CASE( RHISurfaceTransformTest, PhysicalExtentSwapsOnlyForQuarterTurns )
{
    using sw::RHISurfaceTransform;
    const sw::RHISurfaceRotation identity{ RHISurfaceTransform::Identity, kLandscape };
    const sw::RHISurfaceRotation quarter{ RHISurfaceTransform::Rotate90, kLandscape };
    const sw::RHISurfaceRotation half{ RHISurfaceTransform::Rotate180, kLandscape };
    const sw::RHISurfaceRotation threeQuarter{ RHISurfaceTransform::Rotate270, kLandscape };
    SW_EXPECT_TRUE( identity.isIdentity() );
    SW_EXPECT_FALSE( half.isIdentity() );
    SW_EXPECT_TRUE( ( sw::RHIPhysicalExtent{ 2400, 1080 } == identity.getPhysicalExtent() ) );
    SW_EXPECT_TRUE( ( sw::RHIPhysicalExtent{ 1080, 2400 } == quarter.getPhysicalExtent() ) );
    SW_EXPECT_TRUE( ( sw::RHIPhysicalExtent{ 2400, 1080 } == half.getPhysicalExtent() ) );
    SW_EXPECT_TRUE( ( sw::RHIPhysicalExtent{ 1080, 2400 } == threeQuarter.getPhysicalExtent() ) );
}

/**
 * @brief [RHISurfaceTransformTest] 회전 수가 시계 방향 90 도 단위다(셰이더 CommonMath::rotateClipToSurface 의 갈래 순서)
 * @details 풀스크린은 `draw( 3, 3 × 회전 수 )` 로, 캔버스는 루트 상수로 넘긴다. 순서가 어긋나면 90 · 270 이 맞바뀌어 화면이 거꾸로 선다.
 */
SW_TEST_CASE( RHISurfaceTransformTest, QuarterTurnsCountClockwiseSteps )
{
    using sw::RHISurfaceTransform;
    SW_EXPECT_EQUAL( 0u, ( sw::RHISurfaceRotation{ RHISurfaceTransform::Identity, kLandscape }.getQuarterTurns() ) );
    SW_EXPECT_EQUAL( 1u, ( sw::RHISurfaceRotation{ RHISurfaceTransform::Rotate90, kLandscape }.getQuarterTurns() ) );
    SW_EXPECT_EQUAL( 2u, ( sw::RHISurfaceRotation{ RHISurfaceTransform::Rotate180, kLandscape }.getQuarterTurns() ) );
    SW_EXPECT_EQUAL( 3u, ( sw::RHISurfaceRotation{ RHISurfaceTransform::Rotate270, kLandscape }.getQuarterTurns() ) );
}

/**
 * @brief [RHISurfaceTransformTest] 뷰포트 · 시저 사각형이 Android pre-rotation 지침의 식대로 옮겨지고, 논리 전체는 실제 전체가 된다
 * @details 논리 2400x1080(가로) 화면의 (100, 50, 500, 400) 사각형은 90 이면 실제 1080x2400 의 (1080 - 400 - 50, 100, 400, 500) 이다.
 */
SW_TEST_CASE( RHISurfaceTransformTest, LogicalRectMapsToPhysicalViewport )
{
    using sw::RHISurfaceTransform;
    const sw::RHILogicalRect rect{ 100, 50, 500, 400 };

    const sw::RHIPhysicalRect identity = sw::RHISurfaceRotation{ RHISurfaceTransform::Identity, kLandscape }.mapLogicalRect( rect );
    SW_EXPECT_EQUAL( 100u, identity._x );
    SW_EXPECT_EQUAL( 50u, identity._y );
    SW_EXPECT_EQUAL( 500u, identity._width );
    SW_EXPECT_EQUAL( 400u, identity._height );

    const sw::RHIPhysicalRect quarter = sw::RHISurfaceRotation{ RHISurfaceTransform::Rotate90, kLandscape }.mapLogicalRect( rect );
    SW_EXPECT_EQUAL( 630u, quarter._x );
    SW_EXPECT_EQUAL( 100u, quarter._y );
    SW_EXPECT_EQUAL( 400u, quarter._width );
    SW_EXPECT_EQUAL( 500u, quarter._height );

    const sw::RHIPhysicalRect half = sw::RHISurfaceRotation{ RHISurfaceTransform::Rotate180, kLandscape }.mapLogicalRect( rect );
    SW_EXPECT_EQUAL( 1800u, half._x );
    SW_EXPECT_EQUAL( 630u, half._y );

    const sw::RHIPhysicalRect threeQuarter = sw::RHISurfaceRotation{ RHISurfaceTransform::Rotate270, kLandscape }.mapLogicalRect( rect );
    SW_EXPECT_EQUAL( 50u, threeQuarter._x );
    SW_EXPECT_EQUAL( 1800u, threeQuarter._y );
    SW_EXPECT_EQUAL( 400u, threeQuarter._width );
    SW_EXPECT_EQUAL( 500u, threeQuarter._height );

    // 논리 전체 사각형은 실제 이미지 전체다(화면 쓰기의 전체 가위)
    const sw::RHISurfaceRotation full{ RHISurfaceTransform::Rotate270, kLandscape };
    const sw::RHIPhysicalRect    whole    = full.mapLogicalRect( sw::RHILogicalRect{ 0, 0, kLandscape._width, kLandscape._height } );
    const sw::RHIPhysicalExtent  physical = full.getPhysicalExtent();
    SW_EXPECT_EQUAL( 0u, whole._x );
    SW_EXPECT_EQUAL( 0u, whole._y );
    SW_EXPECT_EQUAL( physical._width, whole._width );
    SW_EXPECT_EQUAL( physical._height, whole._height );
}

/**
 * @brief [RHISurfaceTransformTest] 논리 뷰포트가 사각형과 같은 식으로 옮겨지고 소수 픽셀 · 깊이 범위를 지킨다(Present 의 화면 사각형)
 * @details 2400x1080 의 (100.5, 50, 500, 400) 은 90 이면 (630, 100.5, 400, 500), 270 이면 (50, 1799.5, 400, 500) 이다.
 */
SW_TEST_CASE( RHISurfaceTransformTest, LogicalViewportMapsLikeRect )
{
    using sw::RHISurfaceTransform;
    sw::RHILogicalViewport viewport{};
    viewport._x        = 100.5f;
    viewport._y        = 50.0f;
    viewport._width    = 500.0f;
    viewport._height   = 400.0f;
    viewport._minDepth = 0.25f;
    viewport._maxDepth = 0.75f;

    const sw::RHIViewport identity = sw::RHISurfaceRotation{ RHISurfaceTransform::Identity, kLandscape }.mapLogicalViewport( viewport );
    SW_EXPECT_EQUAL( 100.5f, identity._x );
    SW_EXPECT_EQUAL( 500.0f, identity._width );
    SW_EXPECT_EQUAL( 0.25f, identity._minDepth );
    SW_EXPECT_EQUAL( 0.75f, identity._maxDepth );

    const sw::RHIViewport quarter = sw::RHISurfaceRotation{ RHISurfaceTransform::Rotate90, kLandscape }.mapLogicalViewport( viewport );
    SW_EXPECT_EQUAL( 630.0f, quarter._x );
    SW_EXPECT_EQUAL( 100.5f, quarter._y );
    SW_EXPECT_EQUAL( 400.0f, quarter._width );
    SW_EXPECT_EQUAL( 500.0f, quarter._height );

    const sw::RHIViewport half = sw::RHISurfaceRotation{ RHISurfaceTransform::Rotate180, kLandscape }.mapLogicalViewport( viewport );
    SW_EXPECT_EQUAL( 1799.5f, half._x );
    SW_EXPECT_EQUAL( 630.0f, half._y );

    const sw::RHIViewport threeQuarter = sw::RHISurfaceRotation{ RHISurfaceTransform::Rotate270, kLandscape }.mapLogicalViewport( viewport );
    SW_EXPECT_EQUAL( 50.0f, threeQuarter._x );
    SW_EXPECT_EQUAL( 1799.5f, threeQuarter._y );
    SW_EXPECT_EQUAL( 400.0f, threeQuarter._width );
    SW_EXPECT_EQUAL( 500.0f, threeQuarter._height );
}

/**
 * @brief [RHISurfaceTransformTest] 대상 밖으로 나간 가위는 논리 크기 안으로 잘린 뒤 옮겨진다. 변이: 자르기를 빼면 `실제 크기 - 너비 - y` 가 넘쳐 40 억 근처 값이 나와 진다.
 * @details 2400x1080 화면의 (2300, 1000, 500, 400) 은 (2300, 1000, 100, 80) 으로 잘린다. 90 이면 실제 1080x2400 의 (1080 - 80 - 1000, 2300, 80, 100) 이다.
 */
SW_TEST_CASE( RHISurfaceTransformTest, OutOfTargetRectIsClippedBeforeMapping )
{
    using sw::RHISurfaceTransform;
    const sw::RHILogicalRect partial{ 2300, 1000, 500, 400 };

    const sw::RHIPhysicalRect quarter = sw::RHISurfaceRotation{ RHISurfaceTransform::Rotate90, kLandscape }.mapLogicalRect( partial );
    SW_EXPECT_EQUAL( 0u, quarter._x );
    SW_EXPECT_EQUAL( 2300u, quarter._y );
    SW_EXPECT_EQUAL( 80u, quarter._width );
    SW_EXPECT_EQUAL( 100u, quarter._height );

    const sw::RHIPhysicalRect half = sw::RHISurfaceRotation{ RHISurfaceTransform::Rotate180, kLandscape }.mapLogicalRect( partial );
    SW_EXPECT_EQUAL( 0u, half._x );
    SW_EXPECT_EQUAL( 0u, half._y );
    SW_EXPECT_EQUAL( 100u, half._width );
    SW_EXPECT_EQUAL( 80u, half._height );

    const sw::RHIPhysicalRect threeQuarter = sw::RHISurfaceRotation{ RHISurfaceTransform::Rotate270, kLandscape }.mapLogicalRect( partial );
    SW_EXPECT_EQUAL( 1000u, threeQuarter._x );
    SW_EXPECT_EQUAL( 0u, threeQuarter._y );

    // 대상 밖으로 다 나간 사각형과 너비가 부호 없는 최댓값인 사각형도 넘치지 않는다
    const sw::RHIPhysicalRect outside = sw::RHISurfaceRotation{ RHISurfaceTransform::Rotate90, kLandscape }.mapLogicalRect( sw::RHILogicalRect{ 3000, 2000, 10, 10 } );
    SW_EXPECT_EQUAL( 0u, outside._width );
    SW_EXPECT_EQUAL( 0u, outside._height );
    SW_EXPECT_TRUE( outside._x <= 1080u && outside._y <= 2400u );
    const sw::RHIPhysicalRect wide = sw::RHISurfaceRotation{ RHISurfaceTransform::Rotate180, kLandscape }.mapLogicalRect( sw::RHILogicalRect{ 0, 0, 0xFFFFFFFFu, 0xFFFFFFFFu } );
    SW_EXPECT_EQUAL( 0u, wide._x );
    SW_EXPECT_EQUAL( 2400u, wide._width );
    SW_EXPECT_EQUAL( 1080u, wide._height );
}
