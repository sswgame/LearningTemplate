#include "pch.h"

#include "Engine/UI/Accessibility/IUIAccessibilityBridge.h"
#include "Engine/UI/Accessibility/UIAccessibilitySnapshot.h"
#include "Engine/UI/Accessibility/UIAccessibilitySubsystem.h"
#include "Engine/UI/Layout/BoxPanel.h"
#include "Engine/UI/Layout/CanvasPanel.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/Widget/SliderWidget.h"
#include "Engine/UI/Widget/TextWidget.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestUIAccessibility )

// UIAccessibilityTest — 스크린 리더가 읽고 시키는 화면의 규칙(플랫폼 API · 디바이스 없이)(nogpu).

using namespace sw;

namespace
{
    unique_ptr<UIScreen> makeAccessibilityScreen( UILayer layer, bool bModal )
    {
        UIScreenDef desc;
        desc._layer  = layer;
        desc._bModal = bModal;
        return make_unique<UIScreen>( desc, make_unique<CanvasPanel>() );
    }

    /** @brief 아이콘 글꼴의 글자(U+E003) 하나입니다. */
    constexpr const utf8* kIconText = "\xEE\x80\x83";

    unique_ptr<TextWidget> makeAccessibilityText( const utf8* pText )
    {
        unique_ptr<TextWidget> text = make_unique<TextWidget>();
        text->setText( pText );
        return text;
    }
} // namespace

/** @brief [UIAccessibilityTest] 아이콘 글자는 이름에서 빠지고 옆 글만 읽는다. 적어 둔 이름은 읽는다(결함: 아이콘 단추마다 이름을 두 번 적지 않으면 아이콘 글자를 읽었다) */
SW_TEST_CASE( UIAccessibilityTest, IconGlyphsAreLeftOutOfTheLabel )
{
    BoxPanel box;
    (void)box.addChild( makeAccessibilityText( kIconText ) );
    (void)box.addChild( makeAccessibilityText( "Close" ) );
    SW_EXPECT_EQUAL( string( "Close" ), UIAccessibilitySnapshot::collectLabel( box ) );

    const unique_ptr<TextWidget> icon = makeAccessibilityText( kIconText );
    AccessibleInfo               info{};
    icon->describeAccessible( info );
    SW_EXPECT_TRUE( info._role == AccessibleRole::None );
    icon->setAccessibleName( "Dismiss" );
    AccessibleInfo named{};
    icon->describeAccessible( named );
    SW_EXPECT_TRUE( named._role == AccessibleRole::Text );
    SW_EXPECT_EQUAL( string( "Dismiss" ), named._name );
}

/**
 * @brief [UIAccessibilityTest] 포커스를 놓으면 옛 위젯의 잃음 하나만 알리고, 옮기면 옛 위젯 잃음 → 새 위젯 얻음 순이며, 그대로면 알림이 없다
 * @details 변이: 포커스 해제를 "루트가 포커스를 얻음" 으로 보내던 결함(AT-SPI `focused=1`)이 다시 들어오면 첫 단언 묶음이 진다.
 */
SW_TEST_CASE( UIAccessibilityTest, FocusLossIsReportedAsLostOnTheOldWidget )
{
    const WidgetID          oldWidget = WidgetID::make();
    const WidgetID          newWidget = WidgetID::make();
    UIAccessibleFocus::Change arrChange[2]{};

    const uint32 clearedCount = UIAccessibleFocus::computeChanges( UIAccessibleFocus{ 1, oldWidget }, UIAccessibleFocus{}, arrChange );
    SW_REQUIRE_EQUAL( 1u, clearedCount );
    SW_EXPECT_TRUE( arrChange[0]._widget == oldWidget );
    SW_EXPECT_EQUAL( 1u, arrChange[0]._screen );
    SW_EXPECT_FALSE( arrChange[0]._bGained );

    const uint32 movedCount = UIAccessibleFocus::computeChanges( UIAccessibleFocus{ 1, oldWidget }, UIAccessibleFocus{ 2, newWidget }, arrChange );
    SW_REQUIRE_EQUAL( 2u, movedCount );
    SW_EXPECT_TRUE( arrChange[0]._widget == oldWidget );
    SW_EXPECT_FALSE( arrChange[0]._bGained );
    SW_EXPECT_TRUE( arrChange[1]._widget == newWidget );
    SW_EXPECT_EQUAL( 2u, arrChange[1]._screen );
    SW_EXPECT_TRUE( arrChange[1]._bGained );

    SW_EXPECT_EQUAL( 0u, UIAccessibleFocus::computeChanges( UIAccessibleFocus{ 2, newWidget }, UIAccessibleFocus{ 2, newWidget }, arrChange ) );
}

/** @brief [UIAccessibilityTest] 숫자가 아닌 값은 슬라이더 값이 되지 않는다(결함: 스크린 리더가 보낸 NaN 이 범위 제한을 지나 설정 값이 됐다) */
SW_TEST_CASE( UIAccessibilityTest, SliderRefusesNotANumber )
{
    SliderWidget slider;
    slider.setRange( 0.0f, 1.0f, 0.1f );
    slider.setValueFromUser( 0.5f );
    slider.setValueFromUser( std::numeric_limits<float32>::quiet_NaN() );
    SW_EXPECT_EQUAL( 0.5f, slider.getValue() );
    slider.setValueFromUser( std::numeric_limits<float32>::infinity() ); // 무한대는 범위 끝이다
    SW_EXPECT_EQUAL( 1.0f, slider.getValue() );
}

/** @brief [UIAccessibilityTest] NaN · 무한대 범위는 단언하고 거절한다. 앞 범위와 값이 그대로 남는다(결함: NaN 최소 · 최대를 저장해 값 자르기가 NaN 이 됐다) */
SW_TEST_CASE( UIAccessibilityTest, SliderRefusesNonFiniteRange )
{
    SliderWidget slider;
    slider.setRange( 0.0f, 1.0f, 0.1f );
    slider.setValueFromUser( 0.5f );
    {
        sw::test::ScopedAssertCapture capture;
        SW_EXPECT_LOG( SW_ASSERT_LOG_ID ); // 거절 단언은 이 테스트가 보려는 대상이다
        slider.setRange( std::numeric_limits<float32>::quiet_NaN(), 1.0f, 0.1f );
        slider.setRange( 0.0f, std::numeric_limits<float32>::infinity(), 0.1f );
        if ( sw::test::ScopedAssertCapture::kAssertsAreActive )
            SW_EXPECT_EQUAL( 2u, capture.getCount() );
    }
    SW_EXPECT_EQUAL( 0.5f, slider.getValue() );
    slider.setValueFromUser( 2.0f ); // 앞 범위(0..1)로 잘린다
    SW_EXPECT_EQUAL( 1.0f, slider.getValue() );
    slider.setValueFromUser( -1.0f );
    SW_EXPECT_EQUAL( 0.0f, slider.getValue() );
}

/** @brief [UIAccessibilityTest] 알리는 자리는 UI 배율과 게임 뷰의 자리를 옮긴 창 픽셀이다(결함: 리눅스 브리지는 UI 단위를 그대로 알려 배율이 1 이 아니면 강조 상자가 어긋났다) */
SW_TEST_CASE( UIAccessibilityTest, ClientRectFollowsScaleAndOrigin )
{
    UIViewport viewport;
    viewport._uiScale       = 2.0f;
    viewport._pointerOrigin = int2{ 30, 40 };
    const float4 client     = viewport.toClientRect( float4{ 10.0f, 20.0f, 100.0f, 50.0f } );
    SW_EXPECT_EQUAL( 50.0f, client._x );
    SW_EXPECT_EQUAL( 80.0f, client._y );
    SW_EXPECT_EQUAL( 200.0f, client._z );
    SW_EXPECT_EQUAL( 100.0f, client._w );
}

/** @brief [UIAccessibilityTest] 점 아래의 요소는 맨 위 화면에서 고르고, 그 화면 안에서 가장 깊은 노드다(결함: 목록 끝부터 골라 겹친 화면에서 아래 화면의 요소를 답했다) */
SW_TEST_CASE( UIAccessibilityTest, NodeAtPointComesFromTheTopScreen )
{
    UIAccessibilitySnapshot snapshot;
    const auto              addNode = [&snapshot]( uint32 screen, const float4& bounds )
    {
        UIAccessibilitySnapshot::AccessibleNode node;
        node._screen = screen;
        node._bounds = bounds;
        snapshot._listNode.push_back( std::move( node ) );
    };
    addNode( 2, float4{ 0.0f, 0.0f, 100.0f, 100.0f } );   // 위 화면의 바탕
    addNode( 2, float4{ 10.0f, 10.0f, 20.0f, 20.0f } );   // 위 화면의 단추
    addNode( 1, float4{ 0.0f, 0.0f, 400.0f, 400.0f } );   // 아래 화면의 바탕
    addNode( 1, float4{ 10.0f, 10.0f, 300.0f, 300.0f } ); // 아래 화면의 단추

    SW_EXPECT_TRUE( snapshot.findNodeAt( float2{ 15.0f, 15.0f } ) == 1u );
    SW_EXPECT_TRUE( snapshot.findNodeAt( float2{ 60.0f, 60.0f } ) == 0u );
    SW_EXPECT_TRUE( snapshot.findNodeAt( float2{ 200.0f, 200.0f } ) == 3u ); // 위 화면 밖이면 아래 화면이다
    SW_EXPECT_FALSE( snapshot.findNodeAt( float2{ 500.0f, 500.0f } ).has_value() );
}

/** @brief [UIAccessibilityTest] 노드 이음(자식 · 형제 · 몇째)과 위젯 찾기는 화면을 건너는 루트 형제까지 맞고, 비운 뒤에는 남지 않는다(결함: 이웃을 찾을 때마다 목록 전체를 훑었다) */
SW_TEST_CASE( UIAccessibilityTest, NodeLinksAndWidgetLookupFollowAppendOrder )
{
    UIAccessibilitySnapshot snapshot;
    const WidgetID          rootA   = WidgetID::make();
    const WidgetID          child1  = WidgetID::make();
    const WidgetID          child2  = WidgetID::make();
    const WidgetID          rootB   = WidgetID::make();
    const auto              addNode = [&snapshot]( uint32 screen, const WidgetID& widget, const optional<uint32>& parent )
    {
        UIAccessibilitySnapshot::AccessibleNode node;
        node._screen = screen;
        node._widget = widget;
        node._parent = parent;
        return snapshot.appendNode( std::move( node ) );
    };
    SW_REQUIRE_EQUAL( 0u, addNode( 1, rootA, nullopt ) );
    SW_REQUIRE_EQUAL( 1u, addNode( 1, child1, optional<uint32>( 0u ) ) );
    SW_REQUIRE_EQUAL( 2u, addNode( 1, child2, optional<uint32>( 0u ) ) );
    SW_REQUIRE_EQUAL( 3u, addNode( 2, rootB, nullopt ) ); // 둘째 화면의 루트도 첫 화면 루트의 형제다

    SW_EXPECT_TRUE( snapshot.findChild( nullopt, true ) == 0u );
    SW_EXPECT_TRUE( snapshot.findChild( nullopt, false ) == 3u );
    SW_EXPECT_TRUE( snapshot.findChild( 0u, true ) == 1u );
    SW_EXPECT_TRUE( snapshot.findChild( 0u, false ) == 2u );
    SW_EXPECT_FALSE( snapshot.findChild( 1u, true ).has_value() );
    SW_EXPECT_TRUE( snapshot.findSibling( 0, true ) == 3u );
    SW_EXPECT_TRUE( snapshot.findSibling( 3, false ) == 0u );
    SW_EXPECT_TRUE( snapshot.findSibling( 1, true ) == 2u );
    SW_EXPECT_FALSE( snapshot.findSibling( 2, true ).has_value() );
    SW_EXPECT_FALSE( snapshot.findSibling( 1, false ).has_value() );
    SW_EXPECT_EQUAL( 1u, snapshot._listNode[3]._indexInParent );
    SW_EXPECT_EQUAL( 1u, snapshot._listNode[2]._indexInParent );
    SW_EXPECT_EQUAL( 0u, snapshot._listNode[1]._indexInParent );

    const vector<uint32> listChild = snapshot.collectChildren( optional<uint32>( 0u ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listChild.size() );
    SW_EXPECT_EQUAL( 1u, listChild[0] );
    SW_EXPECT_EQUAL( 2u, listChild[1] );
    SW_EXPECT_EQUAL( size_t{ 2 }, snapshot.collectChildren( nullopt ).size() );
    SW_EXPECT_EQUAL( 2u, snapshot.countChildren( optional<uint32>( 0u ) ) );
    SW_EXPECT_EQUAL( 2u, snapshot.countChildren( nullopt ) );
    SW_EXPECT_EQUAL( 0u, snapshot.countChildren( optional<uint32>( 1u ) ) );
    SW_EXPECT_TRUE( snapshot.findChildAt( optional<uint32>( 0u ), 1u ) == 2u );
    SW_EXPECT_TRUE( snapshot.findChildAt( nullopt, 1u ) == 3u );
    SW_EXPECT_FALSE( snapshot.findChildAt( optional<uint32>( 0u ), 2u ).has_value() );

    SW_EXPECT_TRUE( snapshot.findNode( 1, child2 ) == 2u );
    SW_EXPECT_FALSE( snapshot.findNode( 2, child2 ).has_value() ); // 다른 화면에는 같은 위젯이 없다
    SW_EXPECT_TRUE( snapshot.findNodeByWidgetKey( 2, rootB.getKey() ) == 3u );
    SW_EXPECT_FALSE( snapshot.findNode( 1, WidgetID{} ).has_value() );

    snapshot.clear();
    SW_EXPECT_FALSE( snapshot.findNode( 1, child2 ).has_value() );
    SW_EXPECT_FALSE( snapshot.findChild( nullopt, true ).has_value() );
}

/** @brief [UIAccessibilityTest] 시킬 수 있는 화면은 위에서 모달까지다 — 모달 아래 · 오버레이에는 시키지 못한다(결함: 쥐고 있던 요소로 모달 아래 단추를 눌렀다) */
SW_TEST_CASE( UIAccessibilityTest, InteractiveScreensStopAtTheModal )
{
    vector<unique_ptr<UIScreen>> listScreen; // 그리기 순서(아래 → 위)
    listScreen.push_back( makeAccessibilityScreen( UILayer::HUD, false ) );
    listScreen.push_back( makeAccessibilityScreen( UILayer::Menu, false ) );
    listScreen.push_back( makeAccessibilityScreen( UILayer::Menu, false ) );
    listScreen.push_back( makeAccessibilityScreen( UILayer::Overlay, false ) );
    vector<UIScreen*> listInteractive;
    UIAccessibilitySubsystem::collectInteractiveScreens( listScreen, listInteractive );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listInteractive.size() );
    SW_EXPECT_TRUE( listInteractive[0] == listScreen[2].get() ); // 위에서 아래로
    SW_EXPECT_TRUE( listInteractive[2] == listScreen[0].get() );

    listScreen.insert( listScreen.begin() + 2, makeAccessibilityScreen( UILayer::Menu, true ) );
    UIAccessibilitySubsystem::collectInteractiveScreens( listScreen, listInteractive );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listInteractive.size() );
    SW_EXPECT_TRUE( listInteractive[0] == listScreen[3].get() );
    SW_EXPECT_TRUE( listInteractive[1] == listScreen[2].get() ); // 모달에서 멈춘다
}

SW_TEST_FILE_END()
