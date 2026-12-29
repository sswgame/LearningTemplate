#include "pch.h"

#include "Editor/Base/Workspace/Undo/CommandStack.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Quest/Model/QuestFlowEditModel.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestQuestFlowEditModel )

// QuestFlowEditModelTest — 퀘스트 흐름 편집 모델: 다음 단계 · 선택지 잇기, 단계 더하기와 빼기(가리키던 흐름을 다음 단계로 잇는다), 되돌아가는 흐름의 걸음 수, 재도전 표시와 정책을 한 단계로.
// 명령마다 실행 → 되돌리기 한 단계를 보고, 고친 원문을 런타임(`QuestCatalog`)으로 다시 읽어 같은 값인지 본다(데이터 왕복). 원문의 주석은 남는다.

using namespace sw;
using namespace sw::editor;

namespace
{
    constexpr UndoBufferLimit kTestLimit{ 64, 1u << 20 }; ///< 테스트마다 새로 만드는 되돌리기 스택의 한도

    /** @brief 퀘스트 둘. 앞 퀘스트는 talk → bring → done 이고 talk 의 선택지 하나가 refuse 로 간다. bring 의 선택지 하나는 talk 로 되돌아간다. */
    constexpr const utf8* kQuestXML = "<QuestCatalog>\n"
                                      "  <Quest id=\"herbs\">\n"
                                      "    <!-- 첫 단계 -->\n"
                                      "    <Stage id=\"talk\" next=\"bring\" text=\"Talk\" time=\"30\"><Objective type=\"Talk\" target=\"sprout\"/><Branch choice=\"no\" next=\"refuse\"/></Stage>\n"
                                      "    <Stage id=\"bring\" next=\"done\"><Branch choice=\"again\" next=\"talk\"/></Stage>\n"
                                      "    <Stage id=\"done\" complete=\"true\"/>\n"
                                      "    <Stage id=\"refuse\" fail=\"true\"/>\n"
                                      "  </Quest>\n"
                                      "  <Quest id=\"weeds\" retry=\"Delayed\" retryDelay=\"3\">\n"
                                      "    <Stage id=\"weed\" next=\"done\"/>\n"
                                      "    <Stage id=\"done\" complete=\"true\"/>\n"
                                      "  </Quest>\n"
                                      "</QuestCatalog>\n";

    constexpr uint32 kHerbs       = 0;
    constexpr uint32 kSecondQuest = 1;
    constexpr uint32 kTalk        = 0;
    constexpr uint32 kBring       = 1;
    constexpr uint32 kDone        = 2;
    constexpr uint32 kRefuse      = 3;
} // namespace

// 행은 런타임이 읽은 값이고 흐름은 번호로 풀린다. 되돌아가는 흐름이 있어도 걸음 수는 처음 닿은 값이다.
SW_TEST_CASE( QuestFlowEditModelTest, RowsComeFromTheRuntime )
{
    CommandStack       modelStack{ kTestLimit };
    QuestFlowEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kQuestXML ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), model.getQuestRows().size() );
    SW_REQUIRE_EQUAL( size_t( 4 ), model.getQuestRows()[kHerbs]._listStage.size() );

    const QuestFlowEditModel::StageRow* pTalk = model.findStage( kHerbs, kTalk );
    SW_REQUIRE_NOT_NULL( pTalk );
    SW_EXPECT_EQUAL( string( "Talk" ), pTalk->_text );
    SW_EXPECT_NEAR( 30.0f, pTalk->_timeLimit, 1.0e-4f );
    SW_REQUIRE_EQUAL( size_t( 1 ), pTalk->_listObjective.size() );
    SW_EXPECT_EQUAL( string( "Talk sprout x1" ), pTalk->_listObjective[0] );
    SW_EXPECT_TRUE( pTalk->_next == optional<uint32>{ kBring } );
    SW_REQUIRE_EQUAL( size_t( 1 ), pTalk->_listBranch.size() );
    SW_EXPECT_TRUE( pTalk->_listBranch[0]._next == optional<uint32>{ kRefuse } );

    SW_EXPECT_EQUAL( 0, pTalk->_depth );
    SW_EXPECT_EQUAL( 1, model.findStage( kHerbs, kBring )->_depth );
    SW_EXPECT_EQUAL( 2, model.findStage( kHerbs, kDone )->_depth );
    SW_EXPECT_EQUAL( 1, model.findStage( kHerbs, kRefuse )->_depth );
    SW_EXPECT_TRUE( model.findStage( kHerbs, kRefuse )->_bFail );
    SW_EXPECT_TRUE( model.findStage( kHerbs, 9 ) == nullptr );
}

// 새 단계는 완료 단계로 서서 아직 닿지 않고, 이으면 닿는다. 단계마다 되돌아온다.
SW_TEST_CASE( QuestFlowEditModelTest, AddedStageIsReachedOnceLinked )
{
    CommandStack       modelStack{ kTestLimit };
    QuestFlowEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kQuestXML ) );

    const optional<uint32> added = model.addStage( kHerbs );
    SW_REQUIRE_TRUE( added.has_value() );
    SW_EXPECT_FALSE( model.findStage( kHerbs, *added )->_bReachable );
    SW_REQUIRE_TRUE( model.setNext( kHerbs, *added, kDone ) );
    SW_REQUIRE_TRUE( model.setStageComplete( kHerbs, *added, false ) );
    SW_REQUIRE_TRUE( model.setNext( kHerbs, kBring, *added ) );
    SW_EXPECT_TRUE( model.findStage( kHerbs, *added )->_bReachable );
    SW_EXPECT_EQUAL( 2, model.findStage( kHerbs, *added )->_depth );
    SW_EXPECT_EQUAL( 3, model.findStage( kHerbs, kDone )->_depth );
    SW_EXPECT_FALSE( model.setNext( kHerbs, kBring, *added ) );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "<!-- 첫 단계 -->" ) != string::npos );

    QuestCatalog reloaded;
    SW_REQUIRE_TRUE( reloaded.loadFromDetachedText( model.getDocument().getText(), "QuestFlowEditModelTest" ) );
    const QuestDef* pQuest = reloaded.find( hashed_string( "herbs" ) );
    SW_REQUIRE_NOT_NULL( pQuest );
    SW_REQUIRE_NOT_NULL( pQuest->findStage( hashed_string( "bring" ) ) );
    SW_EXPECT_TRUE( pQuest->findStage( hashed_string( "bring" ) )->_nextStage == hashed_string( "stage5" ) );

    for ( int32 step = 0; step < 4; ++step )
    {
        SW_REQUIRE_TRUE( modelStack.undo() );
    }
    SW_EXPECT_EQUAL( string( kQuestXML ), model.getDocument().getText() );
    SW_EXPECT_FALSE( modelStack.undo() );
}

// 단계를 빼면 그것을 가리키던 다음 단계 · 선택지가 뺀 단계의 다음으로 이어지고, 되돌리기 한 단계로 모두 돌아온다. 다음이 없는 단계로 가던 선택지는 함께 빠진다.
SW_TEST_CASE( QuestFlowEditModelTest, RemovingAStageRelinksTheFlow )
{
    CommandStack       modelStack{ kTestLimit };
    QuestFlowEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kQuestXML ) );

    SW_REQUIRE_TRUE( model.removeStages( kHerbs, { kBring } ) );
    SW_REQUIRE_EQUAL( size_t( 3 ), model.getQuestRows()[kHerbs]._listStage.size() );
    SW_EXPECT_TRUE( model.findStage( kHerbs, kTalk )->_next == optional<uint32>{ 1 } ); // done 이 한 칸 당겨졌다
    SW_EXPECT_EQUAL( string( "done" ), model.findStage( kHerbs, 1 )->_id );
    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_EQUAL( string( kQuestXML ), model.getDocument().getText() );

    SW_REQUIRE_TRUE( model.removeStages( kHerbs, { kRefuse } ) );
    SW_EXPECT_TRUE( model.findStage( kHerbs, kTalk )->_listBranch.empty() );
    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_EQUAL( string( kQuestXML ), model.getDocument().getText() );
}

// 이어진 단계 둘을 한 번에 빼면 흐름이 둘을 건너뛰어 남는 단계로 이어진다. 흐름 여럿을 빼는 것도 한 단계다.
SW_TEST_CASE( QuestFlowEditModelTest, RemovingSeveralIsOneStep )
{
    CommandStack       modelStack{ kTestLimit };
    QuestFlowEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kQuestXML ) );

    const optional<uint32> added = model.addStage( kHerbs );
    SW_REQUIRE_TRUE( added.has_value() );
    SW_REQUIRE_TRUE( model.setNext( kHerbs, *added, kDone ) );
    SW_REQUIRE_TRUE( model.setNext( kHerbs, kBring, *added ) );
    const string before = model.getDocument().getText();
    SW_REQUIRE_TRUE( model.removeStages( kHerbs, { kBring, *added } ) );
    SW_REQUIRE_EQUAL( size_t( 3 ), model.getQuestRows()[kHerbs]._listStage.size() );
    SW_EXPECT_TRUE( model.findStage( kHerbs, kTalk )->_next == optional<uint32>{ 1 } ); // talk → bring → stage5 → done 이 talk → done 이 됐다
    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_EQUAL( before, model.getDocument().getText() );

    SW_EXPECT_FALSE( model.removeLinks( kHerbs, {
                                                    QuestFlowEditModel::Link{kTalk,       0},
                                                    QuestFlowEditModel::Link{kDone, nullopt}
    } ) ); // done 은 나가는 흐름이 없다
    SW_REQUIRE_TRUE( model.removeLinks( kHerbs, {
                                                    QuestFlowEditModel::Link{ kTalk, 0},
                                                    QuestFlowEditModel::Link{kBring, 0}
    } ) );
    SW_EXPECT_TRUE( model.findStage( kHerbs, kTalk )->_listBranch.empty() );
    SW_EXPECT_TRUE( model.findStage( kHerbs, kBring )->_listBranch.empty() );
    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_EQUAL( before, model.getDocument().getText() );
}

// 끝나지 못하는 단계가 남는 편집은 로더가 거절한다 — 원문은 그대로고 이유가 남는다.
SW_TEST_CASE( QuestFlowEditModelTest, DeadEndsAreRefused )
{
    CommandStack       modelStack{ kTestLimit };
    QuestFlowEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kQuestXML ) );

    SW_EXPECT_LOG( "QuestCatalog.QuestStageDeadEnd" ); // 틀린 후보를 로더가 읽어 보며 내는 경고가 이 테스트가 보려는 판정이다
    SW_EXPECT_FALSE( model.removeLinks( kSecondQuest, {
                                                          QuestFlowEditModel::Link{ 0, nullopt }
    } ) );
    SW_EXPECT_FALSE( model.getDocument().getError().empty() );
    SW_EXPECT_FALSE( model.removeStages( kSecondQuest, { 1 } ) );
    SW_EXPECT_EQUAL( string( kQuestXML ), model.getDocument().getText() );
    SW_EXPECT_FALSE( modelStack.undo() );
}

// 선택지는 겹치지 않는 이름으로 더해지고, 갈 단계와 이름을 고치고 뺀다.
SW_TEST_CASE( QuestFlowEditModelTest, BranchesRoundTrip )
{
    CommandStack       modelStack{ kTestLimit };
    QuestFlowEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kQuestXML ) );

    SW_REQUIRE_TRUE( model.addBranch( kHerbs, kTalk, kDone ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), model.findStage( kHerbs, kTalk )->_listBranch.size() );
    SW_EXPECT_EQUAL( string( "choice2" ), model.findStage( kHerbs, kTalk )->_listBranch[1]._choice );
    SW_REQUIRE_TRUE( model.setBranchNext( kHerbs, kTalk, 1, kBring ) );
    SW_EXPECT_TRUE( model.findStage( kHerbs, kTalk )->_listBranch[1]._next == optional<uint32>{ kBring } );
    SW_REQUIRE_TRUE( model.setBranchChoice( kHerbs, kTalk, 1, "hurry" ) );
    SW_REQUIRE_TRUE( model.removeLinks( kHerbs, {
                                                    QuestFlowEditModel::Link{ kTalk, 0 }
    } ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), model.findStage( kHerbs, kTalk )->_listBranch.size() );
    SW_EXPECT_EQUAL( string( "hurry" ), model.findStage( kHerbs, kTalk )->_listBranch[0]._choice );
    SW_EXPECT_FALSE( model.removeLinks( kHerbs, {
                                                    QuestFlowEditModel::Link{ kTalk, 5 }
    } ) );
}

// 첫 재도전 표시는 퀘스트의 정책까지, 마지막 표시를 끄면 정책을 빼는 것까지 한 단계다. 기다리는 정책이었으면 그 시간도 함께 빠진다.
SW_TEST_CASE( QuestFlowEditModelTest, CheckpointCarriesTheRetryPolicy )
{
    CommandStack       modelStack{ kTestLimit };
    QuestFlowEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kQuestXML ) );

    SW_REQUIRE_TRUE( model.setStageCheckpoint( kSecondQuest, 0, true ) );
    SW_EXPECT_TRUE( model.findStage( kSecondQuest, 0 )->_bCheckpoint );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "<Quest id=\"weeds\" retry=\"Checkpoint\">" ) != string::npos );
    SW_EXPECT_FALSE( model.setStageCheckpoint( kSecondQuest, 0, true ) );
    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_EQUAL( string( kQuestXML ), model.getDocument().getText() );

    SW_REQUIRE_TRUE( model.setStageCheckpoint( kHerbs, kBring, true ) );
    SW_REQUIRE_TRUE( model.setStageCheckpoint( kHerbs, kTalk, true ) );
    SW_REQUIRE_TRUE( model.setStageCheckpoint( kHerbs, kBring, false ) );
    SW_EXPECT_TRUE( model.getQuestRows()[kHerbs]._retryPolicy == QuestRetryPolicy::Checkpoint );
    SW_REQUIRE_TRUE( model.setStageCheckpoint( kHerbs, kTalk, false ) );
    SW_EXPECT_EQUAL( string( kQuestXML ), model.getDocument().getText() );

    // 하나뿐인 표시가 있는 단계를 빼면 정책도 함께 빠지고, 다른 표시가 남으면 정책도 남는다
    SW_REQUIRE_TRUE( model.setStageCheckpoint( kHerbs, kBring, true ) );
    const string oneCheckpoint = model.getDocument().getText();
    SW_REQUIRE_TRUE( model.removeStages( kHerbs, { kBring } ) );
    SW_EXPECT_TRUE( model.getQuestRows()[kHerbs]._retryPolicy == QuestRetryPolicy::Immediate );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "<Quest id=\"herbs\">" ) != string::npos );
    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_EQUAL( oneCheckpoint, model.getDocument().getText() );
    SW_REQUIRE_TRUE( model.setStageCheckpoint( kHerbs, kTalk, true ) );
    SW_REQUIRE_TRUE( model.removeStages( kHerbs, { kBring } ) );
    SW_EXPECT_TRUE( model.getQuestRows()[kHerbs]._retryPolicy == QuestRetryPolicy::Checkpoint );
}

SW_TEST_FILE_END()
