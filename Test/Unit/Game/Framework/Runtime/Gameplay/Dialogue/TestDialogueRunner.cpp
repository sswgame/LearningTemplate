// DialogueRunnerTest — 대화 러너: 줄 · 선택지 · 조건 분기 · 행동 · 끝, 플래그 명령, 핸들러 안의 재진입, 순환과 끊긴 그래프(nogpu). 그래프 형식과 커서는 DialogueGraphTest 가 본다.
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Animation/Component/FacialAnimationComponent.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Facial/FacialRig.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Gameplay/Dialogue/DialogueGraphAsset.h"
#include "Engine/Text/Localization/LocalizationSubsystem.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/Interface/ISubtitleSink.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Base/Trigger/TriggerComponent.h"
#include "Game/Framework/Runtime/Gameplay/Dialogue/DialogueRunnerComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/RecordingSoundPlayer.h"
#include "Unit/Game/Framework/Runtime/Base/Trigger/TriggerComponentTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Dialogue/DialogueRunnerComponentTestAccess.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestDialogueRunner )

using namespace sw;

namespace
{
    constexpr uint32 kStart  = 1;
    constexpr uint32 kLine   = 2;
    constexpr uint32 kChoice = 3;
    constexpr uint32 kLeft   = 4;
    constexpr uint32 kRight  = 5;
    constexpr uint32 kBranch = 6;
    constexpr uint32 kAction = 7;
    constexpr uint32 kEnd    = 8;

    /** @brief 코드로 그래프를 만듭니다. */
    struct DialogueGraphBuilder
    {
        DialogueGraphAsset _asset{};
        uint32             _nextLinkID{ 1 };

        DialogueAssetNode& add( uint32 id, DialogueAssetNodeType type )
        {
            DialogueAssetNode node{};
            node._id   = id;
            node._type = type;
            _asset._listNode.push_back( node );
            return _asset._listNode.back();
        }

        void connect( uint32 from, uint32 to ) { _asset._listLink.push_back( DialogueAssetLink{ _nextLinkID++, DialogueGraphAsset::encodePin( from, DialogueGraphAsset::kPinOffsetOut ), DialogueGraphAsset::encodePin( to, DialogueGraphAsset::kPinOffsetIn ) } ); }

        void connectChoice( uint32 from, int32 choice, uint32 to ) { _asset._listLink.push_back( DialogueAssetLink{ _nextLinkID++, DialogueGraphAsset::encodeChoicePin( from, choice ), DialogueGraphAsset::encodePin( to, DialogueGraphAsset::kPinOffsetIn ) } ); }

        void connectBranch( uint32 from, bool bTrue, uint32 to )
        {
            const uint32 pinOffset = bTrue ? DialogueGraphAsset::kPinOffsetTrue : DialogueGraphAsset::kPinOffsetFalse;
            _asset._listLink.push_back( DialogueAssetLink{ _nextLinkID++, DialogueGraphAsset::encodePin( from, pinOffset ), DialogueGraphAsset::encodePin( to, DialogueGraphAsset::kPinOffsetIn ) } );
        }
    };

    /** @brief Start → 줄 → 선택지 → { 왼쪽 → 끝, 오른쪽(이어지지 않음) } */
    DialogueGraphAsset makeConversation()
    {
        DialogueGraphBuilder builder;
        (void)builder.add( kStart, DialogueAssetNodeType::Start );
        DialogueAssetNode& line = builder.add( kLine, DialogueAssetNodeType::Dialogue );
        line._speaker           = 1;
        builder._asset._listSpeaker.push_back( DialogueSpeaker{ "Elder", 1 } );
        line._text                                                  = "Hello";
        DialogueAssetNode& ask                                      = builder.add( kChoice, DialogueAssetNodeType::Choice );
        ask._text                                                   = "Where?";
        ask._listChoice                                             = { "Left", "Right" };
        builder.add( kLeft, DialogueAssetNodeType::Dialogue )._text = "Went left";
        (void)builder.add( kEnd, DialogueAssetNodeType::End );
        builder.connect( kStart, kLine );
        builder.connect( kLine, kChoice );
        builder.connectChoice( kChoice, 0, kLeft );
        builder.connect( kLeft, kEnd );
        return builder._asset;
    }

    constexpr uint32 kGrant    = 9;
    constexpr uint32 kFirst    = 10;
    constexpr uint32 kSecond   = 11;
    constexpr uint32 kPressed  = 12;
    constexpr uint32 kBroken   = 13;
    constexpr uint32 kGameOver = 20;

    /** @brief Start → 증거 둘 → 증언 고리(10 ⇄ 11). 10 은 추궁할 수 있고 11 은 영수증으로 깨집니다. 신뢰 2. */
    DialogueGraphAsset makeTestimony()
    {
        DialogueGraphBuilder builder;
        builder._asset._maxTrust     = 2;
        builder._asset._gameOverNode = kGameOver;
        builder._asset._listEvidence.push_back( DialogueRecordItem{ hashed_string( "receipt" ), "Receipt", { "Bought at eleven" } } );
        builder._asset._listEvidence.push_back( DialogueRecordItem{ hashed_string( "lantern" ), "Lantern", { "Brass" } } );
        (void)builder.add( kStart, DialogueAssetNodeType::Start );
        DialogueAssetNode& first = builder.add( kGrant, DialogueAssetNodeType::Dialogue );
        first._text              = "Take this";
        first._grant             = hashed_string( "receipt" );
        DialogueAssetNode& other = builder.add( kLine, DialogueAssetNodeType::Dialogue );
        other._text              = "And this";
        other._grant             = hashed_string( "lantern" );

        builder.add( kFirst, DialogueAssetNodeType::Statement )._text = "Nine o'clock";
        DialogueAssetNode& second                                     = builder.add( kSecond, DialogueAssetNodeType::Statement );
        second._text                                                  = "Never went back";
        second._evidence                                              = hashed_string( "receipt" );
        builder.add( kPressed, DialogueAssetNodeType::Dialogue )._text  = "Are you sure";
        builder.add( kBroken, DialogueAssetNodeType::Dialogue )._text   = "I went back";
        builder.add( kGameOver, DialogueAssetNodeType::Dialogue )._text = "Guilty";
        builder.connect( kStart, kGrant );
        builder.connect( kGrant, kLine );
        builder.connect( kLine, kFirst );
        builder.connect( kFirst, kSecond );
        builder.connect( kSecond, kFirst );
        builder.connect( kPressed, kSecond );
        builder._asset._listLink.push_back( DialogueAssetLink{ builder._nextLinkID++, DialogueGraphAsset::encodePin( kFirst, DialogueGraphAsset::kPinOffsetPress ), DialogueGraphAsset::encodeInputPin( kPressed ) } );
        builder._asset._listLink.push_back( DialogueAssetLink{ builder._nextLinkID++, DialogueGraphAsset::encodePin( kSecond, DialogueGraphAsset::kPinOffsetPresent ), DialogueGraphAsset::encodeInputPin( kBroken ) } );
        return builder._asset;
    }

    /** @brief 알림을 적어 둡니다. 시험에 따라 받은 자리에서 러너를 더 부릅니다. */
    struct DialogueTestState
    {
        DialogueRunnerComponent* _pRunner{ nullptr };
        vector<string>           _listLine{};
        vector<string>           _listEvent{};
        vector<string>           _listChoice{};
        int32                    _finishCount{ 0 };
        int32                    _stopOnEventCount{ 0 };
        uint8                    _bAdvanceOnLine{ SW_FALSE };

        void attach( DialogueRunnerComponent& runner )
        {
            _pRunner = &runner;
            runner.registerDialogueLine( SW_DELEGATE_METHOD( OnDialogueLineDelegate, &DialogueTestState::onLine, this ) );
            runner.registerDialogueChoices( SW_DELEGATE_METHOD( OnDialogueChoicesDelegate, &DialogueTestState::onChoices, this ) );
            runner.registerDialogueEvent( SW_DELEGATE_METHOD( OnDialogueEventDelegate, &DialogueTestState::onEvent, this ) );
            runner.registerDialogueFinished( SW_DELEGATE_METHOD( DialogueFinishedDelegate, &DialogueTestState::onFinished, this ) );
        }

        void onLine( const string& speaker, const string& text )
        {
            StringBuilder<constant::buffer::kMax256> line;
            line.appendFormat( "%#:%#", speaker, text );
            _listLine.push_back( line.toString() );
            if ( _bAdvanceOnLine == SW_TRUE )
            {
                (void)_pRunner->advance();
                StringBuilder<constant::buffer::kMax256> afterLine;
                afterLine.appendFormat( "after:%#", text ); // 받은 글은 그대로여야 한다
                _listLine.push_back( afterLine.toString() );
            }
        }

        void onChoices( const vector<string>& listChoice ) { _listChoice = listChoice; }

        void onEvent( const string& command )
        {
            _listEvent.push_back( command );
            if ( _stopOnEventCount > 0 )
            {
                --_stopOnEventCount;
                _pRunner->stopDialogue();
            }
        }

        void onFinished() { ++_finishCount; }
    };

    /** @brief 올린 줄 · 내린 줄을 적어 두는 자막 창구입니다. */
    struct RecordingSubtitleSink final : ISubtitleSink
    {
        vector<uint32> _listShown{};
        uint32         _nextID{ 1 };

        uint32 postSubtitle( string_view /*speaker*/, string_view /*text*/, Duration /*duration*/ ) override
        {
            _listShown.push_back( _nextID );
            return _nextID++;
        }
        void removeSubtitle( uint32 lineID ) override
        {
            VectorUtil::removeIf( _listShown, [lineID]( uint32 shown )
            { return shown == lineID; } );
        }
        void clearSubtitles() override { _listShown.clear(); }
    };
} // namespace

/** @brief [DialogueRunnerTest] 줄 → 선택지 → 고른 갈래 → 끝. 상태 · 지금 글 · 알림이 차례로 나온다 */
SW_TEST_CASE( DialogueRunnerTest, WalksLinesAndChoices )
{
    GameObject runnerOwner;
    DialogueRunnerComponent runner{ runnerOwner };
    DialogueTestState           testState;
    testState.attach( runner );
    runner.setGraph( makeConversation() );
    SW_EXPECT_TRUE( runner.getState() == DialogueRunnerState::Idle );
    SW_EXPECT_FALSE( runner.advance() );
    SW_EXPECT_FALSE( runner.selectChoice( 0 ) );

    SW_REQUIRE_TRUE( runner.startDialogue() );
    SW_EXPECT_TRUE( runner.getState() == DialogueRunnerState::ShowingDialogue );
    SW_EXPECT_EQUAL( kLine, runner.getCurrentNodeID() );
    SW_EXPECT_EQUAL( string( "Hello" ), runner.getCurrentText() );
    SW_REQUIRE_EQUAL( size_t( 1 ), testState._listLine.size() );
    SW_EXPECT_EQUAL( string( "Elder:Hello" ), testState._listLine[0] );
    SW_EXPECT_FALSE( runner.selectChoice( 0 ) ); // 아직 선택지가 아니다

    SW_REQUIRE_TRUE( runner.advance() );
    SW_EXPECT_TRUE( runner.getState() == DialogueRunnerState::WaitingForChoice );
    SW_EXPECT_EQUAL( size_t( 2 ), testState._listChoice.size() );
    SW_EXPECT_EQUAL( size_t( 2 ), runner.getCurrentChoices().size() );
    SW_EXPECT_FALSE( runner.advance() ); // 선택을 기다린다

    SW_REQUIRE_TRUE( runner.selectChoice( 0 ) );
    SW_EXPECT_EQUAL( string( "Went left" ), runner.getCurrentText() );
    SW_REQUIRE_TRUE( runner.advance() );
    SW_EXPECT_TRUE( runner.getState() == DialogueRunnerState::Finished );
    SW_EXPECT_EQUAL( 1, testState._finishCount );
}

/** @brief [DialogueRunnerTest] 없는 선택지 번호는 거절하고 선택을 계속 기다린다. 이어지지 않은 선택지는 대화를 끝낸다 */
SW_TEST_CASE( DialogueRunnerTest, BadChoiceKeepsWaiting )
{
    GameObject runnerOwner;
    DialogueRunnerComponent runner{ runnerOwner };
    DialogueTestState           testState;
    testState.attach( runner );
    runner.setGraph( makeConversation() );
    SW_REQUIRE_TRUE( runner.startDialogue( kChoice ) );
    SW_REQUIRE_TRUE( runner.getState() == DialogueRunnerState::WaitingForChoice );

    SW_EXPECT_FALSE( runner.selectChoice( 2 ) );
    SW_EXPECT_FALSE( runner.selectChoice( -1 ) );
    SW_EXPECT_TRUE( runner.getState() == DialogueRunnerState::WaitingForChoice );
    SW_EXPECT_EQUAL( 0, testState._finishCount );

    SW_EXPECT_FALSE( runner.selectChoice( 1 ) ); // 있는 선택지인데 잇지 않았다
    SW_EXPECT_TRUE( runner.getState() == DialogueRunnerState::Idle );
    SW_EXPECT_EQUAL( 1, testState._finishCount );
}

/** @brief [DialogueRunnerTest] 조건 분기는 선언된 월드 플래그로 갈린다. 플래그 값 표가 없으면 선언한 이름도 0 이다 */
SW_TEST_CASE( DialogueRunnerTest, BranchReadsFlags )
{
    test::TestRunner::declareTestFlags( { "hasKey" } );
    DialogueGraphBuilder builder;
    (void)builder.add( kStart, DialogueAssetNodeType::Start );
    builder.add( kBranch, DialogueAssetNodeType::Branch )._condition = "hasKey";
    builder.add( kLeft, DialogueAssetNodeType::Dialogue )._text      = "yes";
    builder.add( kRight, DialogueAssetNodeType::Dialogue )._text     = "no";
    builder.connect( kStart, kBranch );
    builder.connectBranch( kBranch, true, kLeft );
    builder.connectBranch( kBranch, false, kRight );

    GameObject runnerOwner;
    DialogueRunnerComponent runner{ runnerOwner };
    runner.setGraph( builder._asset );
    SW_REQUIRE_TRUE( runner.startDialogue() );
    SW_EXPECT_EQUAL( string( "no" ), runner.getCurrentText() );

    GameFlags flags;
    flags.setFlag( sw::test::TestRunner::declareTestFlag( "hasKey" ) );
    runner.setFlags( &flags );
    SW_REQUIRE_TRUE( runner.startDialogue() );
    SW_EXPECT_EQUAL( string( "yes" ), runner.getCurrentText() );
}

/** @brief [DialogueRunnerTest] 결함: 러너에 준 월드 플래그 표(`setFlags`)로 플레이어 플래그를 물으면 조용히 0 이었다. 표가 오류를 남긴다 */
SW_TEST_CASE( DialogueRunnerTest, GivenWorldFlagsRefuseAPlayerFlag )
{
    (void)test::TestRunner::declareTestFlag( "dialogueTest.met", FlagLifetime::Permanent, FlagScope::Player );
    DialogueGraphBuilder builder;
    (void)builder.add( kStart, DialogueAssetNodeType::Start );
    builder.add( kBranch, DialogueAssetNodeType::Branch )._condition = "dialogueTest.met";
    builder.add( kLeft, DialogueAssetNodeType::Dialogue )._text      = "yes";
    builder.add( kRight, DialogueAssetNodeType::Dialogue )._text     = "no";
    builder.connect( kStart, kBranch );
    builder.connectBranch( kBranch, true, kLeft );
    builder.connectBranch( kBranch, false, kRight );

    SW_EXPECT_LOG( "GameFlags.ScopeMismatch" );
    GameFlags               flags;
    GameObject              runnerOwner;
    DialogueRunnerComponent runner{ runnerOwner };
    runner.setGraph( builder._asset );
    runner.setFlags( &flags );
    SW_REQUIRE_TRUE( runner.startDialogue() );
    SW_EXPECT_EQUAL( string( "no" ), runner.getCurrentText() );
}

/** @brief [DialogueRunnerTest] 선언하지 않은 그냥 이름(오타)은 플래그 0 으로 읽히지 않고 로드 오류다. 그래프는 비고 시작하지 않는다 */
SW_TEST_CASE( DialogueRunnerTest, UndeclaredBranchNameFailsToLoad )
{
    SW_EXPECT_LOG( "ConditionExpr.Invalid" );
    SW_EXPECT_LOG( "DialogueRunnerComponent.DialogueRunnerNoValidNodes" );
    test::TestRunner::declareTestFlags( { "hasKey" } );
    DialogueGraphBuilder builder;
    (void)builder.add( kStart, DialogueAssetNodeType::Start );
    builder.add( kBranch, DialogueAssetNodeType::Branch )._condition = "hasKye";
    builder.add( kLeft, DialogueAssetNodeType::Dialogue )._text      = "yes";
    builder.add( kRight, DialogueAssetNodeType::Dialogue )._text     = "no";
    builder.connect( kStart, kBranch );
    builder.connectBranch( kBranch, true, kLeft );
    builder.connectBranch( kBranch, false, kRight );

    GameObject runnerOwner;
    DialogueRunnerComponent runner{ runnerOwner };
    runner.setGraph( builder._asset );
    SW_EXPECT_FALSE( runner.startDialogue() );
}

/** @brief [DialogueRunnerTest] 행동: 알림을 내고 등록된 동작을 부른다. 값이 없으면 1, 0 은 지우기다. 모르는 동작 · 숫자가 아닌 값 · 선언되지 않은 플래그는 로드 오류이고 그래프는 비어 있다 */
SW_TEST_CASE( DialogueRunnerTest, ActionsSetFlags )
{
    SW_EXPECT_LOG( "GameAction.Invalid" );
    SW_EXPECT_LOG( "DialogueRunnerComponent.DialogueRunnerNoValidNodes" );
    SW_EXPECT_LOG( "DeclaredNameRegistry.Undeclared" ); // flag.set(dialogueNeverDeclared) — 플래그 칸(`FlagName`)의 읽기가 표와 대조한다
    test::TestRunner::declareTestFlags( { "plain", "count", "gone", "odd" } );
    DialogueGraphBuilder builder;
    (void)builder.add( kStart, DialogueAssetNodeType::Start );
    builder.add( 10, DialogueAssetNodeType::Action )._actionCommand = "flag.set(plain)";
    builder.add( 11, DialogueAssetNodeType::Action )._actionCommand = "flag.set(count, 5)";
    builder.add( 12, DialogueAssetNodeType::Action )._actionCommand = "flag.set(gone, 0)";
    builder.add( 13, DialogueAssetNodeType::Action )._actionCommand = "flag.add(odd)";
    builder.add( 14, DialogueAssetNodeType::Action )._actionCommand = "event(play_sound)";
    (void)builder.add( kEnd, DialogueAssetNodeType::End );
    builder.connect( kStart, 10 );
    builder.connect( 10, 11 );
    builder.connect( 11, 12 );
    builder.connect( 12, 13 );
    builder.connect( 13, 14 );
    builder.connect( 14, kEnd );

    GameObject runnerOwner;
    DialogueRunnerComponent runner{ runnerOwner };
    DialogueTestState           testState;
    testState.attach( runner );
    GameFlags flags;
    flags.setFlag( sw::test::TestRunner::declareTestFlag( "gone" ) );
    runner.setFlags( &flags );
    runner.setGraph( builder._asset );
    SW_REQUIRE_TRUE( runner.startDialogue() );

    SW_EXPECT_EQUAL( size_t( 5 ), testState._listEvent.size() );
    SW_EXPECT_EQUAL( 1, flags.getFlag( sw::test::TestRunner::declareTestFlag( "plain" ) ) );
    SW_EXPECT_EQUAL( 5, flags.getFlag( sw::test::TestRunner::declareTestFlag( "count" ) ) );
    SW_EXPECT_FALSE( flags.hasFlag( sw::test::TestRunner::declareTestFlag( "gone" ) ) );
    SW_EXPECT_EQUAL( 1, flags.getFlag( sw::test::TestRunner::declareTestFlag( "odd" ) ) );
    SW_EXPECT_TRUE( runner.getState() == DialogueRunnerState::Finished );

    for ( const utf8* pBad : { "flag.set(odd, abc)", "no.such.action", "flag.set(dialogueNeverDeclared)" } )
    {
        DialogueGraphBuilder bad;
        (void)bad.add( kStart, DialogueAssetNodeType::Start );
        bad.add( 10, DialogueAssetNodeType::Action )._actionCommand = pBad;
        bad.connect( kStart, 10 );
        GameObject rejectedOwner;
        DialogueRunnerComponent rejected{ rejectedOwner };
        rejected.setGraph( bad._asset );
        SW_EXPECT_FALSE( rejected.startDialogue() );
    }
}

/** @brief [DialogueRunnerTest] 행동 핸들러가 대화를 멈추면 뒤의 노드를 실행하지 않는다 */
SW_TEST_CASE( DialogueRunnerTest, HandlerMayStopDuringAction )
{
    DialogueGraphBuilder builder;
    (void)builder.add( kStart, DialogueAssetNodeType::Start );
    builder.add( kAction, DialogueAssetNodeType::Action )._actionCommand = "event(cut)";
    builder.add( kLine, DialogueAssetNodeType::Dialogue )._text          = "never";
    builder.connect( kStart, kAction );
    builder.connect( kAction, kLine );

    GameObject runnerOwner;
    DialogueRunnerComponent runner{ runnerOwner };
    DialogueTestState           testState;
    testState.attach( runner );
    testState._stopOnEventCount = 1;
    runner.setGraph( builder._asset );
    SW_REQUIRE_TRUE( runner.startDialogue() );
    SW_EXPECT_TRUE( runner.getState() == DialogueRunnerState::Idle );
    SW_EXPECT_TRUE( testState._listLine.empty() );
}

/** @brief [DialogueRunnerTest] 줄 핸들러가 바로 다음으로 넘겨도 받은 글은 그대로다 */
SW_TEST_CASE( DialogueRunnerTest, HandlerMayAdvanceDuringLine )
{
    GameObject runnerOwner;
    DialogueRunnerComponent runner{ runnerOwner };
    DialogueTestState           testState;
    testState.attach( runner );
    testState._bAdvanceOnLine = SW_TRUE;
    runner.setGraph( makeConversation() );
    SW_REQUIRE_TRUE( runner.startDialogue() );
    SW_EXPECT_TRUE( runner.getState() == DialogueRunnerState::WaitingForChoice );
    SW_REQUIRE_EQUAL( size_t( 2 ), testState._listLine.size() );
    SW_EXPECT_EQUAL( string( "after:Hello" ), testState._listLine[1] );
}

/** @brief [DialogueRunnerTest] 끊긴 그래프 · 순환 · 빈 그래프는 멈춘 채 남지 않는다 */
SW_TEST_CASE( DialogueRunnerTest, BrokenGraphsFinish )
{
    SW_EXPECT_LOG( "DialogueRunnerComponent.DialogueRunnerNoValidNodes" );
    SW_EXPECT_LOG( "DialogueRunnerComponent.NodeNotFoundGraph" );
    SW_EXPECT_LOG( "DialogueRunnerComponent.DialogueRunnerCyclicNodeTransition" );

    GameObject emptyOwner;
    DialogueRunnerComponent empty{ emptyOwner };
    SW_EXPECT_FALSE( empty.startDialogue() );

    GameObject runnerOwner;
    DialogueRunnerComponent runner{ runnerOwner };
    DialogueTestState           testState;
    testState.attach( runner );
    runner.setGraph( makeConversation() );
    SW_REQUIRE_TRUE( runner.startDialogue( 999 ) ); // 없는 노드
    SW_EXPECT_TRUE( runner.getState() == DialogueRunnerState::Finished );

    DialogueGraphBuilder loop;
    (void)loop.add( kStart, DialogueAssetNodeType::Start );
    loop.add( 10, DialogueAssetNodeType::Action )._actionCommand = "event(a)";
    loop.add( 11, DialogueAssetNodeType::Action )._actionCommand = "event(b)";
    loop.connect( kStart, 10 );
    loop.connect( 10, 11 );
    loop.connect( 11, 10 );
    runner.setGraph( loop._asset );
    SW_REQUIRE_TRUE( runner.startDialogue() );
    SW_EXPECT_TRUE( runner.getState() == DialogueRunnerState::Finished );
}

/** @brief [DialogueRunnerTest] 멈추면 지금 글이 비고 끝 알림은 대화 중일 때만 한 번 나간다 */
SW_TEST_CASE( DialogueRunnerTest, StopClearsAndNotifiesOnce )
{
    GameObject runnerOwner;
    DialogueRunnerComponent runner{ runnerOwner };
    DialogueTestState           testState;
    testState.attach( runner );
    runner.setGraph( makeConversation() );
    runner.stopDialogue();
    SW_EXPECT_EQUAL( 0, testState._finishCount );

    SW_REQUIRE_TRUE( runner.startDialogue() );
    runner.stopDialogue();
    SW_EXPECT_EQUAL( 1, testState._finishCount );
    SW_EXPECT_TRUE( runner.getCurrentText().empty() );
    SW_EXPECT_EQUAL( 0u, runner.getCurrentNodeID() );
    runner.stopDialogue();
    SW_EXPECT_EQUAL( 1, testState._finishCount );
}

/**
 * @brief [DialogueRunnerTest] 화자는 그래프의 화자 id 이고, 씬 오브젝트는 러너의 화자 표가 정한다 — 오브젝트 이름이 화자 이름과 달라도 묶인 것이 화자다
 * @details 이름으로 찾던 모양(에디터 대사 미리보기)이 다시 생기지 않게, 미리보기도 이 표로 오브젝트를 돌려주고 다른 그래프의 러너는 응하지 않는지 본다.
 */
SW_TEST_CASE( DialogueRunnerTest, SpeakerSlotBindsTheGameObject )
{
    GameObjectManager        manager;
    GameObject*              pObject = manager.createGameObject( hashed_string( "Villager_03" ) ); // 화자 표시 이름(Elder)과 다른 오브젝트 이름
    GameObject*              pOwner  = manager.createGameObject( hashed_string( "Talk" ) );
    DialogueRunnerComponent* pRunner = pOwner->addComponent<DialogueRunnerComponent>();
    SW_REQUIRE_NOT_NULL( pRunner );
    pRunner->setGraph( makeConversation() );
    pRunner->_graphPath = string( "game/test/elder.dialogue.xml" );
    SW_EXPECT_NULL( pRunner->findSpeakerObject( 1 ) ); // 묶이지 않았다 — 이름 "Elder" 로 찾지 않는다

    pRunner->setSpeakerObject( 1, pObject->getHandle() );
    SW_EXPECT_TRUE( pRunner->findSpeakerObject( 1 ) == pObject );
    SW_REQUIRE_TRUE( pRunner->startDialogue() );
    SW_EXPECT_EQUAL( 1u, pRunner->getCurrentSpeakerID() );
    SW_EXPECT_EQUAL( string( "Elder" ), pRunner->getCurrentSpeaker() );

    const GameObjectHandle previewed = pRunner->previewLine( "game/test/elder.dialogue.xml", 1, "Hi" );
    SW_EXPECT_TRUE( previewed == pObject->getHandle() );
    SW_EXPECT_EQUAL( string( "Elder" ), pRunner->getCurrentSpeaker() );
    SW_EXPECT_FALSE( pRunner->previewLine( "game/test/other.dialogue.xml", 1, "Hi" ).isValid() );

    pRunner->setSpeakerObject( 1, GameObjectHandle{} );
    SW_EXPECT_NULL( pRunner->findSpeakerObject( 1 ) );
}

/** @brief [DialogueRunnerTest] 자막을 올리는 러너는 다음 줄에서 앞 줄을 내리고, 멈추면(건너뛰기) 지금 줄도 내린다 — 읽기 시간만큼 남지 않는다 */
SW_TEST_CASE( DialogueRunnerTest, SubtitleLineFollowsTheDialogue )
{
    GameObject runnerOwner;
    DialogueRunnerComponent runner{ runnerOwner };
    RecordingSubtitleSink   sink;
    runner._bPostSubtitles = true;
    runner.setSubtitleSink( &sink );
    runner.setGraph( makeConversation() );

    SW_REQUIRE_TRUE( runner.startDialogue() );
    SW_REQUIRE_EQUAL( size_t( 1 ), sink._listShown.size() );
    SW_EXPECT_EQUAL( uint32( 1 ), sink._listShown[0] );
    SW_REQUIRE_TRUE( runner.advance() ); // 선택지 — 줄을 내리지 않는다(물음과 함께 보인다)
    SW_REQUIRE_TRUE( runner.selectChoice( 0 ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), sink._listShown.size() ); // 새 줄이 앞 줄을 바꿨다
    SW_EXPECT_EQUAL( uint32( 2 ), sink._listShown[0] );

    runner.stopDialogue();
    SW_EXPECT_TRUE( sink._listShown.empty() );
}

/** @brief [DialogueRunnerTest] 지금 줄과 선택지는 키로 남는다 — 대화 중에 언어를 바꿔도 보이는 쪽이 새 언어로 푼다(옛 코드는 노드에 들어설 때의 언어로 굳었다) */
SW_TEST_CASE( DialogueRunnerTest, CurrentLineStaysAKey )
{
    DialogueGraphBuilder builder;
    (void)builder.add( kStart, DialogueAssetNodeType::Start );
    DialogueAssetNode& ask = builder.add( kChoice, DialogueAssetNodeType::Choice );
    ask._text              = "Talk.Where";
    ask._listChoice        = { "Talk.Left" };
    builder.connect( kStart, kChoice );
    GameObject runnerOwner;
    DialogueRunnerComponent runner{ runnerOwner };
    runner.setGraph( builder._asset );
    SW_REQUIRE_TRUE( runner.startDialogue() );

    LocalizationSubsystem localization;
    localization.setString( "en", hashed_string( "Talk.Where" ), "Where?" );
    localization.setString( "ko", hashed_string( "Talk.Where" ), "어디로?" );
    localization.setString( "ko", hashed_string( "Talk.Left" ), "왼쪽" );
    SW_REQUIRE_TRUE( localization.setCurrentLanguage( "en" ) );
    SW_EXPECT_EQUAL( string( "Where?" ), LocalizedText::resolve( &localization, runner.getCurrentText() ) );
    SW_REQUIRE_TRUE( localization.setCurrentLanguage( "ko" ) );
    SW_EXPECT_EQUAL( string( "어디로?" ), LocalizedText::resolve( &localization, runner.getCurrentText() ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), runner.getCurrentChoices().size() );
    SW_EXPECT_EQUAL( string( "왼쪽" ), LocalizedText::resolve( &localization, runner.getCurrentChoices()[0] ) );
}

/** @brief [DialogueRunnerTest] HUD 가 읽는 타자 글은 보인 글자 수 · 언어가 바뀌면 따라온다. 다 나온 줄은 더 긴 언어로 바꿔도 잘리지 않는다 */
SW_TEST_CASE( DialogueRunnerTest, RevealedTextFollowsProgressAndLanguage )
{
    LocalizationSubsystem* const pLocalization = GameInstanceSubsystem::findSubsystem<LocalizationSubsystem>();
    SW_REQUIRE_TRUE( pLocalization != nullptr );
    LocalizationSubsystem& localization = *pLocalization;
    const string           previousLanguage{ localization.getCurrentLanguage() };
    localization.setString( "en", hashed_string( "RevealTest.Line" ), "Longer line" );
    localization.setString( "ko", hashed_string( "RevealTest.Line" ), "짧은 줄" );
    SW_REQUIRE_TRUE( localization.setCurrentLanguage( "ko" ) );

    DialogueGraphBuilder builder;
    (void)builder.add( kStart, DialogueAssetNodeType::Start );
    builder.add( kLine, DialogueAssetNodeType::Dialogue )._text = "RevealTest.Line";
    builder.connect( kStart, kLine );
    GameObject              runnerOwner;
    DialogueRunnerComponent runner{ runnerOwner };
    runner.setGraph( builder._asset );
    SW_REQUIRE_TRUE( runner.startDialogue() );
    SW_EXPECT_EQUAL( string{}, runner.getRevealedText() );
    DialogueRunnerComponentTestAccess::update( runner, GameSeconds{ 0.11f } ); // 해설 30 글자/초 — 3 글자
    SW_EXPECT_EQUAL( string( "짧은 " ), runner.getRevealedText() );
    DialogueRunnerComponentTestAccess::update( runner, GameSeconds{ 100.0f } );
    SW_EXPECT_EQUAL( string( "짧은 줄" ), runner.getRevealedText() );
    SW_REQUIRE_TRUE( localization.setCurrentLanguage( "en" ) );
    SW_EXPECT_EQUAL( string( "Longer line" ), runner.getRevealedText() );
    (void)localization.setCurrentLanguage( previousLanguage ); // 앞 언어는 이미 쓰던 것이다
}

/** @brief [DialogueRunnerTest] 대화의 진행은 상태로 남는다 — 선택을 기다리던 대화를 되살리면 같은 물음에서 고르고 이어 가며, 그 노드가 없는 그래프면 처음 상태로 선다 */
SW_TEST_CASE( DialogueRunnerTest, ProgressSurvivesRestore )
{
    GameObjectManager        manager;
    DialogueRunnerComponent* pRunner = manager.createGameObject( hashed_string( "Talk" ) )->addComponent<DialogueRunnerComponent>();
    pRunner->setGraph( makeConversation() );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pRunner->startDialogue() );
    SW_REQUIRE_TRUE( pRunner->advance() );
    SW_REQUIRE_TRUE( pRunner->getState() == DialogueRunnerState::WaitingForChoice );
    Archive archive;
    pRunner->writeState( archive );
    vector<uint8> bytes;
    archive.writeData( bytes );

    GameObjectManager        restoredManager;
    DialogueRunnerComponent* pRestored = restoredManager.createGameObject( hashed_string( "Talk" ) )->addComponent<DialogueRunnerComponent>();
    pRestored->setGraph( makeConversation() );
    ComponentStateCodec::restoreComponent( *pRestored, vector<uint8>( bytes ) ); // 시작 전에 받은 것은 시작할 때 적용한다
    SW_EXPECT_TRUE( pRestored->getState() == DialogueRunnerState::Idle );
    restoredManager.beginPlay();
    SW_EXPECT_TRUE( pRestored->getState() == DialogueRunnerState::WaitingForChoice );
    SW_EXPECT_EQUAL( string( "Where?" ), pRestored->getCurrentText() );
    SW_EXPECT_EQUAL( size_t( 2 ), pRestored->getCurrentChoices().size() );
    SW_REQUIRE_TRUE( pRestored->selectChoice( 0 ) );
    SW_EXPECT_EQUAL( string( "Went left" ), pRestored->getCurrentText() );

    DialogueGraphBuilder other;
    (void)other.add( kStart, DialogueAssetNodeType::Start );
    DialogueRunnerComponent* pOther = restoredManager.createGameObject( hashed_string( "Other" ) )->addComponent<DialogueRunnerComponent>();
    pOther->setGraph( other._asset );
    restoredManager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_LOG( "ComponentStateCodec.SavedStateUnreadable" );
    ComponentStateCodec::restoreComponent( *pOther, std::move( bytes ) );
    SW_EXPECT_TRUE( pOther->getState() == DialogueRunnerState::Idle );
    manager.endPlay();
    restoredManager.endPlay();
}

/** @brief [DialogueRunnerTest] Auto 는 보통 줄만 넘기고 증언 문장에서는 사람을 기다린다(증언은 고리라 저절로 넘기면 끝나지 않는다) */
SW_TEST_CASE( DialogueRunnerTest, AutoWaitsOnTestimony )
{
    GameObject runnerOwner;
    DialogueRunnerComponent runner{ runnerOwner };
    runner.setGraph( makeTestimony() );
    SW_REQUIRE_TRUE( runner.setPlaybackMode( "Auto" ) );
    SW_REQUIRE_TRUE( runner.startDialogue() );
    for ( int32 step = 0; step < 10; ++step )
    {
        DialogueRunnerComponentTestAccess::update( runner, GameSeconds{ 100.0f } ); // 한 번에 타자 출력이 끝나거나 자동 지연이 지난다
    }
    SW_EXPECT_EQUAL( kFirst, runner.getCurrentNodeID() );
}

/** @brief [DialogueRunnerTest] 제한 시간이 없는 선택은 시간이 지나도 확정되지 않고, 제한 시간이 있는 선택은 침묵으로 적힌다 */
SW_TEST_CASE( DialogueRunnerTest, OnlyTimedChoiceFallsSilent )
{
    GameObject runnerOwner;
    DialogueRunnerComponent runner{ runnerOwner };
    DialogueGraphAsset      graph = makeConversation();
    runner.setGraph( graph );
    SW_REQUIRE_TRUE( runner.startDialogue( kChoice ) );
    DialogueRunnerComponentTestAccess::update( runner, GameSeconds{ 100.0f } );
    DialogueRunnerComponentTestAccess::update( runner, GameSeconds{ 100.0f } );
    SW_EXPECT_TRUE( runner.getState() == DialogueRunnerState::WaitingForChoice );
    SW_EXPECT_EQUAL( 0, runner.getRecord().computeStats()._silentCount );

    for ( DialogueAssetNode& node : graph._listNode )
    {
        if ( node._id == kChoice )
            node._timeLimit = Duration::fromSeconds( 1.0 );
    }
    graph._listLink.push_back( DialogueAssetLink{ 100, DialogueGraphAsset::encodeOutputPin( kChoice ), DialogueGraphAsset::encodeInputPin( kLeft ) } );
    runner.setGraph( graph );
    SW_REQUIRE_TRUE( runner.startDialogue( kChoice ) );
    DialogueRunnerComponentTestAccess::update( runner, GameSeconds{ 100.0f } ); // 타자 출력 — 제한 시간은 아직 흐르지 않는다
    DialogueRunnerComponentTestAccess::update( runner, GameSeconds{ 100.0f } );
    SW_EXPECT_EQUAL( kLeft, runner.getCurrentNodeID() );
    SW_EXPECT_EQUAL( 1, runner.getRecord().computeStats()._silentCount );
}

/** @brief [DialogueRunnerTest] 추궁 · 되돌리기 · 제시: 틀린 증거는 신뢰를 잃고, 맞는 증거는 제시 핀으로 간다. 신뢰가 다 닳으면 게임 오버 노드다 */
SW_TEST_CASE( DialogueRunnerTest, TestimonyPressPresentAndTrust )
{
    GameObject runnerOwner;
    DialogueRunnerComponent runner{ runnerOwner };
    runner.setGraph( makeTestimony() );
    SW_REQUIRE_TRUE( runner.startDialogue() );
    SW_EXPECT_FALSE( runner.press() ); // 증언이 아닌 줄
    SW_REQUIRE_TRUE( runner.advance() );
    SW_REQUIRE_TRUE( runner.advance() );
    SW_REQUIRE_EQUAL( kFirst, runner.getCurrentNodeID() );

    SW_REQUIRE_TRUE( runner.press() );
    SW_EXPECT_EQUAL( kPressed, runner.getCurrentNodeID() );
    SW_REQUIRE_TRUE( runner.advance() );
    SW_REQUIRE_EQUAL( kSecond, runner.getCurrentNodeID() );
    SW_REQUIRE_TRUE( runner.rewind() );
    SW_EXPECT_EQUAL( kFirst, runner.getCurrentNodeID() );
    SW_REQUIRE_TRUE( runner.advance() );

    SW_EXPECT_FALSE( runner.present( "nothing" ) ); // 가지지 않은 증거는 벌이 없다
    SW_EXPECT_EQUAL( 2, runner.getTrust() );
    SW_EXPECT_FALSE( runner.present( "lantern" ) );
    SW_EXPECT_EQUAL( 1, runner.getTrust() );
    SW_REQUIRE_TRUE( runner.present( "receipt" ) );
    SW_EXPECT_EQUAL( kBroken, runner.getCurrentNodeID() );

    SW_REQUIRE_TRUE( runner.startDialogue( kSecond ) ); // 새 시도는 신뢰를 되돌린다
    SW_EXPECT_EQUAL( 2, runner.getTrust() );
    SW_EXPECT_FALSE( runner.present( "lantern" ) );
    SW_EXPECT_FALSE( runner.present( "lantern" ) );
    SW_EXPECT_EQUAL( 0, runner.getTrust() );
    SW_EXPECT_EQUAL( kGameOver, runner.getCurrentNodeID() );
}

/** @brief [DialogueRunnerTest] 증언 대조: 붙잡은 문장과 어긋나는 문장을 맞대면 제시 핀으로 가고, 어긋나지 않는 짝은 신뢰를 잃는다 */
SW_TEST_CASE( DialogueRunnerTest, ContrastingConflictStatements )
{
    constexpr uint32   kThird = 14;
    DialogueGraphAsset asset  = makeTestimony();
    DialogueAssetNode  third{};
    third._id        = kThird;
    third._type      = DialogueAssetNodeType::Statement;
    third._text      = "The window was lit";
    third._conflictNode = kFirst;
    asset._listNode.push_back( third );
    asset._listLink.push_back( DialogueAssetLink{ 100, DialogueGraphAsset::encodePin( kThird, DialogueGraphAsset::kPinOffsetOut ), DialogueGraphAsset::encodeInputPin( kFirst ) } );
    asset._listLink.push_back( DialogueAssetLink{ 101, DialogueGraphAsset::encodePin( kThird, DialogueGraphAsset::kPinOffsetPresent ), DialogueGraphAsset::encodeInputPin( kBroken ) } );

    GameObject              runnerOwner;
    DialogueRunnerComponent runner{ runnerOwner };
    runner.setGraph( std::move( asset ) );
    SW_REQUIRE_TRUE( runner.startDialogue( kFirst ) );
    SW_EXPECT_FALSE( runner.presentContradiction() ); // 붙잡은 것이 없으면 벌이 없다
    SW_REQUIRE_TRUE( runner.mark() );
    SW_EXPECT_FALSE( runner.presentContradiction() ); // 같은 문장
    SW_EXPECT_EQUAL( 2, runner.getTrust() );
    SW_REQUIRE_TRUE( runner.advance() );
    SW_EXPECT_FALSE( runner.presentContradiction() ); // 어긋나지 않는 짝
    SW_EXPECT_EQUAL( 1, runner.getTrust() );

    SW_REQUIRE_TRUE( runner.startDialogue( kThird ) );
    SW_EXPECT_EQUAL( 0u, runner.getRecord().getMarkedStatement() ); // 새 시도는 붙잡은 것을 놓는다
    SW_REQUIRE_TRUE( runner.mark() );
    SW_REQUIRE_TRUE( runner.advance() );
    SW_REQUIRE_EQUAL( kFirst, runner.getCurrentNodeID() );
    SW_REQUIRE_TRUE( runner.presentContradiction() ); // 붙잡은 쪽이 어긋남을 가진 경우
    SW_EXPECT_EQUAL( kBroken, runner.getCurrentNodeID() );
    SW_EXPECT_EQUAL( 0u, runner.getRecord().getMarkedStatement() );
}

/** @brief [DialogueRunnerTest] 능력치가 오르지 않은 판정은 다시 굴리지 않고 앞 결과를 쓴다 */
SW_TEST_CASE( DialogueRunnerTest, CheckIsNotRerolledAtSameSkill )
{
    DialogueGraphBuilder builder;
    (void)builder.add( kStart, DialogueAssetNodeType::Start );
    builder.add( kBranch, DialogueAssetNodeType::Check )._checkDifficulty = 10;
    builder.add( kLeft, DialogueAssetNodeType::Dialogue )._text           = "pass";
    builder.add( kRight, DialogueAssetNodeType::Dialogue )._text          = "fail";
    builder.connect( kStart, kBranch );
    builder.connectBranch( kBranch, true, kLeft );
    builder.connectBranch( kBranch, false, kRight );

    GameObject runnerOwner;
    DialogueRunnerComponent runner{ runnerOwner };
    runner.setGraph( builder._asset );
    SW_REQUIRE_TRUE( runner.startDialogue() );
    const uint32 firstResult = runner.getCurrentNodeID();
    for ( int32 attempt = 0; attempt < 8; ++attempt )
    {
        SW_REQUIRE_TRUE( runner.startDialogue() );
        SW_EXPECT_EQUAL( firstResult, runner.getCurrentNodeID() );
    }
    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( runner.getRecord().getChecks().size() ) );
}

/** @brief [DialogueRunnerTest] 줄의 표정은 보이는 동안만 걸린다 — 다음 줄 · 대화 멈춤이 되돌리고 저장 복원이 다시 건다 */
SW_TEST_CASE( DialogueRunnerTest, ExpressionFollowsTheShownLine )
{
    shared_ptr<FacialRig> pRig = make_shared<FacialRig>();
    SW_REQUIRE_TRUE( pRig->loadFromDetachedText( R"(<FacialRig><_listExpression><FacialPose _name="Happy"><_listTarget><FacialTargetWeight _target="smile" _weight="1"/></_listTarget></FacialPose></_listExpression></FacialRig>)",
                                                 "DialogueRunnerTest" ) );
    DialogueGraphBuilder builder;
    (void)builder.add( kStart, DialogueAssetNodeType::Start );
    DialogueAssetNode& smile = builder.add( kLine, DialogueAssetNodeType::Dialogue );
    smile._speaker           = 1;
    smile._expression        = hashed_string( "Happy" );
    builder.add( kLeft, DialogueAssetNodeType::Dialogue )._speaker = 1;
    builder._asset._listSpeaker.push_back( DialogueSpeaker{ "Elder", 1 } );
    builder.connect( kStart, kLine );
    builder.connect( kLine, kLeft );

    GameObjectManager         manager;
    GameObject*               pHead = manager.createGameObject( hashed_string( "Head" ) );
    SW_REQUIRE_NOT_NULL( pHead->addComponent<SkeletalMeshComponent>() );
    FacialAnimationComponent* pFace = pHead->addComponent<FacialAnimationComponent>();
    pFace->setFacialRig( std::move( pRig ) );
    DialogueRunnerComponent* pRunner = manager.createGameObject( hashed_string( "Talk" ) )->addComponent<DialogueRunnerComponent>();
    pRunner->setGraph( builder._asset );
    pRunner->setSpeakerObject( 1, pHead->getHandle() );
    manager.beginPlay();
    const vector<float32>& listWeight = test::ReflectedFieldRead::readReference<vector<float32>>( *pFace, "_listExpressionWeight" );
    SW_REQUIRE_EQUAL( size_t( 1 ), listWeight.size() );

    SW_REQUIRE_TRUE( pRunner->startDialogue() );
    SW_EXPECT_EQUAL( 1.0f, listWeight[0] );
    Archive archive;
    pRunner->writeState( archive );
    vector<uint8> bytes;
    archive.writeData( bytes );

    SW_REQUIRE_TRUE( pRunner->advance() ); // 표정 없는 다음 줄
    SW_EXPECT_EQUAL( 0.0f, listWeight[0] );
    ComponentStateCodec::restoreComponent( *pRunner, std::move( bytes ) );
    SW_EXPECT_EQUAL( 1.0f, listWeight[0] );
    pRunner->stopDialogue();
    SW_EXPECT_EQUAL( 0.0f, listWeight[0] );
    manager.endPlay();
}

/** @brief [DialogueRunnerTest] 얼굴 없는 화자의 음성은 다음 줄 · 대화 끝에 멈춘다 */
SW_TEST_CASE( DialogueRunnerTest, NarrationStopsWithItsLine )
{
    RecordingSoundPlayer player;
    SubsystemCollection  scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed<ISoundPlayer>( &player ) );
    game::ScopedGameScope scopedScope( scope );
    DialogueGraphBuilder  builder;
    (void)builder.add( kStart, DialogueAssetNodeType::Start );
    builder.add( kLine, DialogueAssetNodeType::Dialogue )._voice = AssetRef<AudioPlayableAsset>{ "dev/engine/audio/line.wav" };
    (void)builder.add( kLeft, DialogueAssetNodeType::Dialogue );
    builder.connect( kStart, kLine );
    builder.connect( kLine, kLeft );

    GameObjectManager        manager;
    DialogueRunnerComponent* pRunner = manager.createGameObject( hashed_string( "Talk" ) )->addComponent<DialogueRunnerComponent>();
    pRunner->setGraph( builder._asset );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pRunner->startDialogue() );
    SW_EXPECT_EQUAL( 1ull, player.getPlayCount() );
    SW_EXPECT_EQUAL( size_t( 0 ), player.getStopped().size() );
    SW_REQUIRE_TRUE( pRunner->advance() );
    SW_EXPECT_EQUAL( size_t( 1 ), player.getStopped().size() );

    SW_REQUIRE_TRUE( pRunner->startDialogue() );
    Archive archive;
    pRunner->writeState( archive );
    vector<uint8> bytes;
    archive.writeData( bytes );
    ComponentStateCodec::restoreComponent( *pRunner, std::move( bytes ) ); // 복원은 음성을 멈추고 다시 내지 않는다
    SW_EXPECT_EQUAL( 2ull, player.getPlayCount() );
    SW_EXPECT_EQUAL( size_t( 2 ), player.getStopped().size() );
    manager.endPlay();
}

/** @brief [DialogueRunnerTest] `dialogue.start` 동작은 이름이 가리킨 러너의 대화를 연다. 말하는 중이면 끊지 않고, 러너가 없는 이름은 오류다 */
SW_TEST_CASE( DialogueRunnerTest, StartActionOpensTheNamedDialogue )
{
    SW_EXPECT_LOG( "DialogueActions.NoRunner" );
    GameObjectManager              manager;
    DialogueRunnerComponent* const pRunner = manager.createGameObject( hashed_string( "Elder" ) )->addComponent<DialogueRunnerComponent>();
    TriggerComponent* const        pSwitch = manager.createGameObject( hashed_string( "Switch" ) )->addComponent<TriggerComponent>();
    GameObject* const              pPlayer = manager.createGameObject( hashed_string( "Player" ) );
    SW_REQUIRE_NOT_NULL( pRunner );
    SW_REQUIRE_NOT_NULL( pSwitch );
    pRunner->setGraph( makeConversation() );
    TriggerComponentTestAccess::setOnce( *pSwitch, false );
    SW_REQUIRE_TRUE( pSwitch->setEnterActions( "dialogue.start(Elder)" ) );
    SW_EXPECT_TRUE( pSwitch->activate( pPlayer ) );
    SW_EXPECT_TRUE( pRunner->getState() == DialogueRunnerState::ShowingDialogue );
    SW_EXPECT_EQUAL( kLine, pRunner->getCurrentNodeID() );
    SW_REQUIRE_TRUE( pRunner->advance() );
    SW_EXPECT_FALSE( pSwitch->activate( pPlayer ) );
    SW_EXPECT_EQUAL( kChoice, pRunner->getCurrentNodeID() );

    SW_REQUIRE_TRUE( pSwitch->setEnterActions( "dialogue.start(Player)" ) );
    SW_EXPECT_FALSE( pSwitch->activate( pPlayer ) );
}

SW_TEST_FILE_END()
