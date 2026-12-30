// DialogueGraphAsset · DialogueCursor — 핀 번호 계약, 노드 종류 왕복, 필수 칸 · id 검사, 그래프 따라가기, 진행 규칙(커서). 러너(GameFramework)는 보지 않는다.
#include "pch.h"

#include "Core/Container/EnumArray.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/Gameplay/Dialogue/DialogueCursor.h"
#include "Engine/Gameplay/Dialogue/DialogueGraphAsset.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestDialogueGraph )

using namespace sw;

// ------------------------------------------------------------------------------
// 1) DialogueGraphTest — 핀 번호 계약, 노드 타입 왕복, 그래프 따라가기
//
//    여기서 잘못되면 증상이 "가끔 다른 대사가 나온다" 라서, 재현도 추적도 가장 어려운 종류다.
// ------------------------------------------------------------------------------

namespace
{
    /**
     * @brief Start(1) → Choice(2) → {A:3, B:4} 그래프를 만듭니다.
     * @details 선택지 핀과 기본 출력 핀이 함께 있는 가장 작은 모양입니다.
     */
    DialogueGraphAsset makeChoiceGraph()
    {
        DialogueGraphAsset asset;

        DialogueAssetNode startNode{};
        startNode._id   = 1;
        startNode._type = DialogueAssetNodeType::Start;
        DialogueAssetNode choiceNode{};
        choiceNode._id         = 2;
        choiceNode._type       = DialogueAssetNodeType::Choice;
        choiceNode._text       = "어디로 갈까?";
        choiceNode._listChoice = { "왼쪽", "오른쪽" };
        DialogueAssetNode leftNode{};
        leftNode._id   = 3;
        leftNode._type = DialogueAssetNodeType::Dialogue;
        leftNode._text = "왼쪽으로 갔다.";
        DialogueAssetNode rightNode{};
        rightNode._id   = 4;
        rightNode._type = DialogueAssetNodeType::Dialogue;
        rightNode._text = "오른쪽으로 갔다.";

        asset._listNode = { startNode, choiceNode, leftNode, rightNode };

        asset._listLink.push_back( DialogueAssetLink{ 1,
                                                      DialogueGraphAsset::encodePin( 1, DialogueGraphAsset::kPinOffsetOut ),
                                                      DialogueGraphAsset::encodePin( 2, DialogueGraphAsset::kPinOffsetIn ) } );
        asset._listLink.push_back( DialogueAssetLink{ 2,
                                                      DialogueGraphAsset::encodeChoicePin( 2, 0 ),
                                                      DialogueGraphAsset::encodePin( 3, DialogueGraphAsset::kPinOffsetIn ) } );
        asset._listLink.push_back( DialogueAssetLink{ 3,
                                                      DialogueGraphAsset::encodeChoicePin( 2, 1 ),
                                                      DialogueGraphAsset::encodePin( 4, DialogueGraphAsset::kPinOffsetIn ) } );
        return asset;
    }

    /** @brief `makeChoiceGraph` 의 선택지 노드(2)에서 @p choiceIndex 를 고른 뒤의 노드입니다. */
    optional<uint32> stepChoice( const DialogueGraphAsset& asset, int32 choiceIndex )
    {
        DialogueStepInput input{};
        input._choiceIndex             = choiceIndex;
        const DialogueAssetNode* pNode = asset.findNode( 2 );
        return pNode != nullptr ? DialogueCursor::step( asset, *pNode, input ) : nullopt;
    }

    /** @brief `makeProbeGraph` 의 노드 2 를 지날 때 쓰는 입력입니다(선택지 1, 조건 참). */
    DialogueStepInput makeProbeInput()
    {
        DialogueStepInput input{};
        input._choiceIndex   = 1;
        input._bConditionMet = true;
        return input;
    }

    /**
     * @brief 노드 2(종류 `type`)의 모든 출력 핀을 서로 다른 대사 노드로 잇습니다.
     * @details Out → 10, True → 11, False → 12, 선택지 0 → 13, 선택지 1 → 14. 대사 노드들은 끝(나가는 링크 없음)입니다.
     *          조건식은 비어 있어 러너가 참으로 평가합니다(`makeProbeInput` 과 같은 입력).
     */
    DialogueGraphAsset makeProbeGraph( DialogueAssetNodeType type )
    {
        DialogueGraphAsset asset;

        DialogueAssetNode probeNode{};
        probeNode._id            = 2;
        probeNode._type          = type;
        probeNode._text          = "probe";
        probeNode._actionCommand = "noop";
        probeNode._listChoice    = { "a", "b" };
        asset._listNode.push_back( probeNode );

        const uint32 arrTargetID[] = { 10, 11, 12, 13, 14 };
        for ( uint32 targetID : arrTargetID )
        {
            DialogueAssetNode target{};
            target._id   = targetID;
            target._type = DialogueAssetNodeType::Dialogue;
            target._text = "target";
            asset._listNode.push_back( target );
        }

        const uint32 arrFromPin[] = {
            DialogueGraphAsset::encodePin( 2, DialogueGraphAsset::kPinOffsetOut ),
            DialogueGraphAsset::encodePin( 2, DialogueGraphAsset::kPinOffsetTrue ),
            DialogueGraphAsset::encodePin( 2, DialogueGraphAsset::kPinOffsetFalse ),
            DialogueGraphAsset::encodeChoicePin( 2, 0 ),
            DialogueGraphAsset::encodeChoicePin( 2, 1 ),
        };
        for ( uint32 linkIndex = 0; linkIndex < static_cast<uint32>( SW_COUNT_OF( arrFromPin ) ); ++linkIndex )
        {
            const uint32 toPin = DialogueGraphAsset::encodePin( arrTargetID[linkIndex], DialogueGraphAsset::kPinOffsetIn );
            asset._listLink.push_back( DialogueAssetLink{ linkIndex + 1, arrFromPin[linkIndex], toPin } );
        }
        return asset;
    }
} // namespace

/**
 * @brief [DialogueGraphTest] 핀 번호 인코딩·디코딩이 서로 되돌리는지 검증
 * @details 핀 번호는 디스크에 저장되는 계약이다. 에디터의 인코딩과 애셋의 디코딩을 각자 적으면 한쪽만 바뀔 때
 *          대화가 조용히 엉뚱한 분기를 탄다.
 */
SW_TEST_CASE( DialogueGraphTest, PinEncodeAndDecodeRoundTrip )
{
    const uint32 outPin = DialogueGraphAsset::encodePin( 7, DialogueGraphAsset::kPinOffsetOut );
    SW_EXPECT_EQUAL( 7, DialogueGraphAsset::decodePinNodeID( outPin ) );
    SW_EXPECT_EQUAL( DialogueGraphAsset::kPinOffsetOut, DialogueGraphAsset::decodePinOffset( outPin ) );

    const uint32 choicePin = DialogueGraphAsset::encodeChoicePin( 12, 3 );
    SW_EXPECT_EQUAL( 12, DialogueGraphAsset::decodePinNodeID( choicePin ) );
    SW_EXPECT_EQUAL( DialogueGraphAsset::kPinOffsetChoiceBase + 3, DialogueGraphAsset::decodePinOffset( choicePin ) );

    // kPinScale 보다 작은 값은 핀이 아니다(노드 id 는 1 부터) — 노드 id * 10 으로 짐작해 읽지 않는다.
    SW_EXPECT_EQUAL( 0, DialogueGraphAsset::decodePinNodeID( 12 ) );
    SW_EXPECT_EQUAL( 0, DialogueGraphAsset::decodePinOffset( 12 ) );
}

/**
 * @brief [DialogueGraphTest] 자릿수에 담기지 않는 핀은 만들지 않는지 검증
 * @details 오프셋이 `kPinScale` 을 넘으면 노드 id 를 오염시켜 링크가 다른 노드를 가리킨다.
 *          조용히 그런 번호를 만드느니 "없는 핀"(0)을 돌려준다.
 */
SW_TEST_CASE( DialogueGraphTest, PinRefusesOffsetsThatWouldOverflowTheNodeID )
{
    SW_EXPECT_EQUAL( 0, DialogueGraphAsset::encodePin( 5, DialogueGraphAsset::kPinScale ) );
    SW_EXPECT_EQUAL( 0, DialogueGraphAsset::encodePin( 5, DialogueGraphAsset::kPinScale + 1 ) );
    SW_EXPECT_EQUAL( 0, DialogueGraphAsset::encodePin( 0, DialogueGraphAsset::kPinOffsetOut ) );

    // 선택지도 같다 — 마지막으로 담기는 것은 되고, 그 다음은 안 된다.
    const int32 lastChoiceIndex = DialogueGraphAsset::getMaxChoiceCount() - 1;
    SW_EXPECT_TRUE( DialogueGraphAsset::encodeChoicePin( 5, lastChoiceIndex ) > 0 );
    SW_EXPECT_EQUAL( 0, DialogueGraphAsset::encodeChoicePin( 5, lastChoiceIndex + 1 ) );
    SW_EXPECT_EQUAL( 0, DialogueGraphAsset::encodeChoicePin( 5, -1 ) );

    // 담기는 범위 안에서는 노드 id 가 절대 흔들리지 않는다.
    for ( int32 choiceIndex = 0; choiceIndex <= lastChoiceIndex; ++choiceIndex )
    {
        const uint32 pin = DialogueGraphAsset::encodeChoicePin( 5, choiceIndex );
        SW_EXPECT_EQUAL( 5, DialogueGraphAsset::decodePinNodeID( pin ) );
    }
}

/**
 * @brief [DialogueGraphTest] 모든 노드 타입이 파일 왕복에서 그대로인지 검증
 * @details 종류 이름은 리플렉션 열거자 이름 하나가 기준이다. 모르는 이름을 Dialogue 로 떨어뜨리면 파일은 멀쩡해 보이는데 대화만 달라진다.
 */
SW_TEST_CASE( DialogueGraphTest, NodeTypeNameRoundTripsForEveryValue )
{
    DialogueGraphAsset source;
    for ( uint32 typeIndex = 0; typeIndex < kEnumCount<DialogueAssetNodeType>; ++typeIndex )
    {
        DialogueAssetNode node{};
        node._id   = static_cast<int32>( typeIndex ) + 1;
        node._type = static_cast<DialogueAssetNodeType>( typeIndex );
        source._listNode.push_back( node );
    }
    source._gameOverNode       = 1; // 증언(Statement) 노드가 있는 그래프는 패배 노드가 있어야 읽힌다
    const string       written = source.toXML();
    DialogueGraphAsset reread;
    SW_REQUIRE_TRUE( reread.loadFromDetachedText( written ) );
    SW_REQUIRE_EQUAL( static_cast<uint32>( source._listNode.size() ), static_cast<uint32>( reread._listNode.size() ) );
    for ( size_t nodeIndex = 0; nodeIndex < source._listNode.size(); ++nodeIndex )
    {
        SW_EXPECT_TRUE( reread._listNode[nodeIndex]._type == source._listNode[nodeIndex]._type );
    }
    SW_EXPECT_TRUE( written.find( "\"Choice\"" ) != string::npos ); // 종류는 열거자 이름으로 적힌다
    SW_EXPECT_EQUAL( written, reread.toXML() );                     // 다시 읽어 쓰면 바이트까지 같다
}

/**
 * @brief [DialogueGraphTest] 필수 칸이 빠졌거나, id 가 겹치거나, 옛 키 이름이면 읽지 않는지 검증
 * @details 노드 · 링크 id 와 링크의 두 핀은 `PROPERTY( Required )` 다. 빠진 칸을 초기값(0)으로 읽거나 순번으로 채우면 링크가 다른 노드를 가리킨다.
 *          옛 키(`"nodes"`, `"from"`)를 받아 주는 별칭은 없다.
 */
SW_TEST_CASE( DialogueGraphTest, MissingRequiredOrDuplicateIDIsRejected )
{
    SW_EXPECT_LOG( "Serialization.RequiredMissing" ); // 노드 · 링크의 _id 가 없다
    SW_EXPECT_LOG( "Dialogue.NodeIDInvalid" );        // 노드 id 가 겹친다
    SW_EXPECT_LOG( "Serialization.OrphanValue" );     // 옛 키 이름
    DialogueGraphAsset asset;
    SW_EXPECT_FALSE( asset.loadFromDetachedText( R"(<DialogueGraphAsset><_listNode><DialogueAssetNode _type="Start" /></_listNode></DialogueGraphAsset>)" ) );
    SW_EXPECT_FALSE( asset.loadFromDetachedText( R"(<DialogueGraphAsset><_listNode><DialogueAssetNode _id="1" _type="Start" /></_listNode><_listLink><DialogueAssetLink _fromPin="102" _toPin="201" /></_listLink></DialogueGraphAsset>)" ) );
    SW_EXPECT_FALSE( asset.loadFromDetachedText( R"(<DialogueGraphAsset><_listNode><DialogueAssetNode _id="1" _type="Start" /><DialogueAssetNode _id="1" _type="End" /></_listNode></DialogueGraphAsset>)" ) );
    SW_EXPECT_FALSE( asset.loadFromDetachedText( R"(<DialogueGraphAsset><nodes><node id="1" type="Start" /></nodes><links /></DialogueGraphAsset>)" ) );
    SW_EXPECT_TRUE( asset._listNode.empty() );
    SW_EXPECT_TRUE( asset._listLink.empty() );
}

/**
 * @brief [DialogueGraphTest] 선택지·기본 출력 핀을 따라 다음 노드를 찾는지 검증
 */
SW_TEST_CASE( DialogueGraphTest, FollowsChoiceAndDefaultPins )
{
    const DialogueGraphAsset asset = makeChoiceGraph();

    const DialogueAssetNode* pStart = asset.findStartNode();
    SW_REQUIRE_NOT_NULL( pStart );
    SW_EXPECT_EQUAL( 1, pStart->_id );

    SW_EXPECT_TRUE( asset.findDefaultNextNodeID( 1 ) == 2 );
    SW_EXPECT_TRUE( stepChoice( asset, 0 ) == 3 );
    SW_EXPECT_TRUE( stepChoice( asset, 1 ) == 4 );

    // 연결되지 않은 선택지는 기본 출력으로 떨어진다 — 여기서는 그것도 없으므로 비어 있다.
    SW_EXPECT_FALSE( stepChoice( asset, 5 ).has_value() );
    // 범위를 벗어난 선택지 번호도 기본 출력을 볼 뿐, 엉뚱한 노드로 가지 않는다.
    SW_EXPECT_FALSE( stepChoice( asset, DialogueGraphAsset::getMaxChoiceCount() + 10 ).has_value() );
}

/**
 * @brief [DialogueGraphTest] XML 왕복과 파일 읽기(loadFromFile)가 같은 결과를 내는지 검증
 * @details 두 경로는 같은 읽기(`readText`)로 모인다. 두 경로의 결과가 같음을 못박아 둔다.
 */
SW_TEST_CASE( DialogueGraphTest, XMLRoundTripAndLoadFromFileAgree )
{
    const DialogueGraphAsset source = makeChoiceGraph();

    DialogueGraphAsset parsed;
    SW_EXPECT_TRUE( parsed.loadFromDetachedText( source.toXML() ) );
    SW_EXPECT_EQUAL( 4u, static_cast<uint32>( parsed._listNode.size() ) );
    SW_EXPECT_EQUAL( 3u, static_cast<uint32>( parsed._listLink.size() ) );
    SW_EXPECT_TRUE( parsed._listNode[1]._type == DialogueAssetNodeType::Choice );
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( parsed._listNode[1]._listChoice.size() ) );
    SW_EXPECT_TRUE( stepChoice( parsed, 0 ) == 3 );

    const AbsolutePath filePath = test::TestRunner::makeScratchPath( "graph.dialogue.xml" );
    SW_EXPECT_TRUE( source.saveToFile( filePath ) );

    DialogueGraphAsset loaded;
    SW_REQUIRE_TRUE( loaded.loadFromFile( filePath ) );
    SW_EXPECT_EQUAL( static_cast<uint32>( parsed._listNode.size() ), static_cast<uint32>( loaded._listNode.size() ) );
    SW_EXPECT_EQUAL( static_cast<uint32>( parsed._listLink.size() ), static_cast<uint32>( loaded._listLink.size() ) );
    SW_EXPECT_EQUAL( parsed._listNode[1]._text, loaded._listNode[1]._text );
    SW_EXPECT_TRUE( stepChoice( loaded, 1 ) == 4 );
}

/**
 * @brief [DialogueGraphTest] 로컬라이즈 키가 아닌 원문은 그대로 돌려주는지 검증
 * @details 이 조회는 키가 아닐 수도 있는 텍스트로 물어본다. 그 원문으로 `hashed_string` 을 만들어 물으면
 *          대사가 intern 아레나에 영구히 남는다.
 */
SW_TEST_CASE( DialogueGraphTest, PlainTextResolvesToItself )
{
    const string plainText = "이건 로컬라이즈 키가 아니라 그냥 대사다.";
    SW_EXPECT_EQUAL( plainText, LocalizedText::resolveNow( plainText ) );
    SW_EXPECT_TRUE( LocalizedText::resolveNow( "" ).empty() );
}

// ------------------------------------------------------------------------------
// 2) 노드 종류 표 · DialogueCursor · 러너 — 진행 규칙이 한 곳에 있는지
// ------------------------------------------------------------------------------

/**
 * @brief [DialogueGraphTest] 특성 표가 노드 타입마다 한 줄이고 순서가 값 순서인지 검증
 */
SW_TEST_CASE( DialogueGraphTest, NodeInfoCoversEveryType )
{
    for ( const DialogueAssetNodeType type : EnumRange<DialogueAssetNodeType>{} )
    {
        const DialogueNodeInfo* pInfo = DialogueGraphAsset::findNodeInfo( type );
        SW_REQUIRE_NOT_NULL( pInfo );
        SW_EXPECT_NOT_NULL( pInfo->_pName ); // 순서는 표가 열거 값으로 색인되어 형식이 지킨다
    }
    SW_EXPECT_NULL( DialogueGraphAsset::findNodeInfo( DialogueAssetNodeType::Count ) );
    SW_EXPECT_EQUAL( string_view( "Unknown" ), string_view( DialogueGraphAsset::nodeTypeName( DialogueAssetNodeType::Count ) ) );
}

/**
 * @brief [DialogueGraphTest] 이어지지 않은 선택지 · 분기 핀은 기본 출력 핀으로 가는지 검증
 * @details 러너와 미리보기가 이 규칙을 따로 들고 있으면, 미리보기만 "연결 없음" 으로 멈추고 게임은 기본 출력으로 간다.
 */
SW_TEST_CASE( DialogueGraphTest, UnlinkedChoiceAndBranchPinsFallBackToOut )
{
    const DialogueAssetNodeType arrType[] = { DialogueAssetNodeType::Choice, DialogueAssetNodeType::Branch };
    for ( DialogueAssetNodeType type : arrType )
    {
        DialogueGraphAsset asset = makeProbeGraph( type );
        asset._listLink.resize( 1 ); // Out(→10) 만 남긴다
        const DialogueAssetNode* pProbe = asset.findNode( 2 );
        SW_REQUIRE_NOT_NULL( pProbe );
        SW_EXPECT_TRUE( DialogueCursor::step( asset, *pProbe, makeProbeInput() ) == 10 );
        SW_EXPECT_TRUE( DialogueCursor::step( asset, *pProbe, DialogueStepInput{} ) == 10 );
    }
}

/**
 * @brief [DialogueGraphTest] 표에 없는 노드 타입을 만나면 커서가 끝(빈 값)으로 가는지 검증
 * @details 모르는 타입에서 아무 분기도 타지 않으면 상태가 그대로 남고 끝 알림도 없이 대화가 멈춰 있다.
 */
SW_TEST_CASE( DialogueGraphTest, UnknownNodeTypeEndsTheCursor )
{
    const DialogueAssetNodeType arrUnknownType[] = { DialogueAssetNodeType::Count, static_cast<DialogueAssetNodeType>( 42 ) };
    for ( DialogueAssetNodeType unknownType : arrUnknownType )
    {
        const DialogueGraphAsset asset  = makeProbeGraph( unknownType );
        const DialogueAssetNode* pProbe = asset.findNode( 2 );
        SW_REQUIRE_NOT_NULL( pProbe );
        SW_EXPECT_FALSE( DialogueCursor::step( asset, *pProbe, makeProbeInput() ).has_value() );
    }
}

/**
 * @brief [DialogueGraphTest] 새 노드의 기본 본문이 그 종류가 편집하는 칸에 들어가는지 검증
 * @details Branch 의 기본 조건식 · Action 의 기본 명령이 `_text` 에 들어가면 러너는 빈 조건(참) · 빈 명령을 본다.
 */
SW_TEST_CASE( DialogueGraphTest, MakeNodeFillsTheBodyField )
{
    const DialogueAssetNode branchNode = DialogueCursor::makeNode( DialogueAssetNodeType::Branch, 7 );
    SW_EXPECT_EQUAL( 7, branchNode._id );
    SW_EXPECT_FALSE( branchNode._condition.empty() );
    SW_EXPECT_TRUE( branchNode._text.empty() );

    const DialogueAssetNode actionNode = DialogueCursor::makeNode( DialogueAssetNodeType::Action, 8 );
    SW_EXPECT_FALSE( actionNode._actionCommand.empty() );
    SW_EXPECT_TRUE( actionNode._text.empty() );

    const DialogueAssetNode choiceNode = DialogueCursor::makeNode( DialogueAssetNodeType::Choice, 9 );
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( choiceNode._listChoice.size() ) );
    SW_EXPECT_EQUAL( "Option 1", choiceNode._listChoice[0] );

    const DialogueAssetNode dialogueNode = DialogueCursor::makeNode( DialogueAssetNodeType::Dialogue, 10 );
    SW_EXPECT_EQUAL( kDialogueNoSpeaker, dialogueNode._speaker ); // 화자는 그래프의 목록에서 고른다(에디터가 첫 화자를 넣는다)
    SW_EXPECT_FALSE( dialogueNode._text.empty() );
}

/**
 * @brief [DialogueGraphTest] 노드의 화자는 그래프 화자 목록의 id 로 풀리고, 목록에 없는 id · 겹친 id · 이름 글은 읽기 오류인지 검증
 * @details 화자를 이름 글로 두면 씬 오브젝트를 이름으로 찾게 된다(이름을 바꾸면 끊긴다). id 는 표시 이름과 따로 산다.
 */
SW_TEST_CASE( DialogueGraphTest, SpeakerIsAnIDOfTheSpeakerList )
{
    DialogueGraphAsset asset;
    SW_REQUIRE_TRUE( asset.loadFromDetachedText( R"(<DialogueGraphAsset><_listSpeaker><DialogueSpeaker _id="3" _name="Elder" /></_listSpeaker>)"
                                                 R"(<_listNode><DialogueAssetNode _id="1" _type="Start" /><DialogueAssetNode _id="2" _type="Dialogue" _speaker="3" _text="Hello" /></_listNode></DialogueGraphAsset>)" ) );
    const DialogueAssetNode* pLine = asset.findNode( 2 );
    SW_REQUIRE_NOT_NULL( pLine );
    SW_EXPECT_EQUAL( 3u, pLine->_speaker );
    SW_EXPECT_EQUAL( string( "Elder" ), asset.getSpeakerName( pLine->_speaker ) );
    SW_EXPECT_TRUE( asset.getSpeakerName( kDialogueNoSpeaker ).empty() );
    SW_EXPECT_EQUAL( 4u, asset.makeNextSpeakerID() );

    SW_EXPECT_LOG( "Dialogue.SpeakerMissing" );   // 목록에 없는 화자
    SW_EXPECT_LOG( "Dialogue.SpeakerIDInvalid" ); // 겹친 화자 id
    SW_EXPECT_LOG( "Serialization.OrphanValue" ); // 화자 칸에 이름 글(옛 모양) — 읽지 못한 값
    SW_EXPECT_LOG( "Dialogue.StartNodeCount" );   // 시작 없는 그래프
    SW_EXPECT_FALSE( asset.loadFromDetachedText( R"(<DialogueGraphAsset><_listNode><DialogueAssetNode _id="1" _type="Dialogue" _speaker="7" /></_listNode></DialogueGraphAsset>)" ) );
    SW_EXPECT_FALSE( asset.loadFromDetachedText(
        R"(<DialogueGraphAsset><_listSpeaker><DialogueSpeaker _id="1" _name="A" /><DialogueSpeaker _id="1" _name="B" /></_listSpeaker><_listNode /></DialogueGraphAsset>)" ) );
    SW_EXPECT_FALSE( asset.loadFromDetachedText( R"(<DialogueGraphAsset><_listNode><DialogueAssetNode _id="1" _type="Dialogue" _speaker="Elder" /></_listNode></DialogueGraphAsset>)" ) );
    SW_EXPECT_EQUAL( string( "Elder" ), asset.getSpeakerName( 3u ) ); // 진 다시 읽기는 앞 그래프를 지킨다
}

/**
 * @brief [DialogueGraphTest] 노드가 있는 그래프는 Start 가 정확히 하나여야 읽힌다 — 없거나 둘이면 첫 노드로 대신하지 않고 거절한다(감사 S-12)
 */
SW_TEST_CASE( DialogueGraphTest, RejectsGraphWithoutExactlyOneStart )
{
    DialogueGraphAsset asset;
    SW_EXPECT_LOG( "Dialogue.StartNodeCount" );
    SW_EXPECT_FALSE( asset.loadFromDetachedText( R"(<DialogueGraphAsset><_listNode><DialogueAssetNode _id="1" _type="End" /></_listNode></DialogueGraphAsset>)" ) );
    SW_EXPECT_FALSE( asset.loadFromDetachedText(
        R"(<DialogueGraphAsset><_listNode><DialogueAssetNode _id="1" _type="Start" /><DialogueAssetNode _id="2" _type="Start" /></_listNode></DialogueGraphAsset>)" ) );
    SW_EXPECT_TRUE( asset.findStartNode() == nullptr );
    SW_EXPECT_TRUE( asset.loadFromDetachedText( R"(<DialogueGraphAsset><_listNode><DialogueAssetNode _id="1" _type="Start" /></_listNode></DialogueGraphAsset>)" ) );
    SW_REQUIRE_NOT_NULL( asset.findStartNode() );
}

/**
 * @brief [DialogueGraphTest] 끊긴 링크는 읽기 오류다 — 없는 노드 · 그 노드에 없는 핀(선택지 수 밖 · Start 의 입력 · End 의 출력) · 한 출력 핀의 두 링크(감사 S-12).
 *        전에는 읽히고 러너가 조용히 기본 출력으로 떨어지거나 대화를 끝냈다. Yarn Spinner 는 끊긴 링크를 컴파일 오류로 낸다.
 */
SW_TEST_CASE( DialogueGraphTest, RejectsDanglingLink )
{
    SW_EXPECT_LOG( "Dialogue.LinkDangling" );
    const DialogueGraphAsset valid = makeChoiceGraph();
    DialogueGraphAsset       asset;
    SW_REQUIRE_TRUE( asset.loadFromDetachedText( valid.toXML() ) );

    const uint32 arrBadLink[][2] = {
        {      DialogueGraphAsset::encodePin( 4,  DialogueGraphAsset::kPinOffsetOut ), DialogueGraphAsset::encodePin( 9,  DialogueGraphAsset::kPinOffsetIn )}, // 없는 노드로
        {DialogueGraphAsset::encodeChoicePin( 2,                                  2 ), DialogueGraphAsset::encodePin( 3,  DialogueGraphAsset::kPinOffsetIn )}, // 선택지는 둘뿐
        {      DialogueGraphAsset::encodePin( 4, DialogueGraphAsset::kPinOffsetTrue ), DialogueGraphAsset::encodePin( 3,  DialogueGraphAsset::kPinOffsetIn )}, // 대사에는 참 핀이 없다
        {      DialogueGraphAsset::encodePin( 4,  DialogueGraphAsset::kPinOffsetOut ), DialogueGraphAsset::encodePin( 1,  DialogueGraphAsset::kPinOffsetIn )}, // Start 에는 입력이 없다
        {      DialogueGraphAsset::encodePin( 4,  DialogueGraphAsset::kPinOffsetOut ), DialogueGraphAsset::encodePin( 3, DialogueGraphAsset::kPinOffsetOut )}, // 입력 핀이 아니다
        {DialogueGraphAsset::encodeChoicePin( 2,                                  0 ), DialogueGraphAsset::encodePin( 4,  DialogueGraphAsset::kPinOffsetIn )}, // 선택지 0 에 두 번째 링크
    };
    for ( const auto& badLink : arrBadLink )
    {
        DialogueGraphAsset broken = valid;
        broken._listLink.push_back( DialogueAssetLink{ 99, badLink[0], badLink[1] } );
        SW_EXPECT_FALSE( asset.loadFromDetachedText( broken.toXML() ) );
        SW_EXPECT_EQUAL( valid._listLink.size(), asset._listLink.size() ); // 진 다시 읽기는 앞 그래프를 지킨다
    }
}

/**
 * @brief [DialogueGraphTest] 핀 번호에 담기지 않는 그래프는 읽기 오류다. 핀 칸보다 많은 선택지는 핀이 없어 고르면 기본 출력으로 떨어지고,
 *        `kMaxNodeID` 보다 큰 노드 id 는 핀 번호 곱이 넘쳐 다른 노드의 핀이 된다.
 */
SW_TEST_CASE( DialogueGraphTest, RejectsChoicesAndNodeIDsThatDoNotFitThePinNumbers )
{
    SW_EXPECT_LOG( "Dialogue.ChoiceCount" );
    SW_EXPECT_LOG( "Dialogue.NodeIDInvalid" );
    SW_EXPECT_EQUAL( 0, DialogueGraphAsset::encodePin( DialogueGraphAsset::kMaxNodeID + 1, DialogueGraphAsset::kPinOffsetIn ) );
    SW_EXPECT_EQUAL( DialogueGraphAsset::kMaxNodeID, DialogueGraphAsset::decodePinNodeID( DialogueGraphAsset::encodePin( DialogueGraphAsset::kMaxNodeID, DialogueGraphAsset::kPinScale - 1 ) ) );

    const DialogueGraphAsset valid = makeChoiceGraph();
    DialogueGraphAsset       asset;

    DialogueGraphAsset tooManyChoices = valid;
    tooManyChoices._listNode[1]._listChoice.resize( static_cast<size_t>( DialogueGraphAsset::getMaxChoiceCount() ), string{ "선택지" } );
    SW_EXPECT_TRUE( asset.loadFromDetachedText( tooManyChoices.toXML() ) ); // 담기는 마지막 수까지는 읽힌다
    tooManyChoices._listNode[1]._listChoice.push_back( "넘친 선택지" );
    SW_EXPECT_FALSE( asset.loadFromDetachedText( tooManyChoices.toXML() ) );

    DialogueGraphAsset hugeNodeID  = valid;
    hugeNodeID._listNode[3]._id    = DialogueGraphAsset::kMaxNodeID + 1;
    hugeNodeID._listLink[2]._toPin = DialogueGraphAsset::encodePin( 3, DialogueGraphAsset::kPinOffsetIn ); // 링크는 남은 노드로 돌려 id 검사만 지게 한다
    SW_EXPECT_FALSE( asset.loadFromDetachedText( hugeNodeID.toXML() ) );
}

/**
 * @brief [DialogueGraphTest] 기다림(대사 · 선택 · 끝) 없는 고리는 읽기 오류다 — Branch 와 Action 만 도는 고리는 러너가 한 프레임 안에서 끝없이 돈다(감사 S-12).
 *        대사가 끼인 고리(되묻기)는 정상 그래프다.
 */
SW_TEST_CASE( DialogueGraphTest, RejectsInfiniteLoop )
{
    SW_EXPECT_LOG( "Dialogue.InfiniteLoop" );
    const auto makeLoop = []( DialogueAssetNodeType middleType )
    {
        DialogueGraphAsset          asset;
        const DialogueAssetNodeType arrType[] = { DialogueAssetNodeType::Start, DialogueAssetNodeType::Branch, middleType };
        for ( int32 index = 0; index < 3; ++index )
        {
            DialogueAssetNode node{};
            node._id   = index + 1;
            node._type = arrType[index];
            asset._listNode.push_back( node );
        }
        asset._listLink.push_back( DialogueAssetLink{ 1, DialogueGraphAsset::encodePin( 1, DialogueGraphAsset::kPinOffsetOut ), DialogueGraphAsset::encodePin( 2, DialogueGraphAsset::kPinOffsetIn ) } );
        asset._listLink.push_back( DialogueAssetLink{ 2, DialogueGraphAsset::encodePin( 2, DialogueGraphAsset::kPinOffsetTrue ), DialogueGraphAsset::encodePin( 3, DialogueGraphAsset::kPinOffsetIn ) } );
        asset._listLink.push_back( DialogueAssetLink{ 3, DialogueGraphAsset::encodePin( 3, DialogueGraphAsset::kPinOffsetOut ), DialogueGraphAsset::encodePin( 2, DialogueGraphAsset::kPinOffsetIn ) } );
        return asset;
    };
    DialogueGraphAsset asset;
    SW_EXPECT_FALSE( asset.loadFromDetachedText( makeLoop( DialogueAssetNodeType::Action ).toXML() ) );
    SW_EXPECT_TRUE( asset.loadFromDetachedText( makeLoop( DialogueAssetNodeType::Dialogue ).toXML() ) );
}

/** @brief [DialogueGraphTest] 고리 없는 긴 Action 사슬은 읽힌다 — 고리 검사의 탐색 스택이 여러 번 다시 잡히는 길이다 */
SW_TEST_CASE( DialogueGraphTest, AcceptsALongImmediateChain )
{
    DialogueGraphAsset source;
    constexpr int32    kNodeCount = 200;
    for ( int32 nodeID = 1; nodeID <= kNodeCount; ++nodeID )
    {
        DialogueAssetNode node{};
        node._id   = nodeID;
        node._type = nodeID == 1 ? DialogueAssetNodeType::Start : DialogueAssetNodeType::Action;
        source._listNode.push_back( node );
        if ( nodeID > 1 )
        {
            source._listLink.push_back( DialogueAssetLink{ static_cast<uint32>( nodeID - 1 ), DialogueGraphAsset::encodePin( nodeID - 1, DialogueGraphAsset::kPinOffsetOut ),
                                                           DialogueGraphAsset::encodePin( nodeID, DialogueGraphAsset::kPinOffsetIn ) } );
        }
    }
    DialogueGraphAsset asset;
    SW_EXPECT_TRUE( asset.loadFromDetachedText( source.toXML() ) );
}

SW_TEST_FILE_END()
