// CatalogGraphViewModelTest — 카탈로그 그래프 창(스킬 트리 · 퀘스트 흐름)의 화면 상태: 고름 · 이을 노드 고르기 · 배치 · 캔버스 id 변환(nogpu).
#include "pch.h"

#include "Editor/Panels/Asset/Catalog/Model/CatalogGraphViewModel.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestCatalogGraphViewModel )

using namespace sw;
using namespace sw::editor;

namespace
{
    struct CatalogGraphViewModelTestInternal
    {
        /** @brief 노드 0 → 1, 0 → 2 로 이은 그래프입니다. 1 과 2 는 같은 열이다. */
        [[nodiscard]] static CatalogGraph makeGraph()
        {
            CatalogGraph graph;
            graph._listNode.push_back( CatalogGraphNode{ "Root", {}, { "Yes", "No" }, 0 } );
            graph._listNode.push_back( CatalogGraphNode{ "Left", {}, {}, 1 } );
            graph._listNode.push_back( CatalogGraphNode{ "Right", {}, {}, 1 } );
            graph._listLink.push_back( CatalogGraphLink{ 0, 0, 1 } );
            graph._listLink.push_back( CatalogGraphLink{ 0, 1, 2 } );
            return graph;
        }
    };
} // namespace

/** @brief [CatalogGraphViewModelTest] 잇는 중에 누른 노드는 연결이 되고 고름은 그대로다. 고른 노드를 다시 누르면 그만두고, 항목을 바꾸면 첫 노드를 고른다 */
SW_TEST_CASE( CatalogGraphViewModelTest, PickingLinksWithoutMovingTheSelection )
{
    CatalogGraphViewModel model;
    SW_EXPECT_EQUAL( 0u, model.getSelectedNode() );
    SW_EXPECT_FALSE( model.pressNode( 2 ).has_value() );
    SW_EXPECT_EQUAL( 2u, model.getSelectedNode() );

    model.beginPick( 1 );
    const optional<CatalogGraphLink> link = model.pressNode( 0 );
    SW_REQUIRE_TRUE( link.has_value() );
    SW_EXPECT_EQUAL( 2u, link->_fromNode );
    SW_EXPECT_EQUAL( 1u, link->_fromOutput );
    SW_EXPECT_EQUAL( 0u, link->_toNode );
    SW_EXPECT_EQUAL( 2u, model.getSelectedNode() );
    SW_EXPECT_FALSE( model.isPicking() );

    model.beginPick( 0 );
    SW_EXPECT_FALSE( model.pressNode( 2 ).has_value() );
    SW_EXPECT_FALSE( model.isPicking() );
    model.selectEntry( 3 );
    SW_EXPECT_EQUAL( 3u, model.getSelectedEntry() );
    SW_EXPECT_EQUAL( 0u, model.getSelectedNode() );
}

/** @brief [CatalogGraphViewModelTest] 캔버스 id 는 노드 · 핀 · 연결로 되돌아온다. 같은 열은 문서 순서로 아래로 놓고, 그리지 않은 핀은 답하지 않는다 */
SW_TEST_CASE( CatalogGraphViewModelTest, CanvasIDsMapBackToTheGraph )
{
    CatalogGraphViewModel model;
    model.beginCanvasFrame( CatalogGraphViewModelTestInternal::makeGraph() );
    SW_EXPECT_TRUE( model.getEditState().isPlacing( CatalogGraphViewModel::makeNodeID( 0 ) ) ); // 처음 고른 노드는 캔버스에서도 고른다

    const vector<EditorGraphNodePlacement> listPlacement = model.computeLayout();
    SW_REQUIRE_EQUAL( size_t{ 3 }, listPlacement.size() );
    SW_EXPECT_TRUE( listPlacement[0]._position._x < listPlacement[1]._position._x );
    SW_EXPECT_EQUAL( listPlacement[1]._position._x, listPlacement[2]._position._x );
    SW_EXPECT_TRUE( listPlacement[1]._position._y < listPlacement[2]._position._y );

    const uint32           fromPin = CatalogGraphViewModel::makeOutputPinID( 0, 1 );
    const uint32           toPin   = CatalogGraphViewModel::makeInputPinID( 2 );
    const CatalogGraphLink link    = CatalogGraphViewModel::makeLink( fromPin, toPin );
    SW_EXPECT_EQUAL( 0u, link._fromNode );
    SW_EXPECT_EQUAL( 1u, link._fromOutput );
    SW_EXPECT_EQUAL( 2u, link._toNode );
    SW_EXPECT_TRUE( model.findPin( fromPin ).has_value() );
    SW_EXPECT_TRUE( model.findPin( toPin ).has_value() );
    SW_EXPECT_FALSE( model.findPin( CatalogGraphViewModel::makeOutputPinID( 0, 2 ) ).has_value() );
    SW_EXPECT_FALSE( model.findPin( CatalogGraphViewModel::makeInputPinID( 3 ) ).has_value() );

    SW_EXPECT_FALSE( model.findPressedNode( CatalogGraphViewModel::makeNodeID( 0 ) ).has_value() ); // 이미 고른 노드다
    SW_EXPECT_TRUE( model.findPressedNode( CatalogGraphViewModel::makeNodeID( 1 ) ) == optional<uint32>{ 1u } );
    const vector<CatalogGraphLink> listRemoved = model.collectLinks( { CatalogGraphViewModel::makeLinkID( 1 ) } );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listRemoved.size() );
    SW_EXPECT_EQUAL( 2u, listRemoved.front()._toNode );
}

SW_TEST_FILE_END()
