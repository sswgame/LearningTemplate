// UICanvasPaintStateTest — 화면 UI 그리기 목록의 공유 출력(내용이 바뀔 때만 새 목록 · 번호), 레이어 숨김 요청 수, 지난 목록 재사용 판정(nogpu).
#include "pch.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Rendering/Graphics/Canvas/CanvasPainter.h"
#include "Engine/UI/Layout/CanvasPanel.h"
#include "Engine/UI/Layout/UILayoutPass.h"
#include "Engine/UI/Render/UICanvasPaintState.h"
#include "Engine/UI/Render/UIPaintContext.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/Widgets/BorderPanel.h"
#include "Engine/UI/Widgets/ImageWidget.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Compose/ScopedAssetTags.h"
#include "Unit/Engine/Platform/Input/InputTestUtil.h"

SW_TEST_FILE_BEGIN( TestUICanvasPaintState )

using namespace sw;

namespace
{
    struct UICanvasPaintStateTestUtil
    {
        static constexpr float2 kSize{ 1280.0f, 720.0f };

        /** @brief 빨강 값이 @p red 인 사각형 하나를 칠합니다. */
        static void paintQuad( CanvasDrawList& canvas, float32 red )
        {
            CanvasQuad quad{};
            quad._color._x = red;
            canvas._listQuad.push_back( quad );
        }
    };
    using Util = UICanvasPaintStateTestUtil;
} // namespace

/** @brief [UICanvasPaintStateTest] 같은 내용을 다시 칠하면 낸 목록 · 번호가 그대로고, 내용이나 대상 크기가 바뀌면 새 목록이다. 밖에서 쥔 지난 목록은 바뀌지 않는다 */
SW_TEST_CASE( UICanvasPaintStateTest, OutputChangesOnlyWithContentOrSize )
{
    UICanvasOutput output;
    Util::paintQuad( output.beginPaint( Util::kSize ), 0.25f );
    output.endPaint();
    const uint64                           firstRevision = output.getRevision();
    const shared_ptr<const CanvasDrawList> first         = output.getSharedCanvas();

    Util::paintQuad( output.beginPaint( Util::kSize ), 0.25f );
    output.endPaint();
    SW_EXPECT_EQUAL( firstRevision, output.getRevision() );
    SW_EXPECT_TRUE( output.getSharedCanvas() == first );

    Util::paintQuad( output.beginPaint( Util::kSize ), 0.5f );
    output.endPaint();
    SW_EXPECT_EQUAL( firstRevision + 1, output.getRevision() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, first->_listQuad.size() );
    SW_EXPECT_NEAR( 0.25f, first->_listQuad[0]._color._x, 1.0e-6f ); // 렌더 스레드가 쥔 목록에 제자리로 쓰지 않는다

    const float2 resized{ 1920.0f, 1080.0f };
    Util::paintQuad( output.beginPaint( resized ), 0.5f );
    output.endPaint();
    SW_EXPECT_EQUAL( firstRevision + 2, output.getRevision() );
    SW_EXPECT_TRUE( output.getCanvas()._targetSize == resized );
}

/** @brief [UICanvasPaintStateTest] 불투명도만 바뀌면 다시 칠하는 위젯이 없고, 캐시를 이어 붙일 때 조상과 자기 불투명도가 곱해진다 */
SW_TEST_CASE( UICanvasPaintStateTest, OpacityChangeDoesNotRepaint )
{
    WidgetTree              tree;
    unique_ptr<CanvasPanel> root  = make_unique<CanvasPanel>();
    unique_ptr<ImageWidget> image = make_unique<ImageWidget>();
    CanvasPanel* const      pRoot = root.get();
    ImageWidget* const      pLeaf = image.get();
    WidgetLayoutSlot        slot{};
    slot._offsetMax = float2{ 8.0f, 8.0f };
    image->setLayoutSlot( slot );
    image->setBrush( UIBrush::makeSolid( float4{ 1.0f, 1.0f, 1.0f, 0.8f }, 0.0f ) );
    (void)root->addChild( std::move( image ) );
    tree.setRoot( std::move( root ) );

    UILayoutContext layout{};
    layout._viewportSize = float2{ 64.0f, 64.0f };
    (void)UILayoutPass::update( tree, layout );

    UIPaintScratch scratch{};
    UIPaintContext context{};
    context._pScratch = &scratch;

    CanvasDrawList first{};
    first._targetSize = float2{ 64.0f, 64.0f };
    CanvasPainter firstPainter( first, 1.0f );
    (void)UIPaintContext::paint( tree, context, firstPainter, first );
    SW_REQUIRE_EQUAL( size_t{ 1 }, first._listQuad.size() );
    SW_EXPECT_NEAR( 0.8f, first._listQuad[0]._color._w, 1e-5f );

    pRoot->setOpacity( 0.5f );
    pLeaf->setOpacity( 0.5f );
    CanvasDrawList second{};
    second._targetSize = float2{ 64.0f, 64.0f };
    CanvasPainter secondPainter( second, 1.0f );
    const uint32  paintedCount = UIPaintContext::paint( tree, context, secondPainter, second );
    SW_EXPECT_EQUAL( 0u, paintedCount );
    SW_REQUIRE_EQUAL( size_t{ 1 }, second._listQuad.size() );
    SW_EXPECT_NEAR( 0.2f, second._listQuad[0]._color._w, 1e-5f );
}

/** @brief [UICanvasPaintStateTest] 숨김은 요청 수다 — 겹친 요청은 모두 풀려야 보이고, 다른 레이어는 그대로다 */
SW_TEST_CASE( UICanvasPaintStateTest, LayerHideRequestsCount )
{
    UICanvasPaintState state;
    const UILayerMask  both = EnumUtil::setFlag( UILayerMask::HUD, UILayerMask::Overlay );
    state.addLayerHideRequest( both );
    state.addLayerHideRequest( UILayerMask::HUD );
    SW_EXPECT_TRUE( state.isLayerHidden( UILayer::HUD ) && state.isLayerHidden( UILayer::Overlay ) );
    SW_EXPECT_FALSE( state.isLayerHidden( UILayer::Menu ) );
    state.removeLayerHideRequest( both );
    SW_EXPECT_TRUE( state.isLayerHidden( UILayer::HUD ) );
    SW_EXPECT_FALSE( state.isLayerHidden( UILayer::Overlay ) );
    state.removeLayerHideRequest( UILayerMask::HUD );
    SW_EXPECT_TRUE( state.getHiddenLayers() == UILayerMask::None );
}

/** @brief [UICanvasPaintStateTest] 지난 목록은 재사용할 수 있는 프레임에, 화면 수 · 대상 크기 · 숨긴 레이어가 그대로일 때만 다시 쓴다. 창 크기가 바뀐 뒤 같은 내용을 칠해도 다음 프레임은 다시 쓴다 */
SW_TEST_CASE( UICanvasPaintStateTest, ReuseNeedsTheSameFrame )
{
    UICanvasPaintState state;
    WidgetTree         tree;
    SW_EXPECT_FALSE( state.canReuseLastCanvas( true, 0, float2{} ) ); // 칠한 적이 없다
    const auto paintFrame = [&state, &tree]( const float2& size )
    {
        Util::paintQuad( state.beginPaint( true, size ), 0.25f );
        state.addPaintedTree( tree );
        state.endPaint( 0 );
    };
    paintFrame( Util::kSize );
    SW_EXPECT_TRUE( state.canReuseLastCanvas( true, 1, Util::kSize ) );
    SW_EXPECT_TRUE( state.isPaintedTree( 0, tree ) );
    SW_EXPECT_FALSE( state.canReuseLastCanvas( false, 1, Util::kSize ) );
    SW_EXPECT_FALSE( state.canReuseLastCanvas( true, 2, Util::kSize ) );

    const float2 resized{ 1920.0f, 1080.0f };
    SW_EXPECT_FALSE( state.canReuseLastCanvas( true, 1, resized ) );
    paintFrame( resized );
    SW_EXPECT_TRUE( state.canReuseLastCanvas( true, 1, resized ) );

    state.addLayerHideRequest( UILayerMask::HUD );
    SW_EXPECT_FALSE( state.canReuseLastCanvas( true, 1, resized ) );
    paintFrame( resized );
    SW_EXPECT_TRUE( state.canReuseLastCanvas( true, 1, resized ) );
    state.endPaint( 3 );
    SW_EXPECT_EQUAL( 3u, state.getDeferredGlyphCount() );
    state.markLastCanvasReused();
    SW_EXPECT_EQUAL( 0u, state.getDeferredGlyphCount() );
}

/** @brief [UICanvasPaintStateTest] 태스크로 띄운 그리기는 직렬 그리기와 같은 목록을 내고, 레이아웃 뒤 칸은 띄우기 전에 한 번 돌며, 읽기 접근자는 합류를 부르지 않아도 된 결과를 준다 */
SW_TEST_CASE( UICanvasPaintStateTest, LaunchedPaintMatchesSerialPaint )
{
    const test::ScopedAssetTags tagScope{ AssetTagSet{} }; // 화면 갱신이 올리는 화면 등급 태그를 케이스 끝에 되돌린다
    InputSubsystem              input;
    SW_REQUIRE_TRUE( input.initialize( sw::test::InputTestUtil::makeSettings() ) );
    {
        UISubsystem uiSystem;
        SW_REQUIRE_TRUE( uiSystem.initialize( input, nullptr, AssetID{} ) );
        unique_ptr<BorderPanel> root  = make_unique<BorderPanel>();
        BorderPanel* const      pRoot = root.get();
        const UIBrush           brush = UIBrush::makeSolid( float4{ 1.0f, 0.0f, 0.0f, 1.0f }, 0.0f );
        pRoot->setBackground( brush );
        SW_REQUIRE_TRUE( uiSystem.pushScreen( make_unique<UIScreen>( UIScreenDef{}, std::move( root ) ) ) != kInvalidUIScreenHandle );

        uint32             afterLayoutCount = 0;
        const Subscription subscription     = uiSystem.onUpdateAfterLayout().add( SW_DELEGATE_LAMBDA( Delegate<void( RealSeconds )>, [&afterLayoutCount]( RealSeconds )
        { ++afterLayoutCount; } ) );

        const UIViewport viewport = uiSystem.computeViewport( float2{ 640.0f, 360.0f }, 1.0f, float4{} );
        uiSystem.beginUpdate( RealSeconds{ 0.016f }, viewport );
        SW_EXPECT_EQUAL( 1u, afterLayoutCount );
        SW_EXPECT_FALSE( uiSystem.getPaintState().getCanvas().isEmpty() ); // 접근자가 스스로 기다린다
        uiSystem.completePaint();
        uiSystem.completePaint();
        SW_EXPECT_EQUAL( 1u, afterLayoutCount );

        pRoot->setBackground( brush ); // 위젯 캐시를 버려 아래 직렬 그리기가 새로 칠하게 한다
        UICanvasPaintState serial;
        serial.paintScreens( uiSystem.getScreens(), uiSystem.getInputRouter(), uiSystem.makePaintContext(), viewport._physicalSize, false );
        SW_EXPECT_TRUE( serial.getCanvas().isSameContent( uiSystem.getPaintState().getCanvas() ) );
        uiSystem.shutdown();
    }
    input.shutdown();
}

SW_TEST_FILE_END()
