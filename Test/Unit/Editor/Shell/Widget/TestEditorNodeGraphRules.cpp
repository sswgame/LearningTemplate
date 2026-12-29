#include "pch.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Math/MathUtil.h"

#include "Editor/Shell/Widget/EditorNodeGraph.h"
#include "Editor/Shell/Widget/Model/EditorNodeGraphRules.h"

#include "Framework/TestCaseRegistration.h"

namespace sw::editor
{
    /** @struct EditorNodeGraphTestAccess @brief `EditorNodeGraph` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorNodeGraphTestAccess
    {
        static void pruneSeededComments( unordered_set<uint32>& inoutSeededSet, const vector<GraphCommentBox>& comments ) { EditorNodeGraph::pruneSeededComments( inoutSeededSet, comments ); }
    };
} // namespace sw::editor

SW_TEST_FILE_BEGIN( TestEditorNodeGraphRules )

using namespace sw;
using namespace sw::editor;

namespace
{
    struct EditorNodeGraphRulesTestInternal
    {
        static constexpr float32 kTolerance = MathUtil::kLooseEpsilon;

        /** @brief 노드 id 가 곧 자리 번호인 그래프의 복사 정책입니다. 조각은 노드 id 목록이고, 넣은 명령과 거리를 기록합니다. */
        struct ClipboardTestPolicy
        {
            using Fragment = vector<uint32>;

            vector<float2>         _positions{};
            uint32                 _insertedCount{ 0 };
            EditorGraphEditCommand _lastCommand{ EditorGraphEditCommand::None };
            float2                 _lastOffset{};

            bool copyFragment( vector<uint32>& inoutNodeIDs, Fragment& outFragment ) const
            {
                for ( const uint32 nodeID : inoutNodeIDs )
                {
                    if ( nodeID < _positions.size() )
                        outFragment.push_back( nodeID );
                }
                inoutNodeIDs = outFragment; // 없는 노드는 복사하지 않는다(잘라내기도 지우지 않는다)
                return outFragment.empty() == false;
            }
            string writeFragment( const Fragment& fragment ) const
            {
                string text;
                for ( const uint32 nodeID : fragment )
                {
                    text.push_back( static_cast<char>( '0' + nodeID ) );
                }
                return text;
            }
            bool readFragment( string_view text, Fragment& outFragment ) const
            {
                for ( const char letter : text )
                {
                    if ( letter < '0' || letter > '9' )
                        return false;
                    outFragment.push_back( static_cast<uint32>( letter - '0' ) );
                }
                return true;
            }
            void collectFragmentPositions( const Fragment& fragment, vector<float2>& outPositions ) const
            {
                for ( const uint32 nodeID : fragment )
                {
                    outPositions.push_back( _positions[nodeID] );
                }
            }
            void insertFragment( Fragment&& fragment, EditorGraphEditCommand command, const float2& offset )
            {
                _insertedCount += static_cast<uint32>( fragment.size() );
                _lastCommand = command;
                _lastOffset  = offset;
            }
        };

        static vector<EditorGraphNodeRect> makeThreeNodes()
        {
            return {
                EditorGraphNodeRect{1,   float2{ 10.0f, 50.0f }, float2{ 100.0f, 40.0f }},
                EditorGraphNodeRect{2,   float2{ 300.0f, 0.0f },  float2{ 60.0f, 20.0f }},
                EditorGraphNodeRect{3, float2{ 150.0f, 200.0f },  float2{ 40.0f, 80.0f }},
            };
        }
    };
} // namespace

/**
 * @brief [EditorNodeGraphRulesTest] 왼쪽 · 위 맞추기는 가장 바깥 노드의 끝으로 모으고, 노드 하나는 맞출 것이 없다
 */
SW_TEST_CASE( EditorNodeGraphRulesTest, AlignLeftAndTopUseOuterEdge )
{
    vector<EditorGraphNodeRect> rects = EditorNodeGraphRulesTestInternal::makeThreeNodes();
    SW_REQUIRE_TRUE( EditorNodeGraphRules::alignNodes( rects, EditorGraphAlign::Left ) );
    for ( const EditorGraphNodeRect& rect : rects )
    {
        SW_EXPECT_NEAR( 10.0f, rect._position._x, EditorNodeGraphRulesTestInternal::kTolerance );
    }
    SW_REQUIRE_TRUE( EditorNodeGraphRules::alignNodes( rects, EditorGraphAlign::Top ) );
    for ( const EditorGraphNodeRect& rect : rects )
    {
        SW_EXPECT_NEAR( 0.0f, rect._position._y, EditorNodeGraphRulesTestInternal::kTolerance );
    }

    vector<EditorGraphNodeRect> singleList{
        EditorGraphNodeRect{ 1, float2{ 5.0f, 5.0f }, float2{ 10.0f, 10.0f } }
    };
    SW_EXPECT_FALSE( EditorNodeGraphRules::alignNodes( singleList, EditorGraphAlign::Left ) );
}

/**
 * @brief [EditorNodeGraphRulesTest] 나누기는 양 끝을 두고 노드 사이 빈칸을 같게 하며, 노드 둘이면 하지 않는다
 */
SW_TEST_CASE( EditorNodeGraphRulesTest, DistributeKeepsEndsAndEqualGaps )
{
    vector<EditorGraphNodeRect> rects = EditorNodeGraphRulesTestInternal::makeThreeNodes();
    SW_REQUIRE_TRUE( EditorNodeGraphRules::alignNodes( rects, EditorGraphAlign::DistributeHorizontal ) );
    // 가로 범위 10 ~ 360, 폭 합 200 → 빈칸 (350 - 200) / 2 = 75. 순서: 1(10) → 3(185) → 2(300)
    SW_EXPECT_NEAR( 10.0f, rects[0]._position._x, EditorNodeGraphRulesTestInternal::kTolerance );
    SW_EXPECT_NEAR( 185.0f, rects[2]._position._x, EditorNodeGraphRulesTestInternal::kTolerance );
    SW_EXPECT_NEAR( 300.0f, rects[1]._position._x, EditorNodeGraphRulesTestInternal::kTolerance );

    vector<EditorGraphNodeRect> twoList{ rects[0], rects[1] };
    SW_EXPECT_FALSE( EditorNodeGraphRules::alignNodes( twoList, EditorGraphAlign::DistributeVertical ) );
}

/**
 * @brief [EditorNodeGraphRulesTest] 미니맵 변환은 노드와 보이는 범위를 모두 담고, 되돌리면 같은 캔버스 점이다
 */
SW_TEST_CASE( EditorNodeGraphRulesTest, MinimapFitsContentAndRoundTrips )
{
    const vector<EditorGraphNodeRect> rects = EditorNodeGraphRulesTestInternal::makeThreeNodes();
    EditorGraphMinimapTransform       transform{};
    SW_REQUIRE_TRUE( EditorNodeGraphRules::fitMinimap( rects, float2{ 0.0f, 0.0f }, float2{ 100.0f, 100.0f }, float2{ 180.0f, 120.0f }, transform ) );
    // 범위 0 ~ 360 × 0 ~ 280 → 배율 min(180/360, 120/280)
    SW_EXPECT_NEAR( 120.0f / 280.0f, transform._scale, EditorNodeGraphRulesTestInternal::kTolerance );
    const float2 mapPoint = EditorNodeGraphRules::canvasToMinimap( transform, float2{ 150.0f, 200.0f } );
    const float2 back     = EditorNodeGraphRules::minimapToCanvas( transform, mapPoint );
    SW_EXPECT_NEAR( 150.0f, back._x, EditorNodeGraphRulesTestInternal::kTolerance );
    SW_EXPECT_NEAR( 200.0f, back._y, EditorNodeGraphRulesTestInternal::kTolerance );
    SW_EXPECT_TRUE( EditorNodeGraphRules::findNearestNode( rects, float2{ 170.0f, 240.0f } ) == 3u );
    SW_EXPECT_FALSE( EditorNodeGraphRules::fitMinimap( rects, float2{}, float2{}, float2{ 0.0f, 120.0f }, transform ) );
}

/**
 * @brief [EditorNodeGraphRulesTest] 복사는 남은 노드만 글로 쓰고, 붙여 넣기는 조각의 왼쪽 위를 마우스 자리에, 복제는 고정 거리만큼 비켜 넣으며, 못 읽는 글은 넣지 않는다
 */
SW_TEST_CASE( EditorNodeGraphRulesTest, ClipboardCommandsShareOnePlacement )
{
    EditorNodeGraphRulesTestInternal::ClipboardTestPolicy policy{};
    policy._positions = {
        float2{100.0f, 50.0f},
        float2{ 40.0f, 80.0f},
        float2{300.0f, 10.0f}
    };

    vector<uint32> copies{ 0, 2, 7 };
    const string   text = EditorNodeGraphRules::copyNodes( policy, copies );
    SW_EXPECT_TRUE( text == "02" );
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( copies.size() ) ); // 잘라내기는 남은 목록만 지운다

    SW_REQUIRE_TRUE( EditorNodeGraphRules::pasteNodes( policy, string_view{ text }, float2{ 500.0f, 500.0f } ) );
    SW_EXPECT_EQUAL( 2u, policy._insertedCount );
    SW_EXPECT_TRUE( policy._lastCommand == EditorGraphEditCommand::Paste );
    // 조각 0 · 2 의 왼쪽 위는 (100, 10) 이고 마우스 (500, 500) 까지의 거리만큼 옮긴다
    SW_EXPECT_NEAR( 400.0f, policy._lastOffset._x, EditorNodeGraphRulesTestInternal::kTolerance );
    SW_EXPECT_NEAR( 490.0f, policy._lastOffset._y, EditorNodeGraphRulesTestInternal::kTolerance );

    EditorNodeGraphRules::duplicateNodes( policy, vector<uint32>{ 1 } );
    SW_EXPECT_EQUAL( 3u, policy._insertedCount );
    SW_EXPECT_TRUE( policy._lastCommand == EditorGraphEditCommand::Duplicate );
    SW_EXPECT_NEAR( EditorNodeGraphRules::kDuplicateOffset, policy._lastOffset._x, EditorNodeGraphRulesTestInternal::kTolerance );
    SW_EXPECT_NEAR( EditorNodeGraphRules::kDuplicateOffset, policy._lastOffset._y, EditorNodeGraphRulesTestInternal::kTolerance );

    EditorNodeGraphRules::duplicateNodes( policy, vector<uint32>{ 9 } ); // 없는 노드만 고르면 넣지 않는다
    SW_EXPECT_FALSE( EditorNodeGraphRules::pasteNodes( policy, "x", float2{} ) );
    vector<uint32> missingList{ 8 };
    SW_EXPECT_TRUE( EditorNodeGraphRules::copyNodes( policy, missingList ).empty() );
    SW_EXPECT_EQUAL( 3u, policy._insertedCount );
}

/**
 * @brief [EditorNodeGraphTest] 주석 지우기는 고른 id 만 지우고 지운 것이 있을 때만 참인지 검증
 */
SW_TEST_CASE( EditorNodeGraphTest, RemoveCommentsRemovesListedIDsOnly )
{
    vector<GraphCommentBox> comments( 3 );
    comments[0]._id = 1;
    comments[1]._id = 2;
    comments[2]._id = 3;
    SW_EXPECT_FALSE( EditorNodeGraph::removeComments( comments, {} ) );
    SW_EXPECT_FALSE( EditorNodeGraph::removeComments( comments, { 9 } ) );
    SW_EXPECT_TRUE( EditorNodeGraph::removeComments( comments, { 2 } ) );
    SW_REQUIRE_TRUE( comments.size() == 2 );
    SW_EXPECT_EQUAL( 1, comments[0]._id );
    SW_EXPECT_EQUAL( 3, comments[1]._id );
}

/**
 * @brief [EditorNodeGraphTest] 지운 주석 상자의 id 는 "캔버스에 넣은 상자" 에서 빠진다 — 남으면 가장 큰 id 를 지운 뒤 더한 새 상자가 같은 id 로 지운 상자의 자리에 그려졌다
 */
SW_TEST_CASE( EditorNodeGraphTest, RemovedCommentIDsLeaveTheSeededSet )
{
    vector<GraphCommentBox> comments( 3 );
    comments[0]._id = 1;
    comments[1]._id = 2;
    comments[2]._id = 3;
    unordered_set<uint32> seededSet;
    for ( const GraphCommentBox& comment : comments )
    {
        seededSet.insert( comment._id );
    }
    EditorNodeGraphTestAccess::pruneSeededComments( seededSet, comments );
    SW_EXPECT_EQUAL( size_t{ 3 }, seededSet.size() ); // 지운 것이 없으면 그대로다

    SW_REQUIRE_TRUE( EditorNodeGraph::removeComments( comments, { 3 } ) );
    EditorNodeGraphTestAccess::pruneSeededComments( seededSet, comments );
    SW_EXPECT_EQUAL( size_t{ 2 }, seededSet.size() );
    SW_EXPECT_FALSE( ContainerUtil::contains( seededSet, 3u ) ); // 다음에 더할 상자의 id(가장 큰 id + 1)다
    SW_EXPECT_TRUE( ContainerUtil::contains( seededSet, 1u ) );
}

/**
 * @brief [EditorNodeGraphRulesTest] 에셋 → 노드 종류 표는 확장자가 맞는 첫 줄을 고르고(대소문자 무시), 맞는 줄이 없으면 비어 있다 — 그 캔버스는 놓을 자리를 열지 않는다
 */
SW_TEST_CASE( EditorNodeGraphRulesTest, AssetNodeTypeIsPickedByExtension )
{
    const vector<EditorGraphAssetNodeRule> rules{
        EditorGraphAssetNodeRule{         ".png",  7},
        EditorGraphAssetNodeRule{".matgraph.xml",  9},
        EditorGraphAssetNodeRule{         ".png", 11}, // 같은 확장자의 뒷줄은 쓰이지 않는다
    };
    const optional<uint32> texture = EditorNodeGraphRules::findAssetNodeType( rules, "raw/engine/textures/particles/kenney/particle/circle_01.png" );
    SW_REQUIRE_TRUE( texture.has_value() );
    SW_EXPECT_EQUAL( 7u, *texture );
    const optional<uint32> upper = EditorNodeGraphRules::findAssetNodeType( rules, "game/x/ICON.PNG" );
    SW_REQUIRE_TRUE( upper.has_value() );
    SW_EXPECT_EQUAL( 7u, *upper );
    const optional<uint32> subgraph = EditorNodeGraphRules::findAssetNodeType( rules, "engine/materials/layer.matgraph.xml" );
    SW_REQUIRE_TRUE( subgraph.has_value() );
    SW_EXPECT_EQUAL( 9u, *subgraph );
    SW_EXPECT_FALSE( EditorNodeGraphRules::findAssetNodeType( rules, "dev/editor/automation/engine/editor/asset_move/pack/probe.material" ).has_value() );
    SW_EXPECT_FALSE( EditorNodeGraphRules::findAssetNodeType( rules, "" ).has_value() );
    SW_EXPECT_FALSE( EditorNodeGraphRules::findAssetNodeType( vector<EditorGraphAssetNodeRule>{}, "a.png" ).has_value() );
}

/**
 * @brief [EditorNodeGraphRulesTest] 도달 판정은 시작 노드에서 링크를 따라간다 — 들어오는 링크가 있어도 시작과 끊긴 순환 섬은 도달하지 못한다
 */
SW_TEST_CASE( EditorNodeGraphRulesTest, UnreachableNodesAreFoundFromTheStart )
{
    // 1 → 2 → 3 은 시작에서 이어지고, 4 ⇄ 5 는 서로 링크가 있지만 시작과 끊겼다.
    const vector<uint32>          nodes{ 1, 2, 3, 4, 5 };
    const vector<uint32>          startNodes{ 1 };
    const vector<EditorGraphEdge> edges{
        EditorGraphEdge{1, 2},
        EditorGraphEdge{2, 3},
        EditorGraphEdge{4, 5},
        EditorGraphEdge{5, 4},
    };
    vector<EditorGraphNodeIssue> issues;
    EditorNodeGraphRules::collectUnreachableNodes( nodes, startNodes, edges, issues );
    SW_REQUIRE_EQUAL( size_t{ 2 }, issues.size() );
    SW_EXPECT_EQUAL( 4u, issues[0]._nodeID );
    SW_EXPECT_EQUAL( 5u, issues[1]._nodeID );

    EditorNodeGraphRules::collectUnreachableNodes( nodes, vector<uint32>{}, edges, issues );
    SW_EXPECT_EQUAL( size_t{ 5 }, issues.size() ); // 시작이 없으면 아무것도 돌지 않는다
}

/**
 * @brief [EditorNodeGraphRulesTest] 노드 id 표는 같은 이름의 노드가 옛 id 를 옛 순서대로 한 번씩 이어 받고, 모자란 노드 · 새 이름은 새 id 를 받는다
 */
SW_TEST_CASE( EditorNodeGraphRulesTest, NodeIDTableKeepsIDsOfSameNamesInOrder )
{
    EditorGraphNodeIDTable table;
    table.rebuild( { "a", "b", "a" } );
    const uint32 firstA  = table.getID( 0 );
    const uint32 nodeB   = table.getID( 1 );
    const uint32 secondA = table.getID( 2 );
    SW_REQUIRE_TRUE( firstA != secondA );

    table.rebuild( { "b", "a", "c", "a", "a" } );
    SW_EXPECT_EQUAL( nodeB, table.getID( 0 ) );
    SW_EXPECT_EQUAL( firstA, table.getID( 1 ) ); // 같은 이름은 옛 순서대로 받는다
    SW_EXPECT_EQUAL( secondA, table.getID( 3 ) );
    const uint32 newC     = table.getID( 2 );
    const uint32 extraA   = table.getID( 4 );
    const bool   bCIsNew  = newC != firstA && newC != secondA && newC != nodeB;
    const bool   bExtraIsNew = extraA != firstA && extraA != secondA && extraA != nodeB && extraA != newC;
    SW_EXPECT_TRUE( bCIsNew );
    SW_EXPECT_TRUE( bExtraIsNew ); // 옛 id 가 모자라면 새 id 다
}

SW_TEST_FILE_END()
