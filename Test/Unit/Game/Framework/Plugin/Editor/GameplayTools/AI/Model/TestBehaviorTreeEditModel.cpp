// BehaviorTreeEditModelTest — 행동 트리 편집 모델의 변형 저장: 부모(`_base`)를 가리키던 트리는 부모와의 차이로 쓰고 다시 읽으면 같은 트리다(nogpu).
#include "pch.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처가 엔진 서비스(`AssetPaths`)를 직접 쓴다

#include "Core/File/FileUtil.h"

#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/AI/Model/BehaviorTreeEditModel.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"

SW_TEST_FILE_BEGIN( TestBehaviorTreeEditModel )

using namespace sw;
using namespace sw::editor;

/**
 * @brief [BehaviorTreeEditModelTest] 변형 저장 — 고친 노드만 `id` 로 적고 물려받은 가지는 적지 않는다. 저장 글을 다시 읽으면 같은 트리이고 부모도 그대로다
 */
SW_TEST_CASE( BehaviorTreeEditModelTest, VariantSavesOnlyItsDifference )
{
    sw::test::TestRunner::declareTestFlags( { "rested", "x" } ); // `flag.set` 잎이 쓰는 플래그
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "base.bt.xml" ), R"XML(<BehaviorTree>
  <Selector id="root" name="Root">
    <Sequence id="idle">
      <Condition id="calm" test="!flag(alarm)"/>
      <Action id="rest" task="flag.set" flag="rested"/>
    </Sequence>
  </Selector>
</BehaviorTree>)XML" )
                         .has_value() );
    const string baseID = test::ScopedScratchDomain::makeID( "base.bt.xml" ).str();

    BehaviorTreeEditModel                    model;
    StringBuilder<constant::buffer::kMax512> treeText;
    treeText.appendFormat( "<BehaviorTree _base=\"%#\"><Selector id=\"root\" name=\"Guard\"/></BehaviorTree>", baseID );
    const expected<void> parsed = model.parse( treeText.view() );
    SW_REQUIRE_TRUE_MSG( parsed.has_value(), parsed.has_value() ? "" : parsed.error().messageText() );
    SW_EXPECT_EQUAL( baseID, model.getBaseID() );

    const expected<string> saved = model.makeSaveText();
    SW_REQUIRE_TRUE_MSG( saved.has_value(), saved.has_value() ? "" : saved.error().messageText() );
    SW_EXPECT_TRUE( saved->find( baseID ) != string::npos );
    SW_EXPECT_TRUE( saved->find( "Guard" ) != string::npos );
    SW_EXPECT_TRUE( saved->find( "rested" ) == string::npos ); // 물려받은 가지는 적지 않는다

    BehaviorTreeEditModel reread;
    const expected<void>  rereadResult = reread.parse( *saved );
    SW_REQUIRE_TRUE_MSG( rereadResult.has_value(), rereadResult.has_value() ? "" : rereadResult.error().messageText() );
    SW_EXPECT_EQUAL( model.write(), reread.write() );
    SW_EXPECT_EQUAL( baseID, reread.getBaseID() );

    BehaviorTreeEditModel plain; // 부모 없는 트리는 펼친 글 그대로다
    SW_REQUIRE_TRUE( plain.parse( "<BehaviorTree><Action id=\"a\" task=\"flag.set\" flag=\"x\"/></BehaviorTree>" ).has_value() );
    const expected<string> plainSaved = plain.makeSaveText();
    SW_REQUIRE_TRUE( plainSaved.has_value() );
    SW_EXPECT_EQUAL( plain.write(), *plainSaved );
}

/** @brief [BehaviorTreeEditModelTest] 편집 연산 한 번은 알림 한 번이고 되돌리기 이름은 모델이 정한다. 트리를 다시 읽어도(parse) 알림 창구는 그대로다(감사 E-16) */
SW_TEST_CASE( BehaviorTreeEditModelTest, EditNotifiesOnceAndParseKeepsTheRecorder )
{
    uint32                     count{ 0 };
    string                     lastLabel;
    const DocumentEditRecorder recorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, [&count, &lastLabel]( string_view label )
    {
        ++count;
        lastLabel = string{ label };
    } ) };
    BehaviorTreeEditModel      model;
    model.setDocumentEditRecorder( recorder );
    const expected<uint32> root = model.addNode( BehaviorTreeEditModel::kNoNode, BehaviorNodeType::Selector );
    SW_REQUIRE_TRUE( root.has_value() );
    SW_EXPECT_EQUAL( count, 1u );
    SW_EXPECT_TRUE( lastLabel == "Add Behavior Node" );

    SW_REQUIRE_TRUE( model.parse( model.write() ).has_value() ); // 읽기는 편집이 아니다
    SW_EXPECT_EQUAL( count, 1u );
    SW_EXPECT_TRUE( model.setNodeName( model.getRootID(), "Renamed" ) );
    SW_EXPECT_EQUAL( count, 2u );
    SW_EXPECT_TRUE( lastLabel == "Edit Behavior Node" );

    // 여럿을 지워도 알림은 한 번이다. 부모와 함께 지워진 자식 번호는 건너뛰고, 지운 것이 없으면 알리지 않는다
    const expected<uint32> group = model.addNode( model.getRootID(), BehaviorNodeType::Selector );
    SW_REQUIRE_TRUE( group.has_value() );
    const expected<uint32> leaf = model.addNode( *group, BehaviorNodeType::Wait );
    const expected<uint32> last = model.addNode( model.getRootID(), BehaviorNodeType::Wait );
    SW_REQUIRE_TRUE( leaf.has_value() && last.has_value() );
    SW_EXPECT_EQUAL( count, 5u );
    SW_EXPECT_TRUE( model.removeNodes( { *group, *leaf, *last } ) );
    SW_EXPECT_EQUAL( count, 6u );
    SW_EXPECT_EQUAL( 1u, model.getNodeCount() );
    SW_EXPECT_FALSE( model.removeNodes( { *leaf } ) );
    SW_EXPECT_EQUAL( count, 6u );
}

/** @brief [BehaviorTreeEditModelTest] 동작만 고르고 필수 칸을 비운 노드도 되돌리기와 복제가 받는다. 바깥 글로 읽을 때는 그대로 거절한다 */
SW_TEST_CASE( BehaviorTreeEditModelTest, UndoTextRestoresAnUnfinishedNode )
{
    SW_EXPECT_LOG( "XMLFields.RequiredFieldMissing" );
    const DocumentEditRecorder recorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view /*label*/ ) {} ) };
    BehaviorTreeEditModel      model;
    model.setDocumentEditRecorder( recorder );
    const expected<uint32> root = model.addNode( BehaviorTreeEditModel::kNoNode, BehaviorNodeType::Selector );
    SW_REQUIRE_TRUE( root.has_value() );
    const expected<uint32> action = model.addNode( *root, BehaviorNodeType::Action );
    SW_REQUIRE_TRUE( action.has_value() );
    SW_REQUIRE_TRUE( model.selectNodeTask( *action, "blackboard.set" ) ); // 필수 칸 `_key` 가 비었다
    const string unfinished = model.write();
    SW_REQUIRE_TRUE( model.duplicateSubtree( *action ).has_value() );
    SW_EXPECT_EQUAL( 3u, model.getNodeCount() );

    SW_REQUIRE_TRUE( model.applyText( unfinished ) );
    SW_EXPECT_EQUAL( 2u, model.getNodeCount() );
    SW_EXPECT_EQUAL( unfinished, model.write() );

    BehaviorTreeEditModel outside;
    SW_EXPECT_FALSE( outside.parse( unfinished ).has_value() );
}

/** @brief [BehaviorTreeEditModelTest] 더한 노드는 고른 노드이고 같은 프레임의 캔버스 고름(옛 노드)이 그것을 덮지 않는다. 배치는 부모가 첫 자식과 끝 자식의 가운데이고, 잎에는 나가는 핀이 없다 */
SW_TEST_CASE( BehaviorTreeEditModelTest, CanvasStateFollowsTheTree )
{
    const DocumentEditRecorder recorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view /*label*/ ) {} ) };
    BehaviorTreeEditModel      model;
    model.setDocumentEditRecorder( recorder );
    model.addNodeToSelection( BehaviorNodeType::Selector ); // 빈 트리면 루트다
    const uint32 root = model.getRootID();
    SW_REQUIRE_TRUE( root != BehaviorTreeEditModel::kNoNode );
    const expected<uint32> first = model.addNode( root, BehaviorNodeType::Wait );
    const expected<uint32> last  = model.addNode( root, BehaviorNodeType::Wait );
    SW_REQUIRE_TRUE( first.has_value() && last.has_value() );
    SW_EXPECT_EQUAL( *last, model.getSelectedID() );
    model.followCanvasSelection( root ); // 캔버스는 아직 새 노드를 모른다
    SW_EXPECT_EQUAL( *last, model.getSelectedID() );
    model.beginCanvasFrame();
    model.followCanvasSelection( root );
    SW_EXPECT_EQUAL( root, model.getSelectedID() );
    model.followCanvasSelection( BehaviorTreeEditModel::kNoNode ); // 배경을 눌렀다
    SW_EXPECT_EQUAL( BehaviorTreeEditModel::kNoNode, model.getSelectedID() );

    float2 rootPosition{};
    float2 firstPosition{};
    float2 lastPosition{};
    for ( const EditorGraphNodePlacement& placement : model.computeLayout() )
    {
        if ( placement._nodeID == root )
            rootPosition = placement._position;
        else if ( placement._nodeID == *first )
            firstPosition = placement._position;
        else if ( placement._nodeID == *last )
            lastPosition = placement._position;
    }
    SW_EXPECT_TRUE( rootPosition._x < firstPosition._x );
    SW_EXPECT_TRUE( firstPosition._y < lastPosition._y );
    SW_EXPECT_EQUAL( ( firstPosition._y + lastPosition._y ) * 0.5f, rootPosition._y );

    SW_EXPECT_TRUE( model.findPin( BehaviorTreeEditModel::makeOutputPinID( root ) ).has_value() );
    SW_EXPECT_TRUE( model.findPin( BehaviorTreeEditModel::makeInputPinID( *first ) ).has_value() );
    SW_EXPECT_FALSE( model.findPin( BehaviorTreeEditModel::makeOutputPinID( *first ) ).has_value() );
}

SW_TEST_FILE_END()
