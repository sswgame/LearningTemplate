#include "pch.h"

#include "Core/Math/MatrixMath.h"
#include "Core/Math/Ray.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Rendering/Graphics/View/SceneViewQuery.h"
#include "Engine/UI/Layout/BoxPanel.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/World/UIWidgetComponentSubsystem.h"
#include "Engine/UI/World/WidgetComponent.h"
#include "Engine/UI/World/WorldWidgetHit.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Math/RayTestInput.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestWorldWidgetHit )
using namespace sw;

namespace
{
    /** @struct UIWorldPointerRouterTestAccess @brief `UIWorldPointerRouter` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct UIWorldPointerRouterTestAccess
    {
        static constexpr const utf8* kResolveCapturedPoint = "resolveCapturedPoint";

        static float2 resolveCapturedPoint( bool bHitPlane, const WorldWidgetHit& hit, const float2& lastPoint ) { return test::ReflectedMethod<float2( bool, const WorldWidgetHit&, const float2& )>::callStatic<UIWorldPointerRouter>( kResolveCapturedPoint, bHitPlane, hit, lastPoint ); }
    };
} // namespace

// WorldWidgetPickTest — 화면 점 → 광선 → World 위젯 사각형의 위젯 좌표(앞면 · 뒷면 · 밖 · 평행 · 뒤). 디바이스 없음(nogpu).

namespace
{
    struct WorldWidgetPickTestUtil
    {
        static constexpr float32 kWidth  = 1920.0f;
        static constexpr float32 kHeight = 1080.0f;

        /** @brief 원점에서 +z 를 보는 카메라(세로 시야 1 rad, 16:9)의 뷰 · 투영입니다. */
        static sw::float4x4 makeViewProjection()
        {
            const sw::float4x4 view = sw::float4x4::makeLookAt( sw::float3{ 0.0f, 0.0f, 0.0f }, sw::float3{ 0.0f, 0.0f, 1.0f }, sw::float3{ 0.0f, 1.0f, 0.0f } );
            return view * sw::float4x4::makePerspectiveFieldOfView( 1.0f, kWidth / kHeight, 0.1f, 100.0f );
        }

        /** @brief 폭 2 · 높이 1, 원점에서 +z 로 5 m 앞에 놓은 사각형(회전 없음)의 월드 행렬입니다. */
        static sw::float4x4 makeQuadWorld() { return sw::float4x4::makeScale( 2.0f, 1.0f, 1.0f ) * sw::float4x4::makeTranslation( 0.0f, 0.0f, 5.0f ); }
    };
} // namespace

/** @brief [WorldWidgetPickTest] 사각형 가운데를 지나는 광선은 위젯 좌표 가운데이고, 오른쪽 위쪽 4분의 1 지점은 u 0.75 · v 0.25 다 — 앞면, 거리는 5 */
SW_TEST_CASE( WorldWidgetPickTest, FrontFaceMapsToWidgetPixels )
{
    using Util = WorldWidgetPickTestUtil;
    const sw::float2   textureSize{ 256.0f, 128.0f };
    sw::WorldWidgetHit hit{};
    SW_REQUIRE_TRUE( sw::WorldWidgetHit::intersectQuad( Util::makeQuadWorld(), sw::test::RayTestInput::make( sw::float3{}, sw::float3{ 0.0f, 0.0f, 1.0f } ), textureSize, true, hit ) );
    SW_EXPECT_NEAR( 128.0f, hit._point._x, 1e-3f );
    SW_EXPECT_NEAR( 64.0f, hit._point._y, 1e-3f );
    SW_EXPECT_NEAR( 5.0f, hit._distance, 1e-4f );
    SW_EXPECT_TRUE( hit._bBackFace == SW_FALSE );
    SW_EXPECT_TRUE( hit._bInsideQuad == SW_TRUE );

    // 월드 (0.5, 0.25) = 로컬 (0.25, 0.25) → u 0.75, v 0.25.
    SW_REQUIRE_TRUE( sw::WorldWidgetHit::intersectQuad( Util::makeQuadWorld(), sw::test::RayTestInput::make( sw::float3{ 0.5f, 0.25f, 0.0f }, sw::float3{ 0.0f, 0.0f, 1.0f } ), textureSize, true, hit ) );
    SW_EXPECT_NEAR( 192.0f, hit._point._x, 1e-3f );
    SW_EXPECT_NEAR( 32.0f, hit._point._y, 1e-3f );
}

/**
 * @brief [WorldWidgetPickTest] 반대편에서 보면 뒷면이고 u 가 뒤집힌다 — 같은 월드 점 (0.5, 0.25) 이 u 0.25 다
 * @details 변이: 뒷면에서 u 를 뒤집지 않으면(메시 UV 와 달라지면) 뒤에서 누른 단추가 좌우로 어긋나 진다.
 */
SW_TEST_CASE( WorldWidgetPickTest, BackFaceMirrorsU )
{
    using Util = WorldWidgetPickTestUtil;
    sw::WorldWidgetHit hit{};
    SW_REQUIRE_TRUE( sw::WorldWidgetHit::intersectQuad( Util::makeQuadWorld(), sw::test::RayTestInput::make( sw::float3{ 0.5f, 0.25f, 10.0f }, sw::float3{ 0.0f, 0.0f, -1.0f } ),
                                                        sw::float2{ 256.0f, 128.0f }, true, hit ) );
    SW_EXPECT_TRUE( hit._bBackFace == SW_TRUE );
    SW_EXPECT_NEAR( 64.0f, hit._point._x, 1e-3f );
    SW_EXPECT_NEAR( 32.0f, hit._point._y, 1e-3f );
    SW_EXPECT_NEAR( 5.0f, hit._distance, 1e-4f );
}

/** @brief [WorldWidgetPickTest] 사각형 밖은 맞히지 않지만, 잡은 위젯의 끌기(`bRequireInside` 가 false)는 평면 점을 받는다. 평행 · 사각형이 뒤에 있는 광선 · 스케일 0 은 맞히지 않는다 */
SW_TEST_CASE( WorldWidgetPickTest, OutsideParallelAndBehindAreMisses )
{
    using Util = WorldWidgetPickTestUtil;
    const sw::float2   textureSize{ 256.0f, 128.0f };
    sw::WorldWidgetHit hit{};
    const sw::Ray      outside = sw::test::RayTestInput::make( sw::float3{ 1.5f, 0.0f, 0.0f }, sw::float3{ 0.0f, 0.0f, 1.0f } ); // 로컬 x 0.75 — 밖
    SW_EXPECT_FALSE( sw::WorldWidgetHit::intersectQuad( Util::makeQuadWorld(), outside, textureSize, true, hit ) );
    SW_REQUIRE_TRUE( sw::WorldWidgetHit::intersectQuad( Util::makeQuadWorld(), outside, textureSize, false, hit ) );
    SW_EXPECT_TRUE( hit._bInsideQuad == SW_FALSE );
    SW_EXPECT_NEAR( 1.25f * 256.0f, hit._point._x, 1e-2f ); // u = 0.75 + 0.5

    SW_EXPECT_FALSE( sw::WorldWidgetHit::intersectQuad( Util::makeQuadWorld(), sw::test::RayTestInput::make( sw::float3{}, sw::float3{ 1.0f, 0.0f, 0.0f } ), textureSize, false, hit ) );
    SW_EXPECT_FALSE( sw::WorldWidgetHit::intersectQuad( Util::makeQuadWorld(), sw::test::RayTestInput::make( sw::float3{ 0.0f, 0.0f, 10.0f }, sw::float3{ 0.0f, 0.0f, 1.0f } ),
                                                        textureSize, false, hit ) ); // 사각형이 광선 뒤
    SW_EXPECT_FALSE( sw::WorldWidgetHit::intersectQuad( sw::float4x4::makeScale( 0.0f, 1.0f, 1.0f ), sw::test::RayTestInput::make( sw::float3{}, sw::float3{ 0.0f, 0.0f, 1.0f } ), textureSize, false, hit ) );
}

/**
 * @brief [WorldWidgetPickTest] 포인터를 잡은 위젯은 광선이 평면과 평행이라 빗나가도 마지막 점으로 이벤트를 받는다(Up 이 가야 잡기가 풀린다). 맞히면 평면 점이다
 * @details 변이: 빗나간 광선에서 잡은 위젯을 건너뛰면 마우스를 놓아도 끌기가 남는다.
 */
SW_TEST_CASE( WorldWidgetPickTest, CapturedWidgetKeepsLastPointWhenRayMissesPlane )
{
    using Util = WorldWidgetPickTestUtil;
    const sw::float2   textureSize{ 256.0f, 128.0f };
    const sw::float2   lastPoint{ 40.0f, 20.0f };
    sw::WorldWidgetHit hit{};
    const bool         bParallelHit = sw::WorldWidgetHit::intersectQuad( Util::makeQuadWorld(), sw::test::RayTestInput::make( sw::float3{}, sw::float3{ 1.0f, 0.0f, 0.0f } ), textureSize, false, hit );
    SW_REQUIRE_FALSE( bParallelHit );
    const sw::float2 missed = UIWorldPointerRouterTestAccess::resolveCapturedPoint( bParallelHit, hit, lastPoint );
    SW_EXPECT_NEAR( lastPoint._x, missed._x, 1e-6f );
    SW_EXPECT_NEAR( lastPoint._y, missed._y, 1e-6f );

    const bool bOutsideHit = sw::WorldWidgetHit::intersectQuad( Util::makeQuadWorld(), sw::test::RayTestInput::make( sw::float3{ 1.5f, 0.0f, 0.0f }, sw::float3{ 0.0f, 0.0f, 1.0f } ), textureSize, false, hit );
    SW_REQUIRE_TRUE( bOutsideHit );
    const sw::float2 dragged = UIWorldPointerRouterTestAccess::resolveCapturedPoint( bOutsideHit, hit, lastPoint );
    SW_EXPECT_NEAR( hit._point._x, dragged._x, 1e-6f );
}

/** @brief [WorldWidgetPickTest] 화면 점으로 만든 광선은 그 점으로 투영되는 월드 점을 지난다 — 화면 가운데는 +z, (1, 0.5, 5) 를 투영한 점의 광선은 z = 5 에서 (1, 0.5) */
SW_TEST_CASE( WorldWidgetPickTest, RayThroughScreenPointPassesProjectedWorldPoint )
{
    using Util                        = WorldWidgetPickTestUtil;
    const sw::float4x4 viewProjection = Util::makeViewProjection();
    const sw::float4x4 inverse        = viewProjection.inverse();
    const sw::float2   viewport{ Util::kWidth, Util::kHeight };

    sw::Ray center{};
    SW_REQUIRE_TRUE( sw::SceneViewQuery::unprojectScreenToRay( inverse, sw::float2{ Util::kWidth * 0.5f, Util::kHeight * 0.5f }, viewport, center ) );
    SW_EXPECT_NEAR( 1.0f, center._direction._z, 1e-4f );
    SW_EXPECT_NEAR( 0.0f, center._direction._x, 1e-4f );

    const sw::float3 target{ 1.0f, 0.5f, 5.0f };
    const sw::float4 clip = sw::float4::transform( sw::float4{ target._x, target._y, target._z, 1.0f }, viewProjection );
    const sw::float2 screen{ ( clip._x / clip._w * 0.5f + 0.5f ) * Util::kWidth, ( 0.5f - clip._y / clip._w * 0.5f ) * Util::kHeight };
    sw::Ray          ray{};
    SW_REQUIRE_TRUE( sw::SceneViewQuery::unprojectScreenToRay( inverse, screen, viewport, ray ) );
    const float32 t = ( target._z - ray._origin._z ) / ray._direction._z;
    SW_EXPECT_NEAR( target._x, ray._origin._x + ray._direction._x * t, 1e-3f );
    SW_EXPECT_NEAR( target._y, ray._origin._y + ray._direction._y * t, 1e-3f );

    SW_EXPECT_FALSE( sw::SceneViewQuery::unprojectScreenToRay( inverse, screen, sw::float2{}, ray ) ); // 뷰포트가 비었다
}

/** @brief [WorldWidgetHitTest] 마커 위젯 찾기의 지난 답은 트리에 위젯이 들고 나면 버린다 — 떼인 위젯의 포인터를 내지 않는다 */
SW_TEST_CASE( WorldWidgetHitTest, MarkerCacheFollowsTreeChanges )
{
    sw::UIScreen     screen( sw::UIScreenDef{}, sw::make_unique<sw::BoxPanel>() );
    sw::PanelWidget* pRoot = sw::TypeCastUtil::castTo<sw::PanelWidget>( screen.getTree().getRoot() );
    SW_REQUIRE_NOT_NULL( pRoot );
    sw::Widget*        pFirst   = pRoot->addChild( sw::make_unique<sw::BoxPanel>() );
    sw::Widget*        pSecond  = pRoot->addChild( sw::make_unique<sw::BoxPanel>() );
    const sw::WidgetID secondID = pSecond->getID();

    sw::WidgetMarkerCache cache;
    SW_EXPECT_TRUE( cache.find( screen, secondID ) == pSecond );
    SW_EXPECT_TRUE( cache.find( screen, secondID ) == pSecond );
    SW_EXPECT_TRUE( cache.find( screen, pFirst->getID() ) == pFirst ); // 같은 화면 · 세대라도 번호가 다르면 다시 찾는다
    SW_EXPECT_TRUE( cache.find( screen, secondID ) == pSecond );

    (void)pRoot->removeChild( pFirst );
    SW_EXPECT_TRUE( cache.find( screen, secondID ) == pSecond );
    (void)pRoot->removeChild( pSecond );
    SW_EXPECT_NULL( cache.find( screen, secondID ) );
}

SW_TEST_FILE_END()
