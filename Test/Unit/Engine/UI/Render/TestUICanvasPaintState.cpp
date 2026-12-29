// UICanvasPaintStateTest — 화면 UI 그리기 목록의 공유 출력(내용이 바뀔 때만 새 목록 · 번호), 레이어 숨김 요청 수, 지난 목록 재사용 판정(nogpu).
#include "pch.h"

#include "Core/Memory/Memory.h"
#include "Core/Time/IClock.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Rendering/Graphics/Canvas/CanvasPainter.h"
#include "Engine/Text/GlyphAtlas.h"
#include "Engine/Text/TextLayoutEngine.h"
#include "Engine/UI/Input/UIInputRouter.h"
#include "Engine/UI/Layout/CanvasPanel.h"
#include "Engine/UI/Layout/ScrollPanel.h"
#include "Engine/UI/Layout/UILayoutPass.h"
#include "Engine/UI/Render/UICanvasPaintState.h"
#include "Engine/UI/Render/UIPaintContext.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/Widget/BorderPanel.h"
#include "Engine/UI/Widget/ImageWidget.h"
#include "Engine/UI/Widget/TextWidget.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Compose/ScopedAssetTags.h"
#include "Unit/Engine/Platform/Input/InputSubsystemTestAccess.h"
#include "Unit/Engine/Platform/Input/InputTestUtil.h"
#include "Unit/Engine/Text/FakeFontRasterizer.h"
#include "Unit/Engine/UI/UISubsystemTestAccess.h"
#include "Unit/Engine/UI/WidgetTree/PanelWidgetTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestUICanvasPaintState )

using namespace sw;

namespace
{
    /** @struct UICanvasPaintStateTestAccess @brief `UICanvasPaintState` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct UICanvasPaintStateTestAccess
    {
        static constexpr const utf8* kArrLayerHideCountField = "_arrLayerHideCount";
        static constexpr const utf8* kPaintScreens = "paintScreens";
        static constexpr const utf8* kCanReuseLastCanvas = "canReuseLastCanvas";
        static constexpr const utf8* kIsPaintedTree = "isPaintedTree";
        static constexpr const utf8* kMarkLastCanvasReused = "markLastCanvasReused";
        static constexpr const utf8* kBeginPaint = "beginPaint";
        static constexpr const utf8* kAddPaintedTree = "addPaintedTree";
        static constexpr const utf8* kEndPaint = "endPaint";

        static bool            isLayerHidden( const UICanvasPaintState& self, UILayer layer ) { return test::ReflectedFieldRead::readReference<array<uint16, kUILayerCount>>( self, kArrLayerHideCountField )[static_cast<uint32>( layer )] > 0; }
        static void            paintScreens( UICanvasPaintState& self, const vector<unique_ptr<UIScreen>>& listScreen, const UIInputRouter& input, const UIPaintContext& context, const float2& physicalSize, bool bSuppressed ) { test::ReflectedMethod<void( const vector<unique_ptr<UIScreen>>&, const UIInputRouter&, const UIPaintContext&, const float2&, bool )>::call( self, kPaintScreens, listScreen, input, context, physicalSize, bSuppressed ); }
        static bool            canReuseLastCanvas( const UICanvasPaintState& self, bool bReusableFrame, size_t screenCount, const float2& targetSize ) { return test::ReflectedMethod<bool( bool, size_t, const float2& )>::call( self, kCanReuseLastCanvas, bReusableFrame, screenCount, targetSize ); }
        static bool            isPaintedTree( const UICanvasPaintState& self, size_t index, const WidgetTree& tree ) { return test::ReflectedMethod<bool( size_t, const WidgetTree& )>::call( self, kIsPaintedTree, index, tree ); }
        static void            markLastCanvasReused( UICanvasPaintState& self ) { test::ReflectedMethod<void()>::call( self, kMarkLastCanvasReused ); }
        static CanvasDrawList& beginPaint( UICanvasPaintState& self, bool bReusableFrame, const float2& targetSize ) { return test::ReflectedMethod<CanvasDrawList&( bool, const float2& )>::call( self, kBeginPaint, bReusableFrame, targetSize ); }
        static void            addPaintedTree( UICanvasPaintState& self, const WidgetTree& tree ) { test::ReflectedMethod<void( const WidgetTree& )>::call( self, kAddPaintedTree, tree ); }
        static void            endPaint( UICanvasPaintState& self, uint32 deferredGlyphCount ) { test::ReflectedMethod<void( uint32 )>::call( self, kEndPaint, deferredGlyphCount ); }
    };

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

    /** @brief 부를 때마다 1 ms 흐르는 시계입니다. `ParallelSchedule::byCost` 가 첫 항목 뒤에 나누기로 정합니다(멈춘 `ManualClock` 은 늘 직렬). */
    class UIPaintSlowClock final : public IClock
    {
    public:
        MonotonicNanoseconds now() const noexcept override
        {
            _nowNanoseconds += constant::time::kNanosecondsPerMillisecond;
            return MonotonicNanoseconds{ _nowNanoseconds };
        }

    private:
        mutable int64 _nowNanoseconds{ 0 };
    };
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
    SW_EXPECT_TRUE( UICanvasPaintStateTestAccess::isLayerHidden( state, UILayer::HUD ) && UICanvasPaintStateTestAccess::isLayerHidden( state, UILayer::Overlay ) );
    SW_EXPECT_FALSE( UICanvasPaintStateTestAccess::isLayerHidden( state, UILayer::Menu ) );
    state.removeLayerHideRequest( both );
    SW_EXPECT_TRUE( UICanvasPaintStateTestAccess::isLayerHidden( state, UILayer::HUD ) );
    SW_EXPECT_FALSE( UICanvasPaintStateTestAccess::isLayerHidden( state, UILayer::Overlay ) );
    state.removeLayerHideRequest( UILayerMask::HUD );
    SW_EXPECT_TRUE( state.getHiddenLayers() == UILayerMask::None );
}

/** @brief [UICanvasPaintStateTest] 지난 목록은 재사용할 수 있는 프레임에, 화면 수 · 대상 크기 · 숨긴 레이어가 그대로일 때만 다시 쓴다. 창 크기가 바뀐 뒤 같은 내용을 칠해도 다음 프레임은 다시 쓴다 */
SW_TEST_CASE( UICanvasPaintStateTest, ReuseNeedsTheSameFrame )
{
    UICanvasPaintState state;
    WidgetTree         tree;
    SW_EXPECT_FALSE( UICanvasPaintStateTestAccess::canReuseLastCanvas( state, true, 0, float2{} ) ); // 칠한 적이 없다
    const auto paintFrame = [&state, &tree]( const float2& size )
    {
        Util::paintQuad( UICanvasPaintStateTestAccess::beginPaint( state, true, size ), 0.25f );
        UICanvasPaintStateTestAccess::addPaintedTree( state, tree );
        UICanvasPaintStateTestAccess::endPaint( state, 0 );
    };
    paintFrame( Util::kSize );
    SW_EXPECT_TRUE( UICanvasPaintStateTestAccess::canReuseLastCanvas( state, true, 1, Util::kSize ) );
    SW_EXPECT_TRUE( UICanvasPaintStateTestAccess::isPaintedTree( state, 0, tree ) );
    SW_EXPECT_FALSE( UICanvasPaintStateTestAccess::canReuseLastCanvas( state, false, 1, Util::kSize ) );
    SW_EXPECT_FALSE( UICanvasPaintStateTestAccess::canReuseLastCanvas( state, true, 2, Util::kSize ) );

    const float2 resized{ 1920.0f, 1080.0f };
    SW_EXPECT_FALSE( UICanvasPaintStateTestAccess::canReuseLastCanvas( state, true, 1, resized ) );
    paintFrame( resized );
    SW_EXPECT_TRUE( UICanvasPaintStateTestAccess::canReuseLastCanvas( state, true, 1, resized ) );

    state.addLayerHideRequest( UILayerMask::HUD );
    SW_EXPECT_FALSE( UICanvasPaintStateTestAccess::canReuseLastCanvas( state, true, 1, resized ) );
    paintFrame( resized );
    SW_EXPECT_TRUE( UICanvasPaintStateTestAccess::canReuseLastCanvas( state, true, 1, resized ) );
    UICanvasPaintStateTestAccess::endPaint( state, 3 );
    SW_EXPECT_EQUAL( 3u, state.getDeferredGlyphCount() );
    UICanvasPaintStateTestAccess::markLastCanvasReused( state );
    SW_EXPECT_EQUAL( 0u, state.getDeferredGlyphCount() );
}

/** @brief [UICanvasPaintStateTest] 태스크로 띄운 그리기는 직렬 그리기와 같은 목록을 내고, 레이아웃 뒤 칸은 띄우기 전에 한 번 돌며, 읽기 접근자는 합류를 부르지 않아도 된 결과를 준다 */
SW_TEST_CASE( UICanvasPaintStateTest, LaunchedPaintMatchesSerialPaint )
{
    const test::ScopedAssetTags tagScope{ AssetTagSet{} }; // 화면 갱신이 올리는 화면 등급 태그를 케이스 끝에 되돌린다
    InputSubsystem              input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    {
        UISubsystem uiSystem;
        SW_REQUIRE_TRUE( UISubsystemTestAccess::initialize( uiSystem, input, nullptr, AssetID{} ) );
        unique_ptr<BorderPanel> root  = make_unique<BorderPanel>();
        BorderPanel* const      pRoot = root.get();
        const UIBrush           brush = UIBrush::makeSolid( float4{ 1.0f, 0.0f, 0.0f, 1.0f }, 0.0f );
        pRoot->setBackground( brush );
        SW_REQUIRE_TRUE( uiSystem.pushScreen( make_unique<UIScreen>( UIScreenDef{}, std::move( root ) ) ) != kInvalidUIScreenHandle );

        uint32             afterLayoutCount = 0;
        const Subscription subscription     = uiSystem.onUpdateAfterLayout().add( SW_DELEGATE_LAMBDA( Delegate<void( RealSeconds )>, [&afterLayoutCount]( RealSeconds )
        { ++afterLayoutCount; } ) );

        const UIViewport viewport = UISubsystemTestAccess::computeViewport( uiSystem, float2{ 640.0f, 360.0f }, 1.0f, float4{} );
        UISubsystemTestAccess::beginUpdate( uiSystem, RealSeconds{ 0.016f }, viewport );
        SW_EXPECT_EQUAL( 1u, afterLayoutCount );
        SW_EXPECT_FALSE( uiSystem.getPaintState().getCanvas().isEmpty() ); // 접근자가 스스로 기다린다
        uiSystem.completePaint();
        uiSystem.completePaint();
        SW_EXPECT_EQUAL( 1u, afterLayoutCount );

        pRoot->setBackground( brush ); // 위젯 캐시를 버려 아래 직렬 그리기가 새로 칠하게 한다
        UICanvasPaintState serial;
        UICanvasPaintStateTestAccess::paintScreens( serial, uiSystem.getScreens(), uiSystem.getInputRouter(), uiSystem.makePaintContext(), viewport._physicalSize, false );
        SW_EXPECT_TRUE( serial.getCanvas().isSameContent( uiSystem.getPaintState().getCanvas() ) );
        UISubsystemTestAccess::shutdown( uiSystem );
    }
    InputSubsystemTestAccess::shutdown( input );
}

/** @brief [UICanvasPaintStateTest] 글이 여럿 바뀌어 배치를 미리 나눈 칠하기는 하나씩 바꿔 직렬로 칠한 것과 같은 목록을 내고, 자르기 밖 글은 배치하지 않는다 */
SW_TEST_CASE( UICanvasPaintStateTest, PreparedTextLayoutMatchesSerialPaint )
{
    sw::test::FakeFontSubsystemFixture fixture{};
    FontCatalogDef                     catalog = sw::test::FakeFontSubsystemFixture::makeCatalog( "Body" );
    sw::test::FakeFontSubsystemFixture::addFamily( catalog, "Body", "fonts/body.ttf" );
    SW_REQUIRE_TRUE( fixture.initialize( catalog ) );
    fixture.beginFrame();
    TextLayoutEngine textLayout( *fixture._fontService );
    GlyphCache&      glyphCache = fixture._fontService->getGlyphCache();

    static constexpr uint32 kTextCount    = 16; // 한 번에 배치할 글이 여럿
    static constexpr uint32 kVisibleCount = 12;
    const float2            viewport{ 200.0f, 240.0f }; // 높이 20 인 글 12 개가 보인다

    struct Scene
    {
        WidgetTree     _tree;
        TextWidget*    _arrText[kTextCount]{};
        UIPaintScratch _scratch;
    };
    const auto buildScene = []( Scene& scene )
    {
        unique_ptr<CanvasPanel> root = make_unique<CanvasPanel>();
        PanelWidgetTestAccess::setClipChildren( *root, true );
        for ( uint32 index = 0; index < kTextCount; ++index )
        {
            unique_ptr<TextWidget> text = make_unique<TextWidget>();
            text->setText( "old" );
            WidgetLayoutSlot slot{};
            slot._offsetMin = float2{ 0.0f, 20.0f * static_cast<float32>( index ) };
            slot._offsetMax = float2{ 160.0f, 20.0f * static_cast<float32>( index + 1 ) };
            text->setLayoutSlot( slot );
            scene._arrText[index] = text.get();
            (void)root->addChild( std::move( text ) );
        }
        scene._tree.setRoot( std::move( root ) );
    };
    const auto makeText = []( uint32 index )
    { return string( 1 + index % 3, static_cast<char>( 'A' + index ) ); };
    const auto paintScene = [&textLayout, &glyphCache, &viewport]( Scene& scene, CanvasDrawList& outList )
    {
        UILayoutContext layout{};
        layout._viewportSize = viewport;
        (void)UILayoutPass::update( scene._tree, layout );
        UIPaintContext context{};
        context._pScratch        = &scene._scratch;
        context._pTextLayout     = &textLayout;
        context._pGlyphCache     = &glyphCache;
        context._frameIndex      = glyphCache.getFrameIndex();
        context._atlasGeneration = glyphCache.getAtlas().getGeneration();
        outList.clear();
        outList._targetSize = viewport;
        CanvasPainter painter( outList, 1.0f );
        (void)UIPaintContext::paint( scene._tree, context, painter, outList );
    };

    Scene          serial;
    CanvasDrawList serialList{};
    buildScene( serial );
    paintScene( serial, serialList );
    for ( uint32 index = 0; index < kTextCount; ++index ) // 한 번에 하나씩 — 직렬 기준 목록
    {
        serial._arrText[index]->setText( makeText( index ) );
        paintScene( serial, serialList );
    }

    Scene          prepared;
    CanvasDrawList preparedList{};
    buildScene( prepared );
    paintScene( prepared, preparedList );
    for ( uint32 index = 0; index < kTextCount; ++index )
    {
        prepared._arrText[index]->setText( makeText( index ) );
    }
    paintScene( prepared, preparedList );

    SW_EXPECT_FALSE( preparedList.isEmpty() );
    SW_EXPECT_TRUE( preparedList.isSameContent( serialList ) );
    SW_EXPECT_FALSE( prepared._arrText[kVisibleCount - 1]->getLastLayout()._listGlyph.empty() );
    SW_EXPECT_TRUE( prepared._arrText[kTextCount - 1]->getLastLayout()._listGlyph.empty() );
}

/** @brief [UICanvasPaintStateTest] 워커에 나눠 다시 칠한 목록은 호출 스레드에서 칠한 목록과 같다 — 자르기, 둥근 모서리, 불투명도, 글, 자식 위 그림(스크롤 막대)을 거친다 */
SW_TEST_CASE( UICanvasPaintStateTest, ParallelRepaintMatchesSerialPaint )
{
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::isEveryEngineSubsystemBound() ); // 아니면 둘 다 직렬이라 늘 같다
    sw::test::FakeFontSubsystemFixture fixture{};
    FontCatalogDef                     catalog = sw::test::FakeFontSubsystemFixture::makeCatalog( "Body" );
    sw::test::FakeFontSubsystemFixture::addFamily( catalog, "Body", "fonts/body.ttf" );
    SW_REQUIRE_TRUE( fixture.initialize( catalog ) );
    fixture.beginFrame();
    TextLayoutEngine textLayout( *fixture._fontService );
    GlyphCache&      glyphCache = fixture._fontService->getGlyphCache();

    static constexpr uint32 kCellCount = 96;
    const float2            viewport{ 200.0f, 240.0f };

    const auto paintScene = [&textLayout, &glyphCache, &viewport]( const IClock& clock, CanvasDrawList& outList )
    {
        WidgetTree              tree;
        unique_ptr<ScrollPanel> root = make_unique<ScrollPanel>();
        unique_ptr<CanvasPanel> grid = make_unique<CanvasPanel>();
        for ( uint32 index = 0; index < kCellCount; ++index )
        {
            unique_ptr<BorderPanel> cell = make_unique<BorderPanel>();
            cell->setBackground( UIBrush::makeSolid( float4{ 0.1f * static_cast<float32>( index % 7 ), 0.5f, 0.5f, 1.0f }, 4.0f ) );
            cell->setOpacity( index % 2 == 0 ? 1.0f : 0.5f );
            unique_ptr<TextWidget> text = make_unique<TextWidget>();
            text->setText( string( 1 + index % 4, static_cast<char>( 'A' + index % 26 ) ) );
            (void)cell->addChild( std::move( text ) );
            WidgetLayoutSlot slot{};
            slot._offsetMin = float2{ 100.0f * static_cast<float32>( index % 2 ), 20.0f * static_cast<float32>( index / 2 ) };
            slot._offsetMax = float2{ slot._offsetMin._x + 96.0f, slot._offsetMin._y + 20.0f };
            cell->setLayoutSlot( slot );
            (void)grid->addChild( std::move( cell ) );
        }
        (void)root->addChild( std::move( grid ) );
        tree.setRoot( std::move( root ) );

        UILayoutContext layout{};
        layout._viewportSize = viewport;
        (void)UILayoutPass::update( tree, layout );
        UIPaintScratch scratch{};
        scratch._pScheduleClock = &clock;
        UIPaintContext context{};
        context._pScratch        = &scratch;
        context._pTextLayout     = &textLayout;
        context._pGlyphCache     = &glyphCache;
        context._frameIndex      = glyphCache.getFrameIndex();
        context._atlasGeneration = glyphCache.getAtlas().getGeneration();
        outList.clear();
        outList._targetSize = viewport;
        CanvasPainter painter( outList, 1.0f );
        return UIPaintContext::paint( tree, context, painter, outList );
    };

    const ManualClock      stopped{ MonotonicMilliseconds{ 0 } };
    const UIPaintSlowClock slow;
    CanvasDrawList         serialList{};
    CanvasDrawList         parallelList{};
    const uint32           serialCount   = paintScene( stopped, serialList );
    const uint32           parallelCount = paintScene( slow, parallelList );

    SW_EXPECT_TRUE( serialCount > 8u );
    SW_EXPECT_EQUAL( serialCount, parallelCount );
    SW_EXPECT_FALSE( serialList.isEmpty() );
    SW_EXPECT_TRUE( parallelList.isSameContent( serialList ) );
}

SW_TEST_FILE_END()
