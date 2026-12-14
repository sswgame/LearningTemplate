#include "pch.h"

#include "Editor/Common/Widgets/Model/EditorNodeGraphRules.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Gimmick/Model/GimmickGraphEditModel.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickNodeRegistry.h"

#include "Framework/TestCaseRegistration.h"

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

SW_TEST_FILE_END()
