#include "pch.h"

#include "Editor/Common/Widgets/Model/EditorNodeGraphRules.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Gimmick/Model/GimmickGraphEditModel.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickNodeRegistry.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedAssetIndex.h"

SW_TEST_FILE_BEGIN( TestGimmickGraphEditModel )

using namespace sw;
using namespace sw::editor;

SW_TEST_CASE( GimmickGraphEditModelTest, FirstNodeGoesToTheOrigin )
{
    const GimmickNodeRegistry   registry;
    const GimmickGraphEditModel model( registry );
    const float2                position = model.computeNewNodePosition();
    SW_EXPECT_EQUAL( 0.0f, position._x );
    SW_EXPECT_EQUAL( 0.0f, position._y );
}

/** @brief [GimmickGraphEditModelTest] 회로 검증이 거절한 노드의 문제는 그 노드의 그래프 번호에 붙는다(검증이 노드 id 를 출처로 적는다) */
SW_TEST_CASE( GimmickGraphEditModelTest, CircuitIssueLandsOnItsNode )
{
    GimmickNodeRegistry registry;
    GimmickNodeRegistry::registerBuiltinKinds( registry );
    GimmickGraphEditModel model( registry );
    (void)model.addNode( hashed_string( "Mover" ) ); // 앞 노드는 문제가 없다 — 번호가 앞 노드로 새지 않는지 본다
    const expected<uint32> moverID = model.addNode( hashed_string( "Mover" ) );
    SW_REQUIRE_TRUE( moverID.has_value() );
    model.getMutableNodes()[1]._params = "mode=pingpong";
    vector<EditorGraphNodeIssue> listIssue;
    model.collectNodeIssues( listIssue );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listIssue.size() );
    SW_EXPECT_EQUAL( *moverID, listIssue[0]._nodeID );
}

/** @brief [GimmickGraphEditModelTest] 앞 노드를 지운 뒤에도 번호로 찾고, 복제는 배선과 반전을 새 노드 사이로 옮긴다 */
SW_TEST_CASE( GimmickGraphEditModelTest, DuplicateRemapsWiresAfterARemoval )
{
    GimmickNodeRegistry registry;
    GimmickNodeRegistry::registerBuiltinKinds( registry );
    GimmickGraphEditModel  model( registry );
    const expected<uint32> removedID = model.addNode( hashed_string( "Mover" ) );
    const expected<uint32> plateID   = model.addNode( hashed_string( "Signal" ) );
    const expected<uint32> doorID    = model.addNode( hashed_string( "Door" ) );
    SW_REQUIRE_TRUE( removedID.has_value() && plateID.has_value() && doorID.has_value() );
    const expected<uint32> wireID = model.addWire( *plateID, "Active", *doorID, "Open" );
    SW_REQUIRE_TRUE( wireID.has_value() );
    SW_REQUIRE_TRUE( model.setWireInvert( *wireID, true ) );
    SW_REQUIRE_TRUE( model.removeNode( *removedID ) );
    SW_EXPECT_FALSE( model.findNodeIndex( *removedID ).has_value() );
    SW_EXPECT_EQUAL( 1u, model.findNodeIndex( *doorID ).value() );

    const vector<uint32> listCopy = model.duplicateNodes( vector<uint32>{ *plateID, *doorID }, float2{ 40.0f, 40.0f } );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listCopy.size() );
    SW_REQUIRE_EQUAL( size_t{ 2 }, model.getWires().size() );
    SW_EXPECT_EQUAL( listCopy[0], model.getWires()[1]._fromNode );
    SW_EXPECT_EQUAL( listCopy[1], model.getWires()[1]._toNode );
    SW_EXPECT_TRUE( model.getWires()[1]._bInvert );
}

/** @brief [GimmickGraphEditModelTest] 에셋 매개변수는 경로로 넣어도 정체성 참조로 적히고 경로로 보인다. 풀 수 없는 참조는 적힌 글 그대로 보인다(빈 칸으로 보이면 다음 확정이 지운다) */
SW_TEST_CASE( GimmickGraphEditModelTest, AssetParamIsWrittenByIdentityAndShownAsPath )
{
    vector<AssetIndexLayer> listLayer;
    listLayer.push_back( AssetIndexLayer{ "test", { AssetIndexEntry{ *AssetGUID::tryParse( "0000000000000000000000000000f1e5" ), "game/x/prefabs/barrel.prefab.xml" } } } );
    const test::ScopedAssetIndex scope{ std::move( *AssetIndex::merge( listLayer ) ) };
    GimmickNodeRegistry          registry;
    GimmickNodeRegistry::registerBuiltinKinds( registry );
    GimmickGraphEditModel  model( registry );
    const expected<uint32> spawnerID = model.addNode( hashed_string( "Spawner" ) );
    SW_REQUIRE_TRUE( spawnerID.has_value() );
    SW_REQUIRE_TRUE( model.setNodeParam( *spawnerID, "maxCount", "3" ) );
    SW_REQUIRE_TRUE( model.setNodeParam( *spawnerID, "prefab", "game/x/prefabs/barrel.prefab.xml" ) );
    SW_EXPECT_EQUAL( string( "maxCount=3; prefab=guid:0000000000000000000000000000f1e5" ), model.getNodes()[0]._params );

    const GimmickNodeKind* const pKind = model.findKindByGraphID( *spawnerID );
    SW_REQUIRE_TRUE( pKind != nullptr );
    const GimmickParamInfo& prefabInfo = pKind->_listParam[pKind->findParam( hashed_string( "prefab" ) ).value()];
    SW_EXPECT_EQUAL( string( "game/x/prefabs/barrel.prefab.xml" ), GimmickGraphEditModel::readParam( model.getNodes()[0]._params, prefabInfo ) );
    SW_EXPECT_EQUAL( string( "guid:0000000000000000000000000000dead" ), GimmickGraphEditModel::readParam( "prefab=guid:0000000000000000000000000000dead", prefabInfo ) );
}

/** @brief [GimmickGraphEditModelTest] 겹친 노드 id 를 읽으면 배선은 첫 노드에 붙는다 */
SW_TEST_CASE( GimmickGraphEditModelTest, WireBindsToTheFirstOfDuplicateIDs )
{
    const GimmickNodeRegistry registry;
    GimmickGraphEditModel     model( registry );
    vector<GimmickNodeDesc>   listNode( 2 );
    listNode[0]._id = hashed_string( "a" );
    listNode[1]._id = hashed_string( "a" );
    vector<GimmickWireDesc> listWire( 1 );
    listWire[0]._from = "a.Out";
    listWire[0]._to   = "a.In";
    model.populate( listNode, {}, listWire, {} );
    SW_REQUIRE_EQUAL( size_t{ 1 }, model.getWires().size() );
    SW_EXPECT_EQUAL( model.getNodes()[0]._graphID, model.getWires()[0]._fromNode );
    SW_EXPECT_EQUAL( model.getNodes()[0]._graphID, model.getWires()[0]._toNode );
}

SW_TEST_FILE_END()
