#include "pch.h"

#include "Core/Base/Constants.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/UI/Input/UIInputRouter.h"
#include "Engine/UI/Interface/WidgetVisibility.h"
#include "Engine/UI/Layout/UILayoutPass.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/Widget/ListViewWidget.h"
#include "Engine/UI/WidgetTree/UIFocusManager.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Compose/ScopedAssetTags.h"
#include "Unit/Engine/Platform/Input/InputSubsystemTestAccess.h"
#include "Unit/Engine/Platform/Input/InputTestUtil.h"
#include "Unit/Engine/UI/UISubsystemTestAccess.h"
#include "Unit/Engine/UI/WidgetTree/UITestLeaf.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestListViewWidget )

// ListViewWidgetTest — 가상 목록: 보이는 줄 + 2 만 만들고, 탐색으로 끝 줄까지 갔다가 첫 줄로 돌아오고, 한 줄 스크롤은 한 위젯만 다시 잇고, 항목이 적으면 남는 줄을 접는다. 위젯 트리만 돈다(nogpu).

using namespace sw;

namespace
{
    /** @struct ListViewWidgetTestAccess @brief `ListViewWidget` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ListViewWidgetTestAccess
    {
        static constexpr const utf8* kSetScrollOffset = "setScrollOffset";

        static void setScrollOffset( ListViewWidget& self, float32 scrollOffset ) { test::ReflectedMethod<void( float32 )>::call( self, kSetScrollOffset, scrollOffset ); }
    };

    struct ListViewTestUtil
    {
        static constexpr float2  kViewport{ 100.0f, 100.0f };
        static constexpr float32 kRowHeight = 20.0f; ///< 보이는 줄 5 + 2
        /** @brief 바인더가 불린 횟수입니다 — 위젯이 아니라 테스트가 센다(바인딩은 이 콜백을 부르는 일이다). `makeList` 가 0 으로 되돌린다. */
        static inline uint32 s_bindCount = 0;

        /** @brief 잎 위젯 줄을 만들고 항목 번호를 위젯 이름(바인더가 부른 횟수와 함께)으로 남기는 목록을 루트에 놓습니다. */
        static ListViewWidget& makeList( WidgetTree& tree, uint32 itemCount )
        {
            ListViewWidget& list = UITestUtil::setRoot<ListViewWidget>( tree );
            list.setRowHeight( kRowHeight );
            list.setRowFactory( SW_DELEGATE_LAMBDA( ListViewWidget::RowFactoryDelegate, []() -> unique_ptr<Widget>
            { return make_unique<UITestLeaf>( float2{ 10.0f, 10.0f } ); } ) );
            s_bindCount = 0;
            list.setRowBinder( SW_DELEGATE_LAMBDA( ListViewWidget::RowBinderDelegate, []( Widget& row, uint32 itemIndex )
            {
                ++s_bindCount;
                row.setName( hashed_string( to_string( static_cast<uint64>( itemIndex ) ) ) );
            } ) );
            list.setItemCount( itemCount );
            return list;
        }

        /**
         * @brief 만든 줄 위젯 수입니다. 개발 구성 칸 `_listRowItem` 을 이름으로 읽는다 — 칸 이름은 여기 한 곳에만 적는다(이름이 바뀌면 `requireCodeProperty` 가 치명 오류로 멈춘다).
         * @details `getValue` 는 비트 필드 갈래에서 수 변환(`static_cast<T>( 0 )`)까지 만들어 vector 에 쓰지 않고 주소(`getValuePointer`)로 읽는다.
         */
        static uint32 getCreatedRowCount( const ListViewWidget& list )
        {
            const PropertyInfo& rowItems = ListViewWidget::StaticType()->requireCodeProperty( hashed_string( "_listRowItem" ) );
            return static_cast<uint32>( rowItems.getValuePointer<vector<uint32>>( &list )->size() );
        }
    };
    using Util = ListViewTestUtil;
} // namespace

/** @brief [ListViewWidgetTest] 항목이 많아도 줄 위젯은 보이는 줄 + 2 뿐이고, 줄은 항목 번호로 찾는다 */
SW_TEST_CASE( ListViewWidgetTest, CreatesOnlyTheVisibleRows )
{
    WidgetTree      tree;
    ListViewWidget& list = Util::makeList( tree, 10000 );
    (void)UITestUtil::layout( tree, Util::kViewport );
    SW_EXPECT_EQUAL( 7u, Util::getCreatedRowCount( list ) );
    SW_EXPECT_EQUAL( 7u, Util::s_bindCount );
    SW_EXPECT_EQUAL( 0u, list.findItemIndex( *list.getChild( 0 ) ).value() );
    SW_EXPECT_EQUAL( 5u, list.findItemIndex( *list.getChild( 5 ) ).value() );
}

/** @brief [ListViewWidgetTest] 한 줄 스크롤은 위로 나간 위젯 하나만 새 항목에 다시 잇는다. 보이는 첫 줄의 바로 윗줄은 남긴다 */
SW_TEST_CASE( ListViewWidgetTest, ScrollingOneRowRebindsOneWidget )
{
    WidgetTree      tree;
    ListViewWidget& list = Util::makeList( tree, 100 );
    (void)UITestUtil::layout( tree, Util::kViewport );
    const uint32 bindsBefore = Util::s_bindCount;
    ListViewWidgetTestAccess::setScrollOffset( list, Util::kRowHeight );
    (void)UITestUtil::layout( tree, Util::kViewport );
    SW_EXPECT_EQUAL( bindsBefore, Util::s_bindCount );
    SW_EXPECT_EQUAL( 0u, list.findItemIndex( *list.getChild( 0 ) ).value() );
    ListViewWidgetTestAccess::setScrollOffset( list, 2.0f * Util::kRowHeight );
    (void)UITestUtil::layout( tree, Util::kViewport );
    SW_EXPECT_EQUAL( bindsBefore + 1u, Util::s_bindCount );
    SW_EXPECT_EQUAL( 7u, list.findItemIndex( *list.getChild( 0 ) ).value() ); // 항목 k 는 줄 k % 7 이 맡는다
    SW_EXPECT_EQUAL( 1u, list.findItemIndex( *list.getChild( 1 ) ).value() );
    SW_EXPECT_EQUAL( 7u, Util::getCreatedRowCount( list ) );
}

/** @brief [ListViewWidgetTest] 스크롤은 끝에서 멈추고, 항목으로 옮기기는 보이게 하는 최소만 움직인다 */
SW_TEST_CASE( ListViewWidgetTest, ScrollClampsAndScrollToItemMovesMinimally )
{
    WidgetTree      tree;
    ListViewWidget& list = Util::makeList( tree, 100 );
    (void)UITestUtil::layout( tree, Util::kViewport );
    ListViewWidgetTestAccess::setScrollOffset( list, 1.0e6f );
    SW_EXPECT_EQUAL( 1900.0f, list.getScrollOffset() ); // 100 × 20 − 100
    ListViewWidgetTestAccess::setScrollOffset( list, 0.0f );
    list.scrollToItem( 2 ); // 이미 보인다
    SW_EXPECT_EQUAL( 0.0f, list.getScrollOffset() );
    list.scrollToItem( 10 ); // 아래 끝에 걸린다: 11 × 20 − 100
    SW_EXPECT_EQUAL( 120.0f, list.getScrollOffset() );
    list.scrollToItem( 1 ); // 위 끝에 걸린다
    SW_EXPECT_EQUAL( 20.0f, list.getScrollOffset() );
}

/** @brief [ListViewWidgetTest] 항목이 줄보다 적으면 남는 줄을 접고, 항목을 없애면 어떤 줄도 항목을 맡지 않는다 */
SW_TEST_CASE( ListViewWidgetTest, ExtraRowsCollapseWhenItemsShrink )
{
    WidgetTree      tree;
    ListViewWidget& list = Util::makeList( tree, 100 );
    (void)UITestUtil::layout( tree, Util::kViewport );
    list.setItemCount( 2 );
    (void)UITestUtil::layout( tree, Util::kViewport );
    SW_EXPECT_EQUAL( 7u, Util::getCreatedRowCount( list ) );
    SW_EXPECT_TRUE( list.getChild( 1 )->getVisibility() != WidgetVisibility::Collapsed );
    SW_EXPECT_TRUE( list.getChild( 2 )->getVisibility() == WidgetVisibility::Collapsed );
    SW_EXPECT_FALSE( list.findItemIndex( *list.getChild( 2 ) ).has_value() );
    list.setItemCount( 0 );
    (void)UITestUtil::layout( tree, Util::kViewport );
    SW_EXPECT_FALSE( list.findItemIndex( *list.getChild( 0 ) ).has_value() );
}

/** @brief [ListViewWidgetTest] 아래 · 위 탐색은 보이는 끝에서 목록을 옮기며 한 줄씩 끝 줄까지 갔다가 첫 줄로 돌아온다. 보이는 높이가 줄 높이의 배수일 때와 아닐 때 모두다 */
SW_TEST_CASE( ListViewWidgetTest, NavigationReachesEveryRowBothWays )
{
    constexpr uint32 kItemCount = 13;
    for ( const float32 height : { 100.0f, 110.0f } )
    {
        const float2    viewport{ 100.0f, height };
        WidgetTree      tree;
        ListViewWidget& list = Util::makeList( tree, kItemCount );
        list.setRowFactory( SW_DELEGATE_LAMBDA( ListViewWidget::RowFactoryDelegate, []() -> unique_ptr<Widget>
        { return make_unique<UITestLeaf>( float2{ 10.0f, 10.0f }, true ); } ) );
        (void)UITestUtil::layout( tree, viewport );
        UIFocusManager focus;
        SW_REQUIRE_TRUE( focus.setFocus( tree, list.getChild( 0 )->getID() ) );
        const auto step = [&tree, &list, &focus, &viewport]( UINavigationDirection direction ) -> optional<uint32>
        {
            const bool bMoved = focus.navigate( tree, direction );
            (void)UITestUtil::layout( tree, viewport );
            const Widget* const pRow = tree.findWidgetByID( focus.getFocusedWidget() );
            return bMoved && pRow != nullptr ? list.findItemIndex( *pRow ) : nullopt;
        };
        for ( uint32 item = 1; item < kItemCount; ++item )
        {
            SW_REQUIRE_TRUE( step( UINavigationDirection::Down ) == optional<uint32>( item ) );
        }
        SW_EXPECT_FALSE( step( UINavigationDirection::Down ).has_value() );
        for ( uint32 item = kItemCount - 1; item > 0; --item )
        {
            SW_REQUIRE_TRUE( step( UINavigationDirection::Up ) == optional<uint32>( item - 1 ) );
        }
        SW_EXPECT_EQUAL( 0.0f, list.getScrollOffset() );
    }
}

/** @brief [ListViewWidgetTest] 휠은 내려가고, 끝에서는 처리하지 않아 부모가 받는다 */
SW_TEST_CASE( ListViewWidgetTest, WheelScrollsUntilTheEnd )
{
    WidgetTree      tree;
    ListViewWidget& list = Util::makeList( tree, 6 ); // 넘치는 양은 20
    (void)UITestUtil::layout( tree, Util::kViewport );
    UIPointerEvent wheel;
    wheel._type  = UIPointerEventType::Wheel;
    wheel._wheel = -1.0f;
    SW_EXPECT_TRUE( list.onPointerEvent( wheel, UIRoutePhase::Bubble ).isHandled() );
    SW_EXPECT_EQUAL( 20.0f, list.getScrollOffset() );
    SW_EXPECT_FALSE( list.onPointerEvent( wheel, UIRoutePhase::Bubble ).isHandled() );
}

/**
 * @brief [ListViewWidgetTest] 탐색 방식에서 연 줄 화면은 첫 갱신 뒤 첫 줄에 포커스가 선다 — 줄은 배치에서 생겨 화면을 올릴 때는 받을 위젯이 없다.
 *        포인터 방식이면 세우지 않는다(마우스 사용자에게 테두리를 보이지 않는다).
 */
SW_TEST_CASE( ListViewWidgetTest, ScreenFocusesTheFirstRowAfterItsFirstLayout )
{
    const test::ScopedAssetTags tagScope{ AssetTagSet{} }; // 화면 갱신이 올리는 화면 등급 태그를 케이스 끝에 되돌린다
    InputSubsystem              input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    for ( const UIInputMode mode : { UIInputMode::Pointer, UIInputMode::Navigation } )
    {
        UISubsystem uiSystem;
        SW_REQUIRE_TRUE( UISubsystemTestAccess::initialize( uiSystem, input, nullptr, AssetID{} ) );
        uiSystem.setInputMode( mode );

        unique_ptr<ListViewWidget> root  = make_unique<ListViewWidget>();
        ListViewWidget* const      pList = root.get();
        pList->setRowHeight( Util::kRowHeight );
        pList->setRowFactory( SW_DELEGATE_LAMBDA( ListViewWidget::RowFactoryDelegate, []() -> unique_ptr<Widget>
        { return make_unique<UITestLeaf>( float2{ 10.0f, 10.0f }, true ); } ) );
        pList->setItemCount( 3 );
        SW_REQUIRE_TRUE( uiSystem.pushScreen( make_unique<UIScreen>( UIScreenDef{}, std::move( root ) ) ) != kInvalidUIScreenHandle );
        const UIFocusManager& focus = uiSystem.getInputRouter().getFocusManager();
        SW_EXPECT_TRUE( focus.getFocusedWidget() == kInvalidWidgetID );

        uiSystem.update( RealSeconds{ 0.016f }, UISubsystemTestAccess::computeViewport( uiSystem, float2{ 640.0f, 360.0f }, 1.0f, float4{} ) );
        SW_REQUIRE_TRUE( pList->getChildCount() > 0 );
        const WidgetID expected = mode == UIInputMode::Navigation ? pList->getChild( 0 )->getID() : kInvalidWidgetID;
        SW_EXPECT_TRUE( focus.getFocusedWidget() == expected );
        UISubsystemTestAccess::shutdown( uiSystem );
    }
    InputSubsystemTestAccess::shutdown( input );
}

/** @brief [ListViewWidgetTest] 배치 중에 생긴 줄은 다음 갱신에서 계산된 스타일을 받는다 — 그 사이의 그리기가 스타일 무효화를 지우지 않는다 */
SW_TEST_CASE( ListViewWidgetTest, RowsCreatedInLayoutGetTheirStyleNextUpdate )
{
    const test::ScopedAssetTags tagScope{ AssetTagSet{} }; // 화면 갱신이 올리는 화면 등급 태그를 케이스 끝에 되돌린다
    InputSubsystem              input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    {
        UISubsystem uiSystem;
        SW_REQUIRE_TRUE( UISubsystemTestAccess::initialize( uiSystem, input, nullptr, AssetID{} ) );
        unique_ptr<ListViewWidget> root  = make_unique<ListViewWidget>();
        ListViewWidget* const      pList = root.get();
        pList->setRowHeight( Util::kRowHeight );
        pList->setRowFactory( SW_DELEGATE_LAMBDA( ListViewWidget::RowFactoryDelegate, []() -> unique_ptr<Widget>
        { return make_unique<UITestLeaf>( float2{ 10.0f, 10.0f } ); } ) );
        pList->setItemCount( 3 );
        SW_REQUIRE_TRUE( uiSystem.pushScreen( make_unique<UIScreen>( UIScreenDef{}, std::move( root ) ) ) != kInvalidUIScreenHandle );

        const UIViewport viewport = UISubsystemTestAccess::computeViewport( uiSystem, float2{ 640.0f, 360.0f }, 1.0f, float4{} );
        uiSystem.update( RealSeconds{ 0.016f }, viewport );
        SW_REQUIRE_TRUE( pList->getChildCount() > 0 );
        SW_EXPECT_TRUE( pList->getComputedStyle() != nullptr );
        uiSystem.update( RealSeconds{ 0.016f }, viewport );
        for ( const unique_ptr<Widget>& pRow : pList->getChildren() )
        {
            SW_EXPECT_TRUE( pRow->getComputedStyle() != nullptr );
        }
        UISubsystemTestAccess::shutdown( uiSystem );
    }
    InputSubsystemTestAccess::shutdown( input );
}

SW_TEST_FILE_END()
