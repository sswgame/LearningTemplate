/**
 * @file BehaviorTreeSelfTests.cpp
 * @brief 행동 트리 편집 창 확장의 에디터 자체 테스트입니다. 확장 패널이 에디터의 ImGui 컨텍스트에 그려지는지(바인더)와, 편집 모델이 확장 이미지 안에서 읽고 쓰는지 확인합니다.
 */
#include "pch.h"

#include "Editor/Common/EditorSelfTestCase.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Undo/DocumentEditRecorder.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/AI/BehaviorTreePanel.h"
#include "Game/Framework/Plugin/Editor/GameplayTools/AI/Model/BehaviorTreeEditModel.h"

#include "Foundation/Reflection/TypeInfo.h"

#include <imgui.h>
#include <imgui_internal.h>

namespace sw::editor
{
    SW_TEST_FILE_BEGIN( BehaviorTreeSelfTests )

    namespace
    {
        struct BehaviorTreeSelfTestsInternal
        {
            /** @brief 확장 패널이 등록 목록에 올라 그려지는지 확인합니다. 바인더가 틀리면 확장의 ImGui::Begin 이 다른 컨텍스트로 가서 이 창이 에디터에 없습니다. */
            static test::TestStep runPanelDraws( test::TestStepContext& context )
            {
                const bool bEditorActive = editor::isEditorShellActive();
                if ( context.expect( bEditorActive, "no editor context" ) == false )
                    return test::TestStep::Done;
                if ( context.getStepIndex() == 0 )
                {
                    context.expect( editor::getSubsystem<EditorPanelRegistrySubsystem>().setPanelOpen<BehaviorTreePanel>( true ), "behavior tree panel is not registered" );
                    return test::TestStep::WaitStable; // 열린 패널이 도킹 · 그리기를 마칠 때까지
                }
                const ImGuiWindow* pWindow = ImGui::FindWindowByName( BehaviorTreePanel::kPanelTitle );
                context.expect( pWindow != nullptr && pWindow->DrawList->VtxBuffer.Size > 0, "behavior tree panel drew nothing in the editor's ImGui context" );
                (void)editor::getSubsystem<EditorPanelRegistrySubsystem>().setPanelOpen<BehaviorTreePanel>( false ); // 닫기 실패는 위의 expect 가 이미 알렸다
                return test::TestStep::Done;
            }

            /** @brief 모델이 확장 이미지 안에서 트리를 읽고 같은 글로 되쓰는지 확인합니다(노드 이름표 표가 확장에서도 보여야 한다). */
            static test::TestStep runModelRoundTrips( test::TestStepContext& context )
            {
                const DocumentEditRecorder recorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view ) {} ) }; // 편집 연산은 알린다 — 문서 패널 대신 받는다
                BehaviorTreeEditModel      model;
                model.registerDocumentEditRecorder( recorder );
                const expected<uint32> root = model.addNode( BehaviorTreeEditModel::kNoNode, BehaviorNodeKind::Selector );
                const expected<uint32> wait = root.has_value() ? model.addNode( *root, BehaviorNodeKind::Wait ) : root;
                context.expect( wait.has_value(), "the model rejected a Selector with a Wait child" );
                if ( root.has_value() == false || wait.has_value() == false )
                    return test::TestStep::Done; // 위 expect 가 이미 알렸다
                string                text = model.write();
                BehaviorTreeEditModel reread;
                context.expect( reread.parse( text ).has_value(), "the model could not read what it wrote" );
                context.expect( reread.write() == text, "writing the re-read tree gave a different text" );

                // 칸은 종류마다의 스키마(`BehaviorTreeNodeParams.h`)로 읽고 쓴다 — 열거 이름 · 불리언 · 기본값 생략이 같은 글로 돌아온다.
                const string_view     kAuthored = "<BehaviorTree><Selector name=\"Root\" reactive=\"true\"><BlackboardCondition test=\"blackboard(Threat) &gt; 2\" abort=\"LowerPriority\">"
                                                  "<MoveTo key=\"Goal\"/></BlackboardCondition></Selector></BehaviorTree>";
                BehaviorTreeEditModel authored;
                context.expect( authored.parse( kAuthored ).has_value(), "the model could not read a hand-written tree" );
                const BehaviorTreeEditNode*             pRoot       = authored.find( authored.getRootID() );
                const BehaviorTreeEditNode*             pCondition  = pRoot != nullptr && pRoot->_listChild.size() == 1 ? authored.find( pRoot->_listChild[0] ) : nullptr;
                const BehaviorTreeEditNode*             pMove       = pCondition != nullptr && pCondition->_listChild.size() == 1 ? authored.find( pCondition->_listChild[0] ) : nullptr;
                const BehaviorSelectorParams*           pSelector   = pRoot != nullptr ? pRoot->_params.find<BehaviorSelectorParams>() : nullptr;
                const BehaviorConditionDecoratorParams* pDecorator  = pCondition != nullptr ? pCondition->_params.find<BehaviorConditionDecoratorParams>() : nullptr;
                const BehaviorMoveToParams*             pMoveTo     = pMove != nullptr ? pMove->_params.find<BehaviorMoveToParams>() : nullptr;
                const bool                              bProperties = pSelector != nullptr && pSelector->_bReactive && pRoot->_name == "Root" && pDecorator != nullptr && pDecorator->_test == "blackboard(Threat) > 2" &&
                                         pDecorator->_abort == BehaviorAbortMode::LowerPriority && pMoveTo != nullptr && pMoveTo->_key == "Goal" && pMoveTo->_repathDistance == 0.5f;
                context.expect( bProperties, "the node fields were not read through the schema" );
                BehaviorTreeEditModel rewritten;
                context.expect( rewritten.parse( authored.write() ).has_value() && rewritten.write() == authored.write(), "a hand-written tree did not survive write and read" );
                context.expect( authored.write().find( "repathDistance" ) == string::npos, "a default value was written out" );

                // 하위 트리 복제는 바로 뒤 형제로 들어가고, 붙여 넣기는 고른 부모의 맨 뒤 자식이다. 루트 복제 · 잎 아래 붙이기는 모델을 그대로 둔다.
                const expected<uint32> copy = model.duplicateSubtree( *wait );
                context.expect( copy.has_value() && model.find( *root )->_listChild.size() == 2 && model.find( *root )->_listChild[1] == *copy, "duplicating a Wait did not add it right after the original" );
                const expected<uint32> pasted = model.pasteSubtree( *root, model.writeSubtree( *wait ), constant::invalid_index::kInt32 );
                context.expect( pasted.has_value() && model.find( *root )->_listChild.back() == *pasted, "pasting a subtree did not append it under the parent" );
                const uint32 nodeCount = model.getNodeCount();
                context.expect( model.duplicateSubtree( *root ).has_value() == false && model.pasteSubtree( *wait, model.writeSubtree( *wait ), constant::invalid_index::kInt32 ).has_value() == false && model.getNodeCount() == nodeCount,
                                "duplicating the root or pasting under a leaf changed the tree" );
                return test::TestStep::Done;
            }
        };
    } // namespace

    SW_EDITOR_SELF_TEST( behaviorTree, panelDraws, &BehaviorTreeSelfTestsInternal::runPanelDraws )
    SW_EDITOR_SELF_TEST( behaviorTree, modelRoundTrips, &BehaviorTreeSelfTestsInternal::runModelRoundTrips )

    SW_TEST_FILE_END()
} // namespace sw::editor
