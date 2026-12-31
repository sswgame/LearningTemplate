// AnimationGraphEditModelTest — 애니메이션 그래프 편집 명령은 문서 편집 알림 창구(`DocumentEditRecorder`)로 알리고 되돌리기 이름을 정한다(감사 E-16).
#include "pch.h"

#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"
#include "Editor/Panels/Asset/Animation/Model/AnimationGraphEditModel.h"

#include "Engine/Animation/Graph/AnimationGraphAsset.h"
#include "Engine/Animation/Skeletal/IAnimationPoseNode.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestAnimationGraphEditModel )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct AnimationGraphEditModelTestAccess @brief `AnimationGraphEditModel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AnimationGraphEditModelTestAccess
    {
        static constexpr const utf8* kCountParameterUses = "countParameterUses";

        static uint32 countParameterUses( const AnimationGraphAsset& graph, const hashed_string& name ) { return test::ReflectedMethod<uint32( const AnimationGraphAsset&, const hashed_string& )>::callStatic<AnimationGraphEditModel>( kCountParameterUses, graph, name ); }
    };
} // namespace

/** @brief [AnimationGraphEditModelTest] 상태 이름 바꾸기 한 번은 알림 한 번("Rename Animation State")이고 이름이 바뀐다. 진입 노드였으면 `entry` 도 따라간다 */
SW_TEST_CASE( AnimationGraphEditModelTest, RenameStateNotifiesOnceWithItsName )
{
    uint32                     count{ 0 };
    string                     lastLabel;
    const DocumentEditRecorder recorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, [&count, &lastLabel]( string_view label )
    {
        ++count;
        lastLabel = string{ label };
    } ) };
    AnimationGraphAsset graph;
    graph._listNode.emplace_back()._name = "Idle";
    graph._listNode.back()._id           = 1;
    graph._entryNode                     = "Idle";
    SW_EXPECT_TRUE( AnimationGraphEditModel::renameState( graph, graph._listNode[0]._name, recorder, "Run" ) );
    SW_EXPECT_EQUAL( count, 1u );
    SW_EXPECT_TRUE( lastLabel == "Rename Animation State" );
    SW_EXPECT_TRUE( graph._listNode[0]._name == "Run" );
    SW_EXPECT_TRUE( graph._entryNode == "Run" );
}

/**
 * @brief [AnimationGraphEditModelTest] 다른 상태가 쓰는 이름으로는 바꾸지 않는다 — 알림 없이 false 이고 이름 · 진입이 그대로다
 * @details 겹친 이름은 `findNodeByName` 이 첫 상태만 찾아, 진입이던 상태 이름을 겹치게 바꾸면 진입이 다른 상태로 간다.
 */
SW_TEST_CASE( AnimationGraphEditModelTest, RenameStateRejectsATakenName )
{
    uint32                     count{ 0 };
    const DocumentEditRecorder recorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, [&count]( string_view /*label*/ )
    { ++count; } ) };
    AnimationGraphAsset graph;
    graph._listNode.emplace_back()._name = "Idle";
    graph._listNode.back()._id           = 1;
    graph._listNode.emplace_back()._name = "Run";
    graph._listNode.back()._id           = 2;
    graph._entryNode                     = "Run";
    SW_EXPECT_FALSE( AnimationGraphEditModel::renameState( graph, graph._listNode[1]._name, recorder, "Idle" ) );
    SW_EXPECT_FALSE( AnimationGraphEditModel::renameState( graph, graph._listNode[1]._name, recorder, "" ) );
    SW_EXPECT_EQUAL( count, 0u );
    SW_EXPECT_TRUE( graph._listNode[1]._name == "Run" );
    SW_EXPECT_TRUE( graph._entryNode == "Run" );
}

/**
 * @brief [AnimationGraphEditModelTest] 더하기 · 붙여 넣기가 들인 같은 이름의 상태는 번호를 받고, 먼저 있던 상태가 이름을 지킨다
 */
SW_TEST_CASE( AnimationGraphEditModelTest, FitStateNamesNumbersRepeatedNames )
{
    AnimationGraphAsset graph;
    graph._listNode.emplace_back()._name = "Idle";
    graph._listNode.emplace_back()._name = "Idle";
    graph._listNode.emplace_back()._name = "Idle2";
    graph._listNode.emplace_back()._name = "Idle";
    AnimationGraphEditModel::fitStateNames( graph );
    SW_EXPECT_TRUE( graph._listNode[0]._name == "Idle" );
    SW_EXPECT_TRUE( graph._listNode[1]._name == "Idle3" );
    SW_EXPECT_TRUE( graph._listNode[2]._name == "Idle2" );
    SW_EXPECT_TRUE( graph._listNode[3]._name == "Idle4" );
}

/**
 * @brief [AnimationGraphEditModelTest] 노드를 더하거나 뺀 뒤 진입 노드는 있는 노드를 가리킨다 — 빈 그래프의 첫 노드, 지운 진입 대신 첫 노드, 노드가 없으면 빈 값
 * @details 변이: 지운 진입을 그대로 두면 저장 · 되돌리기 글이 `AnimationGraphAsset.EntryUnknown` 으로 읽히지 않는다.
 */
SW_TEST_CASE( AnimationGraphEditModelTest, FitEntryNodeKeepsEntryOnAnExistingNode )
{
    AnimationGraphAsset graph;
    graph._listNode.emplace_back()._name = "Idle";
    graph._listNode.back()._id           = 1;
    AnimationGraphEditModel::fitEntryNode( graph );
    SW_EXPECT_TRUE( graph._entryNode == "Idle" );

    graph._listNode.emplace_back()._name = "Walk";
    graph._listNode.back()._id           = 2;
    AnimationGraphEditModel::fitEntryNode( graph );
    SW_EXPECT_TRUE( graph._entryNode == "Idle" ); // 있는 진입은 그대로

    graph._listNode.erase( graph._listNode.begin() );
    AnimationGraphEditModel::fitEntryNode( graph );
    SW_EXPECT_TRUE( graph._entryNode == "Walk" );
    AnimationGraphAsset reread;
    SW_EXPECT_TRUE( reread.loadFromDetachedText( graph.toXML() ) );

    graph._listNode.clear();
    AnimationGraphEditModel::fitEntryNode( graph );
    SW_EXPECT_TRUE( graph._entryNode.empty() );
}

/**
 * @brief [AnimationGraphEditModelTest] 진입 노드 정하기는 있는 다른 상태일 때만 바꾸고 알림 한 번("Set Entry Animation State")이다. 저장한 글이 그 진입으로 다시 읽힌다
 * @details 변이: 없는 이름을 거르지 않으면 셋째 단언이 지고, 저장 글이 `AnimationGraphAsset.EntryUnknown` 이 된다.
 */
SW_TEST_CASE( AnimationGraphEditModelTest, SetEntryNodeAcceptsOnlyAnotherExistingState )
{
    uint32                     count{ 0 };
    string                     lastLabel;
    const DocumentEditRecorder recorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, [&count, &lastLabel]( string_view label )
    {
        ++count;
        lastLabel = string{ label };
    } ) };
    AnimationGraphAsset graph;
    graph._listNode.emplace_back()._name = "Idle";
    graph._listNode.back()._id           = 1;
    graph._listNode.emplace_back()._name = "Walk";
    graph._listNode.back()._id           = 2;
    graph._entryNode                     = "Idle";

    SW_EXPECT_TRUE( AnimationGraphEditModel::setEntryNode( graph, recorder, "Walk" ) );
    SW_EXPECT_TRUE( graph._entryNode == "Walk" );
    SW_EXPECT_FALSE( AnimationGraphEditModel::setEntryNode( graph, recorder, "Run" ) ); // 없는 상태
    SW_EXPECT_FALSE( AnimationGraphEditModel::setEntryNode( graph, recorder, "Walk" ) ); // 이미 진입
    SW_EXPECT_EQUAL( count, 1u );
    SW_EXPECT_TRUE( lastLabel == "Set Entry Animation State" );

    AnimationGraphAsset reread;
    SW_REQUIRE_TRUE( reread.loadFromDetachedText( graph.toXML() ) );
    SW_EXPECT_TRUE( reread.findEntryNode() != nullptr && reread.findEntryNode()->_name == "Walk" );
}

/**
 * @brief [AnimationGraphEditModelTest] 등록된 포즈 노드 종류마다 "노드 더하기" 한 상태는 그 종류의 계약을 지키고 같은 글로 다시 읽힌다 — 저장 · 되돌리기 글이 읽히지 않는 노드를 만들지 않는다
 */
SW_TEST_CASE( AnimationGraphEditModelTest, AddedPoseNodesSatisfyTheirContract )
{
    AnimationGraphEditModel     typeModel;
    vector<EditorGraphNodeType> listType;
    typeModel.collectNodeTypes( listType );
    SW_REQUIRE_TRUE( listType.size() > 1u ); // 클립 상태 뒤에 등록된 포즈 노드 종류가 있다
    for ( const EditorGraphNodeType& type : listType )
    {
        if ( type._typeID == AnimationGraphEditModel::kClipStateTypeID )
            continue;
        AnimationGraphEditModel model;
        vector<EditorGraphNodeType> listModelType;
        model.collectNodeTypes( listModelType ); // `addNode` 는 이 모델이 모은 번호를 읽는다
        SW_REQUIRE_TRUE( model.addNode( type._typeID, {} ) );
        SW_REQUIRE_EQUAL( size_t{ 1 }, model.getGraph()._listNode.size() );
        const AnimationGraphPoseNodeDef&   def   = model.getGraph()._listNode.back()._poseNode;
        const AnimationPoseNodeType* const pType = AnimationGraphEditModel::findPoseNodeType( def._type );
        SW_REQUIRE_NOT_NULL( pType );
        SW_EXPECT_TRUE( pType->isSatisfiedBy( def, def._type.view() ) );
        AnimationGraphAsset reread;
        SW_EXPECT_TRUE( reread.loadFromDetachedText( model.getGraph().toXML() ) );
    }
}

/**
 * @brief [AnimationGraphEditModelTest] 파라미터 목록 편집은 저장한 글이 선언 대조를 지나는 그래프만 남긴다
 * @details 이름을 바꾸면 쓰는 칸(전이 조건 · 레이어 가중치)도 따라가고, 쓰는 칸이 있는 파라미터는 지우거나 받지 않는 종류로 바꾸지 못한다.
 *          비교를 트리거로 바꾸면 칸이 트리거 선언을 가리키게 맞춰진다(없으면 새로 선언한다).
 */
SW_TEST_CASE( AnimationGraphEditModelTest, ParameterEditsKeepUsesDeclared )
{
    uint32                     count{ 0 };
    string                     lastLabel;
    const DocumentEditRecorder recorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, [&count, &lastLabel]( string_view label )
    {
        ++count;
        lastLabel = string{ label };
    } ) };
    AnimationGraphAsset graph;
    graph._listParameter.push_back( AnimationParameterEntry{ hashed_string( "Speed" ), 0.0f, AnimationParameterType::Float } );
    AnimationStateTransition link{};
    link._id        = 1;
    link._condition = AnimationConditionType::Compare;
    link._compare   = CompareOp::Greater;
    link._parameter = hashed_string( "Speed" );
    graph._listLink.push_back( link );
    AnimationGraphLayerDef layer{};
    layer._name            = hashed_string( "Aim" );
    layer._clipName        = hashed_string( "Aim" );
    layer._weightParameter = hashed_string( "Speed" );
    graph._listLayer.push_back( layer );
    SW_EXPECT_EQUAL( AnimationGraphEditModelTestAccess::countParameterUses( graph, hashed_string( "Speed" ) ), 2u );
    unordered_map<hashed_string, uint32> mapUseCount;
    AnimationGraphEditModel::collectParameterUseCounts( graph, mapUseCount );
    SW_EXPECT_EQUAL( mapUseCount[hashed_string( "Speed" )], 2u ); // 한 번 훑은 개수가 `countParameterUses` 와 같다

    AnimationGraphEditModel::renameParameter( graph, recorder, hashed_string( "Speed" ), hashed_string( "Pace" ) );
    SW_EXPECT_TRUE( lastLabel == "Rename Animation Parameter" );
    SW_EXPECT_TRUE( graph._listLink[0]._parameter == hashed_string( "Pace" ) );
    SW_EXPECT_TRUE( graph._listLayer[0]._weightParameter == hashed_string( "Pace" ) );
    SW_EXPECT_EQUAL( AnimationGraphEditModel::countUndeclaredParameterUses( graph ), 0u );

    // 쓰는 칸이 있으면 지우기 · 받지 않는 종류로 바꾸기는 알림 없이 그대로다.
    // 쓰는 칸이 있어 지우기 · 종류 바꾸기를 거절한 알림이 이 테스트가 보려는 대상이다
    SW_EXPECT_LOG( "AnimationGraphParameters.RemoveRefusedByUses" );
    SW_EXPECT_LOG( "AnimationGraphParameters.TypeRefusedByUses" );
    const uint32 countBeforeRefused = count;
    AnimationGraphEditModel::removeParameter( graph, recorder, hashed_string( "Pace" ) );
    AnimationGraphEditModel::setParameterType( graph, recorder, hashed_string( "Pace" ), AnimationParameterType::Trigger );
    SW_EXPECT_EQUAL( count, countBeforeRefused );
    SW_EXPECT_EQUAL( graph._listParameter.size(), static_cast<size_t>( 1 ) );
    SW_EXPECT_TRUE( graph.findParameter( hashed_string( "Pace" ) )->_type == AnimationParameterType::Float );

    // 비교를 트리거로 바꾸면 트리거 선언이 없어 새로 선언하고, 칸이 그 이름을 가리킨다.
    graph._listLink[0]._condition = AnimationConditionType::Trigger;
    AnimationGraphEditModel::fitParameter( graph, graph._listLink[0]._parameter, AnimationParameterType::Trigger, AnimationParameterType::Trigger );
    SW_EXPECT_TRUE( graph._listLink[0]._parameter == hashed_string( "NewTrigger" ) );
    SW_EXPECT_EQUAL( AnimationGraphEditModel::countUndeclaredParameterUses( graph ), 0u );

    // 더한 이름은 겹치지 않고, 쓰지 않는 파라미터는 지워진다.
    AnimationGraphEditModel::addParameter( graph, recorder, AnimationParameterType::Trigger );
    SW_EXPECT_TRUE( graph.findParameter( hashed_string( "NewTrigger2" ) ) != nullptr );
    AnimationGraphEditModel::removeParameter( graph, recorder, hashed_string( "NewTrigger2" ) );
    SW_EXPECT_TRUE( lastLabel == "Remove Animation Parameter" );
    SW_EXPECT_TRUE( graph.findParameter( hashed_string( "NewTrigger2" ) ) == nullptr );
}

// 새 문서는 실제 클립 이름을 지어내지 않고 상태 하나로 시작한다. 이미 노드가 있는 문서는 건드리지 않는다.
SW_TEST_CASE( AnimationGraphEditModelTest, DefaultStateIsTheEntryOfAnEmptyGraph )
{
    AnimationGraphAsset graph;
    AnimationGraphEditModel::ensureDefaultState( graph );
    SW_REQUIRE_EQUAL( size_t{ 1 }, graph._listNode.size() );
    SW_EXPECT_TRUE( graph.findEntryNode() == &graph._listNode[0] );
    graph._listNode[0]._name = "Run";
    graph._entryNode         = "Run";
    AnimationGraphEditModel::ensureDefaultState( graph );
    SW_REQUIRE_EQUAL( size_t{ 1 }, graph._listNode.size() );
    SW_EXPECT_TRUE( graph._listNode[0]._name == "Run" );
}

SW_TEST_FILE_END()
