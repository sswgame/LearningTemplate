// AudioGraphViewModelTest — 문서 편집 알림은 모델이 이름과 함께 낸다(감사 E-16): 연산 한 번 → 그리기 끝(publishEdit)에 알림 한 번, 이름은 모델이 정한다.
#include "pch.h"

#include "Editor/Common/Workspace/Undo/DocumentEditRecorder.h"
#include "Editor/Panels/AudioGraph/Model/AudioGraphViewModel.h"

#include "Foundation/Reflection/ReflectionValidation.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;
using namespace sw::editor;

/** @brief [AudioGraphViewModelTest] 노드 넣기 한 번은 알림 한 번이고 이름은 "Add Audio Graph Node" 다. 고친 것이 없으면 알리지 않는다 */
SW_TEST_CASE( AudioGraphViewModelTest, AddNodeNotifiesOnceWithItsName )
{
    uint32                     count{ 0 };
    string                     lastLabel;
    const DocumentEditRecorder recorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, [&count, &lastLabel]( string_view label )
    {
        ++count;
        lastLabel = string{ label };
    } ) };
    AudioGraphViewModel        model;
    model.registerDocumentEditRecorder( recorder );
    model.publishEdit();
    SW_EXPECT_EQUAL( count, 0u );

    SW_REQUIRE_TRUE( model.addNode( AudioGraphNodeKind::Sine, float2{ 0.0f, 0.0f } ) );
    model.publishEdit();
    SW_EXPECT_EQUAL( count, 1u );
    SW_EXPECT_TRUE( lastLabel == "Add Audio Graph Node" );
    model.publishEdit(); // 이미 넘겼다
    SW_EXPECT_EQUAL( count, 1u );
}

/**
 * @brief [AudioGraphViewModelTest] 복제는 사본끼리의 입력만 새 이름으로 잇고, 바깥에서 오던 입력은 버린다
 */
SW_TEST_CASE( AudioGraphViewModelTest, DuplicateKeepsInnerInputsOnly )
{
    AudioGraphDef def;
    uint32        sineIndex       = 0;
    uint32        secondSineIndex = 0;
    uint32        gainIndex       = 0;
    SW_REQUIRE_TRUE( AudioGraphViewModel::addNode( def, AudioGraphNodeKind::Sine, float2{ 0.0f, 0.0f }, sineIndex ) );
    SW_REQUIRE_TRUE( AudioGraphViewModel::addNode( def, AudioGraphNodeKind::Sine, float2{ 0.0f, 100.0f }, secondSineIndex ) );
    SW_REQUIRE_TRUE( AudioGraphViewModel::addNode( def, AudioGraphNodeKind::Gain, float2{ 200.0f, 0.0f }, gainIndex ) );
    SW_REQUIRE_TRUE( AudioGraphViewModel::connect( def, sineIndex, gainIndex ) );
    SW_REQUIRE_TRUE( AudioGraphViewModel::connect( def, secondSineIndex, gainIndex ) );
    const hashed_string sineName = def._listNode[sineIndex]._name;
    const hashed_string gainName = def._listNode[gainIndex]._name;

    const vector<hashed_string> listNew = AudioGraphViewModel::duplicateNodes( def, { sineName, gainName }, float2{ 40.0f, 40.0f } );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), listNew.size() );
    SW_EXPECT_EQUAL( static_cast<size_t>( 5 ), def._listNode.size() );
    const optional<uint32> copyGain = def.findNodeIndex( listNew[1] );
    SW_REQUIRE_TRUE( copyGain.has_value() );
    const AudioGraphNodeDef& gainCopy = def._listNode[*copyGain];
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), gainCopy._listInput.size() ); // 둘째 Sine 은 복제하지 않았다 — 그 입력은 버린다
    SW_EXPECT_TRUE( gainCopy._listInput[0] == listNew[0] );
    SW_EXPECT_NEAR( 240.0f, gainCopy._editorPosition._x, 1e-4f );
    SW_EXPECT_EQUAL( static_cast<size_t>( 2 ), def._listNode[gainIndex]._listInput.size() ); // 원본은 그대로
}

/** @brief [AudioGraphViewModelTest] 처음 배치는 그래프만으로 정해진다 — 첫 노드는 원점 그대로이고, 한 번 놓은 그래프는 다시 놓지 않는다 */
SW_TEST_CASE( AudioGraphViewModelTest, LayoutKeepsTheFirstNodeAtTheOrigin )
{
    AudioGraphDef def;
    uint32        sineIndex = 0;
    uint32        gainIndex = 0;
    SW_REQUIRE_TRUE( AudioGraphViewModel::addNode( def, AudioGraphNodeKind::Sine, float2{ 0.0f, 0.0f }, sineIndex ) );
    SW_REQUIRE_TRUE( AudioGraphViewModel::addNode( def, AudioGraphNodeKind::Gain, float2{ 0.0f, 0.0f }, gainIndex ) );
    SW_REQUIRE_TRUE( AudioGraphViewModel::connect( def, sineIndex, gainIndex ) );

    SW_REQUIRE_TRUE( AudioGraphViewModel::layoutIfUnplaced( def ) );
    SW_EXPECT_NEAR( 0.0f, def._listNode[sineIndex]._editorPosition._x, 1e-6f );
    SW_EXPECT_NEAR( 0.0f, def._listNode[sineIndex]._editorPosition._y, 1e-6f );
    SW_EXPECT_TRUE( def._listNode[gainIndex]._editorPosition._x > 0.0f );
    SW_EXPECT_FALSE( AudioGraphViewModel::layoutIfUnplaced( def ) );
}

/** @brief [AudioGraphViewModelTest] 표식 열거자 `Count` 는 노드 종류가 아니다 — 종류 표를 넘어 읽기 전에 검사가 거절한다 */
SW_TEST_CASE( AudioGraphViewModelTest, CountIsNotANodeType )
{
    AudioGraphDef def;
    uint32        sineIndex = 0;
    SW_REQUIRE_TRUE( AudioGraphViewModel::addNode( def, AudioGraphNodeKind::Sine, float2{ 0.0f, 0.0f }, sineIndex ) );
    def._output          = def._listNode[sineIndex]._name;
    def._durationSeconds = Duration::fromSeconds( 1 );
    ValidationContext validContext;
    def.validate( validContext );
    SW_EXPECT_FALSE( validContext.hasError() );

    def._listNode[sineIndex]._type = AudioGraphNodeKind::Count;
    ValidationContext context;
    def.validate( context );
    SW_EXPECT_EQUAL( 1u, context.countWithLogID( "AudioGraphDef.NodeUnknownType" ) );
}
