#include "pch.h"

#include "Core/String/StringUtil.h"

#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"
#include "Editor/Panels/Asset/Dialogue/Model/DialogueGraphEditModel.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Base/Workspace/EditorTestWorkspace.h"

SW_TEST_FILE_BEGIN( TestDialogueGraphEditModel )

using namespace sw;
using namespace sw::editor;

SW_TEST_CASE( DialogueGraphEditModelTest, DefaultGraphLinksChoicesToTheirTargets )
{
    DialogueGraphAsset graph;
    DialogueGraphEditModel::makeDefaultGraph( graph );
    SW_EXPECT_EQUAL( 5u, static_cast<uint32>( graph._listNode.size() ) );
    SW_EXPECT_EQUAL( 5u, static_cast<uint32>( graph._listLink.size() ) );
    SW_EXPECT_EQUAL( DialogueGraphAsset::encodeChoicePin( 3, 1 ), graph._listLink[3]._fromPin );
    // 본문은 노드 더하기와 같은 종류 표의 값이다. 새 그래프만의 사건 이름을 지어내지 않는다.
    for ( const DialogueAssetNode& node : graph._listNode )
    {
        const DialogueAssetNode made = DialogueGraphEditModel::makeNode( node._type, node._id );
        SW_EXPECT_TRUE( node._text == made._text );
        SW_EXPECT_TRUE( node._actionCommand == made._actionCommand );
        SW_EXPECT_TRUE( node._listChoice == made._listChoice );
    }
}

/**
 * @brief [DialogueGraphEditModelTest] 새 노드의 기본 본문이 그 종류가 편집하는 칸에 들어가는지 검증
 * @details Branch 의 기본 조건식 · Action 의 기본 명령이 `_text` 에 들어가면 러너는 빈 조건(참) · 빈 명령을 본다.
 */
SW_TEST_CASE( DialogueGraphEditModelTest, MakeNodeFillsTheBodyField )
{
    const DialogueAssetNode branchNode = DialogueGraphEditModel::makeNode( DialogueAssetNodeType::Branch, 7 );
    SW_EXPECT_EQUAL( 7, branchNode._id );
    SW_EXPECT_FALSE( branchNode._condition.empty() );
    SW_EXPECT_TRUE( branchNode._text.empty() );

    const DialogueAssetNode actionNode = DialogueGraphEditModel::makeNode( DialogueAssetNodeType::Action, 8 );
    SW_EXPECT_FALSE( actionNode._actionCommand.empty() );
    SW_EXPECT_TRUE( actionNode._text.empty() );

    const DialogueAssetNode choiceNode = DialogueGraphEditModel::makeNode( DialogueAssetNodeType::Choice, 9 );
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( choiceNode._listChoice.size() ) );
    SW_EXPECT_EQUAL( "Option 1", choiceNode._listChoice[0] );

    const DialogueAssetNode dialogueNode = DialogueGraphEditModel::makeNode( DialogueAssetNodeType::Dialogue, 10 );
    SW_EXPECT_EQUAL( kDialogueNoSpeaker, dialogueNode._speaker ); // 화자는 그래프의 목록에서 고른다(에디터가 첫 화자를 넣는다)
    SW_EXPECT_FALSE( dialogueNode._text.empty() );
}

// 화자는 id 로 더하고 지운다 — 지운 화자를 쓰던 줄은 화자 없음이 되어 그래프가 다시 읽힌다(없는 id 를 가리킨 채 남지 않는다).
SW_TEST_CASE( DialogueGraphEditModelTest, SpeakersAreAddedAndRemovedByID )
{
    DialogueGraphAsset graph;
    DialogueGraphEditModel::makeDefaultGraph( graph );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( graph._listSpeaker.size() ) );
    SW_EXPECT_EQUAL( 1u, graph._listNode[1]._speaker );
    const uint32 guardID = DialogueGraphEditModel::addSpeaker( graph, test::EditorTestWorkspace::getIgnoredRecorder(), "Guard" );
    SW_EXPECT_EQUAL( 2u, guardID );
    graph._listNode.push_back( DialogueGraphEditModel::makeNewNode( graph, DialogueAssetNodeType::Dialogue, 6 ) );
    SW_EXPECT_EQUAL( 1u, graph._listNode.back()._speaker ); // 새 줄은 목록의 첫 화자

    DialogueGraphEditModel::removeSpeaker( graph, test::EditorTestWorkspace::getIgnoredRecorder(), 1 );
    SW_EXPECT_EQUAL( kDialogueNoSpeaker, graph._listNode[1]._speaker );
    SW_EXPECT_EQUAL( kDialogueNoSpeaker, graph._listNode.back()._speaker );
    DialogueGraphAsset reread;
    SW_EXPECT_TRUE( reread.loadFromDetachedText( graph.toXML() ) );
    SW_EXPECT_EQUAL( string( "Guard" ), reread.getSpeakerName( guardID ) );
}

// 지운 선택지의 링크는 사라지고, 뒤 선택지의 링크는 같은 선택지를 계속 가리킨다.
SW_TEST_CASE( DialogueGraphEditModelTest, RemovingAChoiceKeepsTheOtherChoicesLinked )
{
    DialogueGraphAsset graph;
    DialogueGraphEditModel::makeDefaultGraph( graph );
    DialogueAssetNode& choiceNode = graph._listNode[2];
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( choiceNode._listChoice.size() ) );
    choiceNode._listChoice[1] = "Stays";
    DialogueGraphEditModel::removeChoice( graph, test::EditorTestWorkspace::getIgnoredRecorder(), choiceNode, 0 );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( choiceNode._listChoice.size() ) );
    SW_EXPECT_TRUE( choiceNode._listChoice[0] == "Stays" );
    SW_EXPECT_EQUAL( 4u, static_cast<uint32>( graph._listLink.size() ) );
    const uint32 firstPin = DialogueGraphAsset::encodeChoicePin( 3, 0 );
    uint32       count    = 0;
    for ( const DialogueAssetLink& link : graph._listLink )
    {
        SW_EXPECT_FALSE( link._fromPin == DialogueGraphAsset::encodeChoicePin( 3, 1 ) );
        if ( link._fromPin == firstPin )
        {
            ++count;
            SW_EXPECT_EQUAL( DialogueGraphAsset::encodePin( 4, DialogueGraphAsset::kPinOffsetIn ), link._toPin );
        }
    }
    SW_EXPECT_EQUAL( 1u, count );
}

// 이미 링크가 나간 출력 핀에서 다시 이으면 링크를 더하지 않고 옮긴다 — 출력 핀 하나에 링크 둘이면 다음 읽기가 그래프를 거절했다(`Dialogue.LinkDangling`).
SW_TEST_CASE( DialogueGraphEditModelTest, RelinkingAnOutputPinMovesItsLink )
{
    uint32                     count{ 0 };
    const DocumentEditRecorder recorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, [&count]( string_view /*label*/ )
    { ++count; } ) };
    DialogueGraphAsset         graph;
    DialogueGraphEditModel::makeDefaultGraph( graph );
    const size_t linkCount = graph._listLink.size();
    const uint32 fromPin   = graph._listLink[0]._fromPin;
    const uint32 nodeFour  = DialogueGraphAsset::encodePin( 4, DialogueGraphAsset::kPinOffsetIn );
    const uint32 newTarget = graph._listLink[0]._toPin == nodeFour ? DialogueGraphAsset::encodePin( 5, DialogueGraphAsset::kPinOffsetIn ) : nodeFour;

    DialogueGraphEditModel::linkPins( graph, recorder, 99, fromPin, newTarget );
    SW_EXPECT_EQUAL( linkCount, graph._listLink.size() );
    SW_EXPECT_EQUAL( newTarget, graph._listLink[0]._toPin );
    SW_EXPECT_EQUAL( 1u, count );
    DialogueGraphEditModel::linkPins( graph, recorder, 100, fromPin, newTarget ); // 같은 링크다
    SW_EXPECT_EQUAL( 1u, count );
    uint32 fromCount = 0;
    for ( const DialogueAssetLink& link : graph._listLink )
    {
        fromCount += link._fromPin == fromPin ? 1u : 0u;
    }
    SW_EXPECT_EQUAL( 1u, fromCount );
}

// 긴 본문 미리보기는 글자 경계에서 자른다 — 바이트 37 에서 자르면 세 바이트 한글이 한가운데서 끊겼다.
SW_TEST_CASE( DialogueGraphEditModelTest, BodyPreviewCutsOnACharacterBoundary )
{
    const string_view shortText = "short line";
    SW_EXPECT_EQUAL( shortText.size(), DialogueGraphEditModel::computeBodyPreviewLength( shortText ) );

    const string_view korean = "가나다라마바사아자차카타파하가나다라마바"; // 20 글자 · 60 바이트
    const size_t      length = DialogueGraphEditModel::computeBodyPreviewLength( korean );
    SW_EXPECT_TRUE( length < korean.size() );
    SW_EXPECT_TRUE( length <= DialogueGraphEditModel::kBodyPreviewCutBytes );
    SW_EXPECT_EQUAL( size_t{ 0 }, length % 3 );
    SW_EXPECT_TRUE( StringUtil::isValidUTF8( korean.substr( 0, length ) ) );
}

SW_TEST_CASE( DialogueGraphEditModelTest, RemovingOutOfRangeChangesNothing )
{
    DialogueGraphAsset graph;
    DialogueGraphEditModel::makeDefaultGraph( graph );
    DialogueGraphEditModel::removeChoice( graph, test::EditorTestWorkspace::getIgnoredRecorder(), graph._listNode[2], 9 );
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( graph._listNode[2]._listChoice.size() ) );
    SW_EXPECT_EQUAL( 5u, static_cast<uint32>( graph._listLink.size() ) );
}

/** @brief [DialogueGraphEditModelTest] 그래프 편집 명령 한 번은 문서 편집 알림 창구로 알림 한 번이고 되돌리기 이름은 명령이 정한다(감사 E-16) */
SW_TEST_CASE( DialogueGraphEditModelTest, SessionCommandNotifiesOnceWithItsName )
{
    uint32                     count{ 0 };
    string                     lastLabel;
    const DocumentEditRecorder recorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, [&count, &lastLabel]( string_view label )
    {
        ++count;
        lastLabel = string{ label };
    } ) };
    DialogueGraphAsset         graph;
    const uint32               speakerID = DialogueGraphEditModel::addSpeaker( graph, recorder, "Guard" );
    SW_EXPECT_TRUE( speakerID != kDialogueNoSpeaker );
    SW_EXPECT_EQUAL( count, 1u );
    SW_EXPECT_TRUE( lastLabel == "Add Dialogue Speaker" );
}

/** @brief [DialogueGraphEditModelTest] 노드 칸 고치기(대사 · 조건 · 선택지 · 화자 이름)는 모델 연산이 값을 쓰고 알린다 — 창이 노드 칸을 직접 고치지 않는다 */
SW_TEST_CASE( DialogueGraphEditModelTest, FieldOpsWriteAndNotify )
{
    uint32                     count{ 0 };
    const DocumentEditRecorder recorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, [&count]( string_view /*label*/ )
    { ++count; } ) };
    DialogueGraphAsset         graph;
    DialogueGraphEditModel::makeDefaultGraph( graph );
    DialogueAssetNode& node = graph._listNode[1];
    DialogueGraphEditModel::setNodeText( node, recorder, "Hello" );
    DialogueGraphEditModel::setNodeCondition( node, recorder, "flag.met" );
    DialogueGraphEditModel::addChoice( node, recorder, "Yes" );
    SW_EXPECT_TRUE( DialogueGraphEditModel::setChoiceText( node, recorder, node._listChoice.size() - 1, "No" ) );
    SW_EXPECT_FALSE( DialogueGraphEditModel::setChoiceText( node, recorder, node._listChoice.size(), "Out" ) );
    const uint32 speakerID = DialogueGraphEditModel::addSpeaker( graph, recorder, "Guard" );
    SW_EXPECT_TRUE( DialogueGraphEditModel::renameSpeaker( graph, recorder, speakerID, "Captain" ) );
    SW_EXPECT_TRUE( node._text == "Hello" );
    SW_EXPECT_TRUE( node._condition == "flag.met" );
    SW_EXPECT_TRUE( node._listChoice.back() == "No" );
    SW_EXPECT_TRUE( graph.findSpeaker( speakerID )->_name == "Captain" );
    SW_EXPECT_EQUAL( count, 6u ); // 범위 밖 선택지는 알리지 않는다
}

SW_TEST_FILE_END()
