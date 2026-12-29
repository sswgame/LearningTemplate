// AudioGraphViewModelTest — 문서 편집 알림은 모델이 이름과 함께 낸다(감사 E-16): 연산 한 번 → 그리기 끝(publishEdit)에 알림 한 번, 이름은 모델이 정한다.
#include "pch.h"

#include "Core/Base/expected.h"

#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"
#include "Editor/Panels/Asset/Audio/Model/AudioGraphViewModel.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ValidationContextTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestAudioGraphViewModel )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct AudioGraphViewModelTestAccess @brief `AudioGraphViewModel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AudioGraphViewModelTestAccess
    {
        static constexpr const utf8* kAddNodeTo = "addNodeTo";
        static constexpr const utf8* kDuplicateNodesIn = "duplicateNodesIn";

        static constexpr const utf8* kFindNodeIndexByID = "findNodeIndexByID";
        static constexpr const utf8* kConnect = "connect";
        static constexpr const utf8* kLayoutIfUnplaced = "layoutIfUnplaced";

        static optional<uint32>      findNodeIndexByID( const AudioGraphViewModel& self, uint32 nodeID ) { return test::ReflectedMethod<optional<uint32>( uint32 )>::call( self, kFindNodeIndexByID, nodeID ); }
        static bool                  connect( AudioGraphDef& inoutDef, uint32 fromIndex, uint32 toIndex ) { return test::ReflectedMethod<bool( AudioGraphDef&, uint32, uint32 )>::callStatic<AudioGraphViewModel>( kConnect, inoutDef, fromIndex, toIndex ); }
        static bool                  addNode( AudioGraphDef& inoutDef, AudioGraphNodeType type, const float2& canvasPosition, uint32& outNodeIndex ) { return test::ReflectedMethod<bool( AudioGraphDef&, AudioGraphNodeType, const float2&, uint32& )>::callStatic<AudioGraphViewModel>( kAddNodeTo, inoutDef, type, canvasPosition, outNodeIndex ); }
        static vector<hashed_string> duplicateNodes( AudioGraphDef& inoutDef, const vector<hashed_string>& listName, const float2& offset ) { return test::ReflectedMethod<vector<hashed_string>( AudioGraphDef&, const vector<hashed_string>&, const float2& )>::callStatic<AudioGraphViewModel>( kDuplicateNodesIn, inoutDef, listName, offset ); }
        static bool                  layoutIfUnplaced( AudioGraphDef& inoutDef ) { return test::ReflectedMethod<bool( AudioGraphDef& )>::callStatic<AudioGraphViewModel>( kLayoutIfUnplaced, inoutDef ); }
    };
} // namespace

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
    model.setDocumentEditRecorder( recorder );
    model.publishEdit();
    SW_EXPECT_EQUAL( count, 0u );

    SW_REQUIRE_TRUE( model.addNode( AudioGraphNodeType::Sine, float2{ 0.0f, 0.0f } ) );
    model.publishEdit();
    SW_EXPECT_EQUAL( count, 1u );
    SW_EXPECT_TRUE( lastLabel == "Add Audio Graph Node" );
    model.publishEdit(); // 이미 넘겼다
    SW_EXPECT_EQUAL( count, 1u );
}

/**
 * @brief [AudioGraphViewModelTest] 복사 버퍼 글은 `,` · 줄바꿈이 든 노드 이름도 그대로 되읽고, 꼴이 틀린 글은 거절한다
 * @details 이름을 `,` 로 이으면 `Mix,Left` 가 `Mix` 와 `Left` 로 쪼개져 다른 노드를 붙였다.
 */
SW_TEST_CASE( AudioGraphViewModelTest, NodeNameClipboardRoundTripsAnyName )
{
    const vector<hashed_string> listName = { hashed_string( "Mix,Left" ), hashed_string( "Sine2" ), hashed_string( "Two\nLines" ) };
    vector<hashed_string>       listRead;
    SW_REQUIRE_TRUE( AudioGraphViewModel::readNodeNames( AudioGraphViewModel::writeNodeNames( listName ), listRead ) );
    SW_REQUIRE_EQUAL( listRead.size(), listName.size() );
    for ( size_t index = 0; index < listName.size(); ++index )
    {
        SW_EXPECT_TRUE( listRead[index] == listName[index] );
    }
    SW_EXPECT_FALSE( AudioGraphViewModel::readNodeNames( "Mix,Left", listRead ) );
    SW_EXPECT_TRUE( listRead.empty() );
    SW_EXPECT_FALSE( AudioGraphViewModel::readNodeNames( "9:short", listRead ) );
    SW_EXPECT_TRUE( AudioGraphViewModel::readNodeNames( "", listRead ) );
    SW_EXPECT_TRUE( listRead.empty() );
}

/** @brief [AudioGraphViewModelTest] 검사를 아직 통과하지 못하는 편집 중 상태(입력 없는 처리 노드 · 출력 없음)도 되돌리면 그 노드들이 돌아온다 — 검사에 져서 그래프가 비면 안 된다 */
SW_TEST_CASE( AudioGraphViewModelTest, RestoreKeepsUnfinishedGraph )
{
    AudioGraphViewModel model;
    SW_REQUIRE_TRUE( model.addNode( AudioGraphNodeType::Sine, float2{ 0.0f, 0.0f } ) );
    SW_REQUIRE_TRUE( model.addNode( AudioGraphNodeType::Gain, float2{ 200.0f, 0.0f } ) );
    const string unfinishedText = model.captureText();
    SW_REQUIRE_TRUE( model.addNode( AudioGraphNodeType::Sine, float2{ 0.0f, 100.0f } ) );

    SW_REQUIRE_TRUE( model.applyText(unfinishedText ) );
    SW_EXPECT_EQUAL( static_cast<size_t>( 2 ), model.getGraph()._listNode.size() );
}

/** @brief [AudioGraphViewModelTest] 앞 노드를 지우거나 이름을 바꾸거나 다른 순서로 되돌려도 남은 노드의 캔버스 id 는 그대로이고, 지운 id 는 다른 노드에 가지 않는다 */
SW_TEST_CASE( AudioGraphViewModelTest, NodeIDSurvivesRemovalRenameAndRestore )
{
    AudioGraphViewModel model;
    SW_REQUIRE_TRUE( model.addNode( AudioGraphNodeType::Sine, float2{ 0.0f, 0.0f } ) );
    SW_REQUIRE_TRUE( model.addNode( AudioGraphNodeType::Sine, float2{ 0.0f, 100.0f } ) );
    SW_REQUIRE_TRUE( model.addNode( AudioGraphNodeType::Gain, float2{ 200.0f, 0.0f } ) );
    SW_REQUIRE_TRUE( AudioGraphViewModelTestAccess::connect( model.editGraph(), 0, 2 ) );
    SW_REQUIRE_TRUE( AudioGraphViewModelTestAccess::connect( model.editGraph(), 1, 2 ) );
    model.editGraph()._output   = model.getGraph()._listNode[2]._name;
    model.editGraph()._duration = Duration::fromSeconds( 1 );
    const string firstText      = model.captureText();
    const uint32 firstID        = model.makeNodeID( 0 );
    const uint32 secondID       = model.makeNodeID( 1 );
    const uint32 gainID         = model.makeNodeID( 2 );

    vector<uint32> listLinkID;
    vector<uint32> listNodeID{ firstID };
    model.applyDeletions( listLinkID, listNodeID );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), model.getGraph()._listNode.size() );
    SW_EXPECT_EQUAL( secondID, model.makeNodeID( 0 ) );
    SW_EXPECT_EQUAL( gainID, model.makeNodeID( 1 ) );
    SW_EXPECT_FALSE( AudioGraphViewModelTestAccess::findNodeIndexByID( model, firstID ).has_value() );

    model.selectNodeByID( gainID );
    AudioGraphNodeDef* pGain = model.editSelectedNode();
    SW_REQUIRE_TRUE( pGain != nullptr );
    const hashed_string previousName = pGain->_name;
    pGain->_name                     = hashed_string( "Mixer" );
    model.followSelectedRename( previousName );
    SW_REQUIRE_TRUE( model.addNode( AudioGraphNodeType::Sine, float2{ 0.0f, 200.0f } ) );
    SW_EXPECT_EQUAL( gainID, model.makeNodeID( 1 ) );
    SW_EXPECT_TRUE( model.makeNodeID( 2 ) != firstID ); // 지운 id 를 새 노드에 다시 주면 캔버스가 지운 노드의 위치 · 고름을 붙인다

    SW_REQUIRE_TRUE( model.applyText(firstText ) ); // 되돌리기: 지운 노드가 앞 번호로 돌아와 남은 노드의 번호가 밀린다
    SW_REQUIRE_EQUAL( static_cast<size_t>( 3 ), model.getGraph()._listNode.size() );
    SW_EXPECT_EQUAL( secondID, model.makeNodeID( 1 ) );
    SW_EXPECT_EQUAL( static_cast<uint32>( 1 ), AudioGraphViewModelTestAccess::findNodeIndexByID( model, secondID ).value_or( 0 ) );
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
    SW_REQUIRE_TRUE( AudioGraphViewModelTestAccess::addNode( def, AudioGraphNodeType::Sine, float2{ 0.0f, 0.0f }, sineIndex ) );
    SW_REQUIRE_TRUE( AudioGraphViewModelTestAccess::addNode( def, AudioGraphNodeType::Sine, float2{ 0.0f, 100.0f }, secondSineIndex ) );
    SW_REQUIRE_TRUE( AudioGraphViewModelTestAccess::addNode( def, AudioGraphNodeType::Gain, float2{ 200.0f, 0.0f }, gainIndex ) );
    SW_REQUIRE_TRUE( AudioGraphViewModelTestAccess::connect( def, sineIndex, gainIndex ) );
    SW_REQUIRE_TRUE( AudioGraphViewModelTestAccess::connect( def, secondSineIndex, gainIndex ) );
    const hashed_string sineName = def._listNode[sineIndex]._name;
    const hashed_string gainName = def._listNode[gainIndex]._name;

    const vector<hashed_string> listNew = AudioGraphViewModelTestAccess::duplicateNodes( def, { sineName, gainName }, float2{ 40.0f, 40.0f } );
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
    SW_REQUIRE_TRUE( AudioGraphViewModelTestAccess::addNode( def, AudioGraphNodeType::Sine, float2{ 0.0f, 0.0f }, sineIndex ) );
    SW_REQUIRE_TRUE( AudioGraphViewModelTestAccess::addNode( def, AudioGraphNodeType::Gain, float2{ 0.0f, 0.0f }, gainIndex ) );
    SW_REQUIRE_TRUE( AudioGraphViewModelTestAccess::connect( def, sineIndex, gainIndex ) );

    SW_REQUIRE_TRUE( AudioGraphViewModelTestAccess::layoutIfUnplaced( def ) );
    SW_EXPECT_NEAR( 0.0f, def._listNode[sineIndex]._editorPosition._x, 1e-6f );
    SW_EXPECT_NEAR( 0.0f, def._listNode[sineIndex]._editorPosition._y, 1e-6f );
    SW_EXPECT_TRUE( def._listNode[gainIndex]._editorPosition._x > 0.0f );
    SW_EXPECT_FALSE( AudioGraphViewModelTestAccess::layoutIfUnplaced( def ) );
}

/** @brief [AudioGraphViewModelTest] 표식 열거자 `Count` 는 노드 종류가 아니다 — 종류 표를 넘어 읽기 전에 검사가 거절한다 */
SW_TEST_CASE( AudioGraphViewModelTest, CountIsNotANodeType )
{
    AudioGraphDef def;
    uint32        sineIndex = 0;
    SW_REQUIRE_TRUE( AudioGraphViewModelTestAccess::addNode( def, AudioGraphNodeType::Sine, float2{ 0.0f, 0.0f }, sineIndex ) );
    def._output   = def._listNode[sineIndex]._name;
    def._duration = Duration::fromSeconds( 1 );
    ValidationContext validContext;
    def.validate( validContext );
    SW_EXPECT_FALSE( validContext.hasError() );

    def._listNode[sineIndex]._type = AudioGraphNodeType::Count;
    ValidationContext context;
    def.validate( context );
    SW_EXPECT_EQUAL( 1u, ValidationContextTestAccess::countWithLogID( context, "AudioGraphDef.NodeUnknownType" ) );
}

SW_TEST_FILE_END()
