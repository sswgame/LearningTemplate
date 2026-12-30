/**
 * @file GimmickGraphSelfTests.cpp
 * @brief 기믹 그래프 확장의 에디터 자체 테스트입니다. 회로 편집 모델이 확장 안에서 동작하는지 확인합니다.
 *        패널이 에디터의 ImGui 컨텍스트에 그려지는지(바인더)는 `panels.everyPanelDraws` 가 등록된 모든 패널에 대해 본다.
 */
#include "pch.h"

#include "Editor/Base/EditorSelfTestCase.h"
#include "Editor/Shell/Widget/Model/EditorNodeGraphRules.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Gimmick/Model/GimmickGraphEditModel.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickNodeRegistry.h"

namespace sw::editor
{
    SW_TEST_FILE_BEGIN( GimmickGraphSelfTests )

    namespace
    {
        /** @brief 모델이 확장 이미지 안에서 노드 · 배선을 만들고 내보내는지 확인합니다. 기본 노드 종류 레지스트리가 확장에서도 보여야 합니다. */
        test::TestStep runModelBuildsACircuit( test::TestStepContext& context )
        {
            GimmickGraphEditModel  model( GameInstanceSubsystem::getSubsystem<GimmickNodeRegistrySubsystem>().getRegistry() );
            const optional<uint32> plateID = model.addNode( hashed_string( "Signal" ), float2{ 123.0f, -45.0f } );
            const optional<uint32> doorID  = model.addNode( hashed_string( "Door" ), float2{} );
            context.expect( plateID.has_value() && doorID.has_value(), "the default node registry has no Signal or Door" );
            if ( plateID.has_value() == false || doorID.has_value() == false )
                return test::TestStep::Done;
            context.expect( model.addWire( *plateID, "Active", *doorID, "Open" ).has_value(), "a Signal -> Door wire was rejected" );
            vector<EditorGraphNodeIssue> listIssue;
            model.collectNodeIssues( listIssue );
            context.expect( listIssue.empty(), "a valid two-node circuit reported problems" );
            // 복제는 노드 둘과 그 사이 배선 하나를 새 id 로 만든다(원본은 그대로).
            EditorNodeGraphRules::duplicateNodes( model, vector<uint32>{ *plateID, *doorID } );
            context.expect( model.getNodeCount() == 4 && model.getGraph()._listLink.size() == 2, "duplicating two wired nodes did not make two nodes and their wire" );

            // 노드 자리와 주석 상자는 컴포넌트 목록을 왕복한다 — 다시 읽어도 자동 배치로 흩어지지 않는다.
            GraphCommentBox comment{};
            comment._id   = 1;
            comment._text = "Door logic";
            model.editGraph()._listComment.push_back( comment );
            const GimmickGraph reloaded = GimmickGraph::fromDesc( model.getGraph().makeDesc(), {}, 1 );
            const bool         bKept    = reloaded._listNode[0]._position == float2{ 123.0f, -45.0f } && reloaded._listComment.size() == 1 && reloaded.toXML() == model.getGraph().toXML();
            context.expect( bKept, "node positions or comment boxes did not survive a component round trip" );
            return test::TestStep::Done;
        }
    } // namespace

    SW_EDITOR_SELF_TEST( gimmick, modelBuildsACircuit, &runModelBuildsACircuit )

    SW_TEST_FILE_END()
} // namespace sw::editor
