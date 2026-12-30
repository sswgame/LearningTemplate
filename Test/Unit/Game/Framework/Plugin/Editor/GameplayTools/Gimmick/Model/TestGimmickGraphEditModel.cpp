#include "pch.h"

#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"
#include "Editor/Shell/Widget/Model/EditorNodeGraphRules.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Gimmick/Model/GimmickGraphEditModel.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickNodeRegistry.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Base/Workspace/EditorTestWorkspace.h"
#include "Unit/Engine/Data/Content/ScopedAssetIndex.h"

SW_TEST_FILE_BEGIN( TestGimmickGraphEditModel )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @brief 내장 노드 종류를 가진 레지스트리와, 알림을 받아 두기만 하는 창구를 건 모델입니다(씬 없이 편집 명령을 본다). */
    struct GimmickGraphFixture
    {
        GimmickNodeRegistry   _registry;
        GimmickGraphEditModel _model{ _registry };
        vector<string>        _listEdit;
        DocumentEditRecorder  _recorder{ SW_DELEGATE_METHOD( DocumentEditRecorder::RecordDelegate, &GimmickGraphFixture::record, this ) };

        GimmickGraphFixture()
        {
            GimmickNodeRegistry::registerBuiltinTypes( _registry );
            _model.setDocumentEditRecorder( _recorder );
        }
        void record( string_view label ) { _listEdit.push_back( string{ label } ); }
    };
} // namespace

SW_TEST_CASE( GimmickGraphEditModelTest, FirstNodeGoesToTheOrigin )
{
    const GimmickNodeRegistry   registry;
    const GimmickGraphEditModel model( registry );
    const float2                position = model.computeNewNodePosition();
    SW_EXPECT_EQUAL( 0.0f, position._x );
    SW_EXPECT_EQUAL( 0.0f, position._y );
}

/** @brief [GimmickGraphEditModelTest] 회로 검증이 거절한 노드의 문제는 그 노드의 id 에 붙는다(검증이 노드 이름을 출처로 적는다) */
SW_TEST_CASE( GimmickGraphEditModelTest, CircuitIssueLandsOnItsNode )
{
    GimmickGraphFixture fixture;
    (void)fixture._model.addNode( hashed_string( "Mover" ), float2{} ); // 앞 노드는 문제가 없다 — id 가 앞 노드로 새지 않는지 본다
    const optional<uint32> moverID = fixture._model.addNode( hashed_string( "Mover" ), float2{} );
    SW_REQUIRE_TRUE( moverID.has_value() );
    fixture._model.editGraph()._listNode[1]._params = "mode=pingpong";
    vector<EditorGraphNodeIssue> listIssue;
    fixture._model.collectNodeIssues( listIssue );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listIssue.size() );
    SW_EXPECT_EQUAL( *moverID, listIssue[0]._nodeID );
}

/** @brief [GimmickGraphEditModelTest] 앞 노드를 지운 뒤에도 id 로 찾고, 복제는 배선과 반전을 새 이름의 새 노드 사이로 옮긴다 */
SW_TEST_CASE( GimmickGraphEditModelTest, DuplicateRemapsWiresAfterARemoval )
{
    GimmickGraphFixture    fixture;
    GimmickGraphEditModel& model     = fixture._model;
    const optional<uint32> removedID = model.addNode( hashed_string( "Mover" ), float2{} );
    const optional<uint32> plateID   = model.addNode( hashed_string( "Signal" ), float2{} );
    const optional<uint32> doorID    = model.addNode( hashed_string( "Door" ), float2{} );
    SW_REQUIRE_TRUE( removedID.has_value() && plateID.has_value() && doorID.has_value() );
    const optional<uint32> wireID = model.addWire( *plateID, "Active", *doorID, "Open" );
    SW_REQUIRE_TRUE( wireID.has_value() );
    SW_REQUIRE_TRUE( model.setWireInvert( *wireID, true ) );
    model.applyRemovals( {}, { *removedID } );
    SW_EXPECT_FALSE( model.findNodeIndexByID( *removedID ).has_value() );
    SW_EXPECT_EQUAL( 1u, model.findNodeIndexByID( *doorID ).value() );

    EditorNodeGraphRules::duplicateNodes( model, vector<uint32>{ *plateID, *doorID } );
    const GimmickGraph& graph = model.getGraph();
    SW_REQUIRE_EQUAL( size_t{ 4 }, graph._listNode.size() );
    SW_REQUIRE_EQUAL( size_t{ 2 }, graph._listLink.size() );
    SW_EXPECT_TRUE( graph._listNode[2]._name == hashed_string( "signal_2" ) );
    SW_EXPECT_TRUE( graph._listNode[3]._name == hashed_string( "door_2" ) );
    SW_EXPECT_EQUAL( graph._listNode[2]._id, graph._listLink[1]._fromNode );
    SW_EXPECT_EQUAL( graph._listNode[3]._id, graph._listLink[1]._toNode );
    SW_EXPECT_TRUE( graph._listLink[1]._bInvert );
}

/** @brief [GimmickGraphEditModelTest] 복사 글은 매개변수 · 대상 · 배선을 지니고 돌아온다. 결함이면 붙여 넣은 노드가 빈 노드가 된다 */
SW_TEST_CASE( GimmickGraphEditModelTest, PasteKeepsParamsTargetAndWires )
{
    GimmickGraphFixture    fixture;
    GimmickGraphEditModel& model    = fixture._model;
    const GameObjectHandle target   = GameObjectHandle::make( 7, 3 );
    const optional<uint32> signalID = model.addNode( hashed_string( "Signal" ), float2{} );
    const optional<uint32> doorID   = model.addNode( hashed_string( "Door" ), float2{} );
    SW_REQUIRE_TRUE( signalID.has_value() && doorID.has_value() );
    SW_REQUIRE_TRUE( model.addWire( *signalID, "Active", *doorID, "Open" ).has_value() );
    SW_REQUIRE_TRUE( model.setNodeParam( *doorID, "openTime", "0.5" ) );
    SW_REQUIRE_TRUE( model.setNodeTarget( *doorID, target ) );

    vector<uint32> listCopied{ *signalID, *doorID };
    const string   text = EditorNodeGraphRules::copyNodes( model, listCopied );
    SW_REQUIRE_TRUE( EditorNodeGraphRules::pasteNodes( model, text, float2{ 500.0f, 0.0f } ) );
    const GimmickGraph& graph = model.getGraph();
    SW_REQUIRE_EQUAL( size_t{ 4 }, graph._listNode.size() );
    SW_EXPECT_EQUAL( string( "openTime=0.5" ), graph._listNode[3]._params );
    SW_EXPECT_TRUE( graph._listNode[3]._target == target );
    SW_REQUIRE_EQUAL( size_t{ 2 }, graph._listLink.size() );
    SW_EXPECT_EQUAL( graph._listNode[3]._id, graph._listLink[1]._toNode );
}

/** @brief [GimmickGraphEditModelTest] 에셋 매개변수는 경로로 넣어도 정체성 참조로 적히고 경로로 보인다. 풀 수 없는 참조는 적힌 글 그대로 보인다(빈 칸으로 보이면 다음 확정이 지운다) */
SW_TEST_CASE( GimmickGraphEditModelTest, AssetParamIsWrittenByIdentityAndShownAsPath )
{
    vector<AssetIndexLayer> listLayer;
    listLayer.push_back( AssetIndexLayer{ "test", { AssetIndexEntry{ *AssetGUID::tryParse( "0000000000000000000000000000f1e5" ), "game/x/prefabs/barrel.prefab.xml" } } } );
    const test::ScopedAssetIndex scope{ std::move( *AssetIndex::merge( listLayer ) ) };
    GimmickGraphFixture          fixture;
    GimmickGraphEditModel&       model     = fixture._model;
    const optional<uint32>       spawnerID = model.addNode( hashed_string( "Spawner" ), float2{} );
    SW_REQUIRE_TRUE( spawnerID.has_value() );
    SW_REQUIRE_TRUE( model.setNodeParam( *spawnerID, "maxCount", "3" ) );
    SW_REQUIRE_TRUE( model.setNodeParam( *spawnerID, "prefab", "game/x/prefabs/barrel.prefab.xml" ) );
    SW_EXPECT_EQUAL( string( "maxCount=3; prefab=guid:0000000000000000000000000000f1e5" ), model.getGraph()._listNode[0]._params );

    const GimmickNodeType* const pType = model.findTypeByNodeID( *spawnerID );
    SW_REQUIRE_TRUE( pType != nullptr );
    const GimmickParamInfo& prefabInfo = pType->_listParam[pType->findParam( hashed_string( "prefab" ) ).value()];
    SW_EXPECT_EQUAL( string( "game/x/prefabs/barrel.prefab.xml" ), GimmickGraphEditModel::readParam( model.getGraph()._listNode[0]._params, prefabInfo ) );
    SW_EXPECT_EQUAL( string( "guid:0000000000000000000000000000dead" ), GimmickGraphEditModel::readParam( "prefab=guid:0000000000000000000000000000dead", prefabInfo ) );
}

/** @brief [GimmickGraphEditModelTest] 겹친 노드 이름을 읽으면 배선과 이어 받는 id 는 첫 노드의 것이고, 끝을 못 찾은 배선은 그대로 다시 쓴다 */
SW_TEST_CASE( GimmickGraphEditModelTest, WireBindsToTheFirstOfDuplicateNames )
{
    GimmickGraphDesc desc;
    desc._listNode.resize( 2 );
    desc._listNode[0]._id = hashed_string( "a" );
    desc._listNode[1]._id = hashed_string( "a" );
    desc._listWire.resize( 2 );
    desc._listWire[0]._from = "a.Out";
    desc._listWire[0]._to   = "a.In";
    desc._listWire[1]._from = "gone.Out";
    desc._listWire[1]._to   = "a.In";
    unordered_map<hashed_string, uint32> mapKnownID;
    mapKnownID.emplace( hashed_string( "a" ), 9u );
    const GimmickGraph graph = GimmickGraph::fromDesc( desc, mapKnownID, 20 );
    SW_REQUIRE_EQUAL( size_t{ 1 }, graph._listLink.size() );
    SW_EXPECT_EQUAL( 9u, graph._listNode[0]._id );
    SW_EXPECT_EQUAL( 20u, graph._listNode[1]._id );
    SW_EXPECT_EQUAL( 9u, graph._listLink[0]._fromNode );
    SW_EXPECT_EQUAL( 9u, graph._listLink[0]._toNode );
    const GimmickGraphDesc written = graph.makeDesc();
    SW_REQUIRE_EQUAL( size_t{ 2 }, written._listWire.size() );
    SW_EXPECT_EQUAL( string( "gone.Out" ), written._listWire[1]._from );
}

/** @brief [GimmickGraphEditModelTest] 구조 편집은 바로 알리고, 배치는 마우스를 놓은 뒤 한 번만 알린다. 결함이면 끌기 하나가 되돌리기 여러 단계가 된다 */
SW_TEST_CASE( GimmickGraphEditModelTest, LayoutEditWaitsForTheMouseRelease )
{
    GimmickGraphFixture fixture;
    SW_REQUIRE_TRUE( fixture._model.addNode( hashed_string( "Signal" ), float2{} ).has_value() );
    SW_EXPECT_TRUE( fixture._model.publishEditWhenReleased( true ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, fixture._listEdit.size() );
    SW_EXPECT_EQUAL( string( "Add Gimmick Node" ), fixture._listEdit[0] );

    fixture._model.recordNodePosition( 0, float2{ 40.0f, 0.0f } );
    SW_EXPECT_FALSE( fixture._model.publishEditWhenReleased( true ) );
    fixture._model.recordNodePosition( 0, float2{ 80.0f, 0.0f } );
    SW_EXPECT_FALSE( fixture._model.publishEditWhenReleased( true ) );
    SW_EXPECT_TRUE( fixture._model.publishEditWhenReleased( false ) );
    SW_EXPECT_FALSE( fixture._model.publishEditWhenReleased( false ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, fixture._listEdit.size() );
    SW_EXPECT_EQUAL( string( "Move Gimmick Nodes" ), fixture._listEdit[1] );
}

/**
 * @brief [GimmickGraphEditModelTest] 미리보기 씬의 회로를 편집하면 그 회로에 쓰이고 그 창의 스택에 한 단계로 남으며, 되돌려 다시 읽어도 남은 노드의 id 와 고름이 이어진다
 * @details 결함이면 회로를 활성 씬에서 찾아 쓰기가 지거나, 되돌린 뒤 고름이 풀리거나 다른 노드로 옮겨 간다.
 */
SW_TEST_CASE( GimmickGraphEditModelTest, PreviewSceneCircuitIsWrittenAndReloadedAfterUndo )
{
    test::EditorTestWorkspace::runWithPreviewSelection( "GimmickGraphPreview", []( GameObjectManager& manager, EditorSelectionSubsystem& selection, CommandStack& stack )
    {
        GameObject* const pOwner = manager.createGameObject( hashed_string( "GimmickOwner" ) );
        SW_REQUIRE_NOT_NULL( pOwner );
        GimmickComponent* const pCircuit = pOwner->addComponent<GimmickComponent>();
        SW_REQUIRE_NOT_NULL( pCircuit );
        pCircuit->addNode( hashed_string( "plate" ), hashed_string( "Signal" ), "" );
        const GameObjectHandle ownerHandle = pOwner->getHandle();
        selection.selectObject( pOwner );
        EditorFocusUtil::setFocusedSelection( &selection );

        GimmickNodeRegistry registry;
        GimmickNodeRegistry::registerBuiltinTypes( registry );
        GimmickGraphEditModel model( registry );
        SW_REQUIRE_TRUE( model.sync() == GimmickSyncResult::Reloaded );
        SW_EXPECT_TRUE( model.sync() == GimmickSyncResult::Unchanged );
        SW_REQUIRE_EQUAL( 1u, model.getNodeCount() );
        SW_EXPECT_EQUAL( string( "GimmickOwner" ), model.getOwnerName() );
        const uint32 plateID = model.makeNodeID( 0 );

        SW_REQUIRE_TRUE( model.addNode( hashed_string( "Door" ), float2{ 260.0f, 0.0f } ).has_value() );
        SW_EXPECT_TRUE( model.publishEditWhenReleased( false ) );
        SW_REQUIRE_EQUAL( size_t{ 1 }, stack.getCommandCount() );
        SW_EXPECT_TRUE( model.sync() == GimmickSyncResult::Unchanged ); // 방금 쓴 내용을 바깥 변경으로 읽지 않는다
        SW_EXPECT_EQUAL( 2, pCircuit->getCircuit().getNodeCount() );

        model.selectNodeByID( plateID );
        stack.undo();
        SW_REQUIRE_NOT_NULL( manager.resolveGameObject( ownerHandle ) );
        SW_REQUIRE_TRUE( model.sync() == GimmickSyncResult::Reloaded );
        SW_REQUIRE_EQUAL( 1u, model.getNodeCount() );
        SW_EXPECT_EQUAL( plateID, model.makeNodeID( 0 ) );
        SW_EXPECT_TRUE( model.findSelectedNodeIndex().has_value() );
        EditorFocusUtil::setFocusedSelection( nullptr );
    } );
}

SW_TEST_FILE_END()
