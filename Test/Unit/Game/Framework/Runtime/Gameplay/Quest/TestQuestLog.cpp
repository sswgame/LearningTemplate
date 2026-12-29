// QuestLogTest — 퀘스트 일지: 받기 조건, 목표 세기(선택 목표 · 개수 정하기), 단계 사슬 · 선택지 · 시간 제한, 저장과 데이터가 바뀐 뒤의 복원, 카탈로그 검사(nogpu).
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Gameplay/Behavior/ActionRegistry.h"
#include "Engine/Gameplay/Behavior/ConditionExpr.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Runtime/Gameplay/Quest/QuestCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLog.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestQuestLog )

using namespace sw;

namespace
{
    constexpr const utf8* kQuestXML = R"(<QuestCatalog>
  <Quest id="intro"><Stage id="talk" next="end"><Objective type="Talk" target="elder"/></Stage><Stage id="end" complete="true"><Reward xp="10"/></Stage></Quest>
  <Quest id="wolves" level="2" requires="intro">
    <Stage id="hunt" next="report">
      <Objective type="Kill" target="wolf" count="2"/>
      <Objective type="Collect" target="pelt" count="3" optional="true"/>
    </Stage>
    <Stage id="report"><Objective type="Talk" target="elder"/><Branch choice="spare" next="mercy"/><Branch choice="kill" next="blood"/></Stage>
    <Stage id="mercy" complete="true"><Reward xp="100"><Item item="ring" count="1"/></Reward></Stage>
    <Stage id="blood" fail="true"/>
  </Quest>
  <Quest id="daily" repeatable="true"><Stage id="work" next="end"><Objective type="Work" target="field"/></Stage><Stage id="end" complete="true"/></Quest>
  <Quest id="timed"><Stage id="run" time="5" next="end"><Objective type="Reach" target="gate"/></Stage><Stage id="end" complete="true"/></Quest>
  <Quest id="chain"><Stage id="a" next="b"/><Stage id="b" next="c"/><Stage id="c" complete="true"/></Quest>
  <Quest id="loop"><Stage id="a" next="b"/><Stage id="b" next="a"/></Quest>
  <Quest id="gather"><Stage id="get" next="end"><Objective type="Have" target="herb" count="3"/></Stage><Stage id="end" complete="true"/></Quest>
</QuestCatalog>)";

    /** @brief 같은 id 의 단계 구성을 바꾼 데이터입니다. 저장 뒤 콘텐츠가 바뀐 경우를 봅니다. */
    constexpr const utf8* kChangedQuestXML = R"(<QuestCatalog>
  <Quest id="wolves">
    <Stage id="hunt" next="done">
      <Objective type="Kill" target="wolf" count="1"/>
      <Objective type="Kill" target="bear" count="1"/>
      <Objective type="Kill" target="boar" count="1"/>
      <Objective type="Kill" target="fox" count="1"/>
    </Stage>
    <Stage id="done" complete="true"/>
  </Quest>
  <Quest id="gather"><Stage id="other" complete="true"/></Quest>
</QuestCatalog>)";

    struct QuestLogTest
    {
        QuestCatalog _catalog;
        QuestLog     _log;

        QuestLogTest()
            : _catalog{}
            , _log{ _catalog }
        {
            SW_REQUIRE_TRUE( _catalog.loadFromDetachedText( kQuestXML, "QuestLogTest" ) );
        }

        int32 countEvents( QuestEvent::Type type )
        {
            int32 count = 0;
            for ( const QuestEvent& event : _log.takeEvents() )
            {
                count += event._type == type ? 1 : 0;
            }
            return count;
        }

        void finishIntro()
        {
            SW_REQUIRE_TRUE( _log.start( "intro", 1 ) == QuestStartResult::Ok );
            (void)_log.notify( "Talk", "elder" );
            SW_REQUIRE_TRUE( _log.getStatus( "intro" ) == QuestStatus::Completed );
        }
    };

    /** @brief 보상 동작이 다른 퀘스트를 시작하는 데이터입니다. 앞의 셋으로 진행 목록의 첫 용량(4)을 채워 giver 의 보상이 목록을 다시 할당하게 한다. */
    constexpr const utf8* kRewardStartsQuestXML = R"(<QuestCatalog>
  <Quest id="first"><Stage id="wait" next="done"><Objective type="Talk" target="a"/></Stage><Stage id="done" complete="true"/></Quest>
  <Quest id="second"><Stage id="wait" next="done"><Objective type="Talk" target="b"/></Stage><Stage id="done" complete="true"/></Quest>
  <Quest id="third"><Stage id="wait" next="done"><Objective type="Talk" target="c"/></Stage><Stage id="done" complete="true"/></Quest>
  <Quest id="giver"><Stage id="give" next="done"/><Stage id="done" complete="true"><Reward><Action call="test.questlog.startreceiver"/></Reward></Stage></Quest>
  <Quest id="receiver"><Stage id="got" complete="true"/></Quest>
</QuestCatalog>)";

    /** @brief 재도전 정책마다 하나씩입니다. `once` 의 실패 동작은 `receiver` 를 시작합니다. */
    constexpr const utf8* kRetryQuestXML = R"(<QuestCatalog>
  <Quest id="once" retry="Never"><Stage id="a" next="b"><Objective type="Talk" target="x"/></Stage><Stage id="b" complete="true"/>
    <Failure><Action call="test.questlog.startreceiver"/></Failure></Quest>
  <Quest id="receiver"><Stage id="got" complete="true"/></Quest>
  <Quest id="sorry" requiresFailed="once"><Stage id="a" next="b"><Objective type="Talk" target="y"/></Stage><Stage id="b" complete="true"/></Quest>
  <Quest id="later" retry="Delayed" retryDelay="3"><Stage id="a" next="b" time="2"><Objective type="Talk" target="z"/></Stage><Stage id="b" complete="true"/></Quest>
  <Quest id="steps" retry="Checkpoint">
    <Stage id="first" next="second"><Objective type="Talk" target="elder"/></Stage>
    <Stage id="second" next="done" checkpoint="true"><Objective type="Talk" target="w"/></Stage>
    <Stage id="done" complete="true"/>
  </Quest>
</QuestCatalog>)";

    struct QuestLogTestSlot
    {
        using Type                      = QuestLog;
        static constexpr uint32 kSlotID = 0x51544C47u;
    };

    struct XQuestLogTestUtil
    {
        static ActionResult runStartReceiver( ActionContext& context, const EmptyParams& /*params*/ )
        {
            QuestLog* pLog = context._world.find<QuestLogTestSlot>();
            return pLog != nullptr && pLog->start( "receiver", 1 ) == QuestStartResult::Ok ? ActionResult::Succeeded : ActionResult::Failed;
        }
    };

    SW_GAME_ACTION( QuestLogTestStartReceiver, "test.questlog.startreceiver", EmptyParams, &XQuestLogTestUtil::runStartReceiver );
} // namespace

/** @brief [QuestLogTest] 받기 조건: 모르는 퀘스트 · 선행 · 레벨 · 진행 중 · 이미 끝냄. 반복 퀘스트는 다시 받는다 */
SW_TEST_CASE_F( QuestLogTest, StartRules )
{
    SW_EXPECT_TRUE( _log.start( "nothing", 9 ) == QuestStartResult::UnknownQuest );
    SW_EXPECT_TRUE( _log.start( "wolves", 9 ) == QuestStartResult::RequirementMissing );
    finishIntro();
    SW_EXPECT_TRUE( _log.start( "wolves", 1 ) == QuestStartResult::LevelTooLow );
    SW_EXPECT_TRUE( _log.start( "wolves", 2 ) == QuestStartResult::Ok );
    SW_EXPECT_TRUE( _log.start( "wolves", 2 ) == QuestStartResult::AlreadyActive );
    SW_EXPECT_TRUE( _log.start( "intro", 1 ) == QuestStartResult::AlreadyDone );

    SW_REQUIRE_TRUE( _log.start( "daily", 1 ) == QuestStartResult::Ok );
    (void)_log.notify( "Work", "field" );
    SW_REQUIRE_TRUE( _log.getStatus( "daily" ) == QuestStatus::Completed );
    SW_REQUIRE_TRUE( _log.start( "daily", 1 ) == QuestStartResult::Ok );
    (void)_log.notify( "Work", "field" );
    SW_EXPECT_EQUAL( 2, _log.findProgress( "daily" )->_completedCount );

    vector<hashed_string> listActive;
    _log.collectActive( listActive );
    SW_REQUIRE_EQUAL( size_t( 1 ), listActive.size() );
    SW_EXPECT_TRUE( listActive[0] == hashed_string( "wolves" ) );
}

/** @brief [QuestLogTest] 목표: 맞는 종류 · 대상만 세고 목표 수를 넘지 않는다. 필수를 다 하면 선택 목표가 남아도 넘어간다. 0 이하를 알리면 아무 일도 없다 */
SW_TEST_CASE_F( QuestLogTest, ObjectivesCountAndAdvance )
{
    finishIntro();
    SW_REQUIRE_TRUE( _log.start( "wolves", 2 ) == QuestStartResult::Ok );
    (void)countEvents( QuestEvent::Type::Started );

    SW_EXPECT_EQUAL( 0, _log.notify( "Kill", "bear" ) );
    SW_EXPECT_EQUAL( 0, _log.notify( "Kill", "wolf", 0 ) );
    SW_EXPECT_EQUAL( 0, _log.notify( "Kill", "wolf", -5 ) );
    SW_EXPECT_TRUE( _log.isObjectiveOpen( "wolves", "Kill", "wolf" ) );
    SW_EXPECT_FALSE( _log.isObjectiveOpen( "wolves", "Kill", "bear" ) );

    SW_EXPECT_EQUAL( 1, _log.notify( "Collect", "pelt" ) ); // 선택 목표는 세되 넘기지 않는다
    SW_EXPECT_EQUAL( 1, _log.notify( "Kill", "wolf" ) );
    SW_EXPECT_TRUE( _log.findCurrentStage( "wolves" )->_id == hashed_string( "hunt" ) );
    SW_EXPECT_EQUAL( 1, _log.notify( "Kill", "wolf", 99 ) );
    SW_EXPECT_TRUE( _log.findCurrentStage( "wolves" )->_id == hashed_string( "report" ) );
    SW_EXPECT_FALSE( _log.isObjectiveOpen( "wolves", "Kill", "wolf" ) ); // 지나간 단계이다
}

/** @brief [QuestLogTest] 개수 정하기: 줄어들 수 있고 범위로 잘린다. 같은 값이면 바뀐 목표가 없다 */
SW_TEST_CASE_F( QuestLogTest, NotifyCountSetsAbsolute )
{
    SW_REQUIRE_TRUE( _log.start( "gather", 1 ) == QuestStartResult::Ok );
    SW_EXPECT_EQUAL( 1, _log.notifyCount( "Have", "herb", 2 ) );
    SW_EXPECT_EQUAL( 2, _log.findProgress( "gather" )->_listCount[0] );
    SW_EXPECT_EQUAL( 0, _log.notifyCount( "Have", "herb", 2 ) );
    SW_EXPECT_EQUAL( 1, _log.notifyCount( "Have", "herb", -3 ) );
    SW_EXPECT_EQUAL( 0, _log.findProgress( "gather" )->_listCount[0] );
    SW_EXPECT_EQUAL( 1, _log.notifyCount( "Have", "herb", 50 ) );
    SW_EXPECT_TRUE( _log.getStatus( "gather" ) == QuestStatus::Completed );
}

/** @brief [QuestLogTest] 이미 센 목표에 int32 끝값을 더해도 넘치지 않고 목표 수에서 멈춘다(미니게임 보상은 결과 값을 int32 끝값까지 알린다) */
SW_TEST_CASE_F( QuestLogTest, ExtremeNotifyAmountClampsWithoutOverflow )
{
    SW_REQUIRE_TRUE( _log.start( "gather", 1 ) == QuestStartResult::Ok );
    SW_EXPECT_EQUAL( 1, _log.notify( "Have", "herb", 1 ) );
    SW_EXPECT_EQUAL( 1, _log.notify( "Have", "herb", MathUtil::kMaxInt32 ) );
    SW_EXPECT_TRUE( _log.getStatus( "gather" ) == QuestStatus::Completed );
}

/** @brief [QuestLogTest] 선택지: 목표를 다 하면 기다리고 그동안 세지 않는다. 없는 선택은 거절하고, 고른 갈래의 보상과 결말을 따른다 */
SW_TEST_CASE_F( QuestLogTest, BranchesWaitForChoice )
{
    finishIntro();
    SW_REQUIRE_TRUE( _log.start( "wolves", 2 ) == QuestStartResult::Ok );
    SW_EXPECT_FALSE( _log.choose( "wolves", "spare" ) ); // 아직 기다리지 않는다
    (void)_log.notify( "Kill", "wolf", 2 );
    (void)_log.notify( "Talk", "elder" );
    SW_EXPECT_EQUAL( SW_TRUE, _log.findProgress( "wolves" )->_bAwaitingChoice );
    SW_EXPECT_FALSE( _log.isObjectiveOpen( "wolves", "Talk", "elder" ) );
    SW_EXPECT_FALSE( _log.choose( "wolves", "nothing" ) );

    (void)_log.takeEvents(); // 고르기 전 알림은 보지 않는다
    SW_REQUIRE_TRUE( _log.choose( "wolves", "spare" ) );
    SW_EXPECT_TRUE( _log.getStatus( "wolves" ) == QuestStatus::Completed );

    bool bSawReward = false;
    for ( const QuestEvent& event : _log.takeEvents() )
    {
        bSawReward = bSawReward || ( event._type == QuestEvent::Type::StageEntered && event._pReward != nullptr && event._pReward->_items.hasItem( "ring" ) );
    }
    SW_EXPECT_TRUE( bSawReward );
}

/** @brief [QuestLogTest] 빈 카탈로그로 연 일지(허브)는 읽은 진행을 지우지 않고, 선택 대기로 읽은 퀘스트를 고르면 거절한다(정의가 없는데 읽어 멈췄다) */
SW_TEST_CASE_F( QuestLogTest, ChooseWithoutCatalogIsRefused )
{
    finishIntro();
    SW_REQUIRE_TRUE( _log.start( "wolves", 2 ) == QuestStartResult::Ok );
    (void)_log.notify( "Kill", "wolf", 2 );
    (void)_log.notify( "Talk", "elder" );
    SW_REQUIRE_EQUAL( SW_TRUE, _log.findProgress( "wolves" )->_bAwaitingChoice );
    Archive archive;
    _log.writeState( archive );

    QuestLog withoutCatalog{ QuestCatalog::getEmpty() };
    Archive  reading( archive.getData(), archive.getSize() );
    SW_REQUIRE_TRUE( withoutCatalog.readState( reading ) );
    SW_REQUIRE_EQUAL( SW_TRUE, withoutCatalog.findProgress( "wolves" )->_bAwaitingChoice );
    SW_EXPECT_FALSE( withoutCatalog.choose( "wolves", "spare" ) );
    SW_EXPECT_TRUE( withoutCatalog.getStatus( "wolves" ) == QuestStatus::Active );
}

/** @brief [QuestLogTest] 실패 결말 · 시간 제한 · 실패시키기 · 포기: 실패한 퀘스트와 포기한 퀘스트는 다시 받을 수 있다 */
SW_TEST_CASE_F( QuestLogTest, FailAndAbandon )
{
    SW_REQUIRE_TRUE( _log.start( "timed", 1 ) == QuestStartResult::Ok );
    _log.update( 4.0f );
    SW_EXPECT_TRUE( _log.getStatus( "timed" ) == QuestStatus::Active );
    _log.update( 1.0f );
    SW_EXPECT_TRUE( _log.getStatus( "timed" ) == QuestStatus::Failed );
    SW_EXPECT_TRUE( _log.evaluateStart( "timed", 1 ) == QuestStartResult::Ok );

    SW_REQUIRE_TRUE( _log.start( "gather", 1 ) == QuestStartResult::Ok );
    SW_EXPECT_TRUE( _log.fail( "gather" ) );
    SW_EXPECT_FALSE( _log.fail( "gather" ) ); // 이미 진행 중이 아니다
    SW_REQUIRE_TRUE( _log.start( "gather", 1 ) == QuestStartResult::Ok );
    SW_EXPECT_TRUE( _log.abandon( "gather" ) );
    SW_EXPECT_TRUE( _log.getStatus( "gather" ) == QuestStatus::NotStarted );
    SW_EXPECT_FALSE( _log.abandon( "gather" ) );
    SW_EXPECT_FALSE( _log.abandon( "nothing" ) );
}

/**
 * @brief [QuestLogTest] 재도전 정책: 대기 시간 · 체크포인트 · 재도전 불가, 실패 분기, 실패 동작, 저장 왕복
 * @details 변이: 체크포인트를 잊으면 `next` 로 다시 시작해 단계가 `first` 다. 대기를 저장하지 않으면 읽은 직후 다시 받는다.
 */
SW_TEST_CASE( QuestRetryTest, PoliciesDecideHowAFailedQuestStartsAgain )
{
    QuestCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kRetryQuestXML, "QuestRetryTest" ) );
    QuestLog        log{ catalog };
    GameplayContext context;
    context.set<QuestLogTestSlot>( &log );
    log.setActionContext( context );

    SW_EXPECT_TRUE( log.start( "sorry", 1 ) == QuestStartResult::RequirementMissing );

    SW_REQUIRE_TRUE( log.start( "once", 1 ) == QuestStartResult::Ok );
    SW_EXPECT_TRUE( log.fail( "once" ) );
    SW_EXPECT_TRUE( log.evaluateStart( "once", 1 ) == QuestStartResult::RetryForbidden );
    SW_EXPECT_TRUE( log.getStatus( "receiver" ) == QuestStatus::Completed ); // 실패 동작을 불렀다
    SW_EXPECT_TRUE( log.start( "sorry", 1 ) == QuestStartResult::Ok );

    SW_REQUIRE_TRUE( log.start( "later", 1 ) == QuestStartResult::Ok );
    log.update( 2.0f ); // 단계 시간 제한
    SW_EXPECT_TRUE( log.getStatus( "later" ) == QuestStatus::Failed );
    log.update( 2.0f );
    SW_EXPECT_TRUE( log.evaluateStart( "later", 1 ) == QuestStartResult::RetryPending );

    SW_REQUIRE_TRUE( log.start( "steps", 1 ) == QuestStartResult::Ok );
    (void)log.notify( "Talk", "elder" );
    SW_REQUIRE_TRUE( log.findCurrentStage( "steps" )->_id == hashed_string( "second" ) );
    SW_EXPECT_TRUE( log.fail( "steps" ) );

    Archive archive;
    log.writeState( archive );
    QuestLog restored{ catalog };
    Archive  reading( archive.getData(), archive.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_TRUE( restored.evaluateStart( "once", 1 ) == QuestStartResult::RetryForbidden );
    SW_EXPECT_TRUE( restored.evaluateStart( "later", 1 ) == QuestStartResult::RetryPending );
    restored.update( 1.0f );
    SW_EXPECT_TRUE( restored.start( "later", 1 ) == QuestStartResult::Ok );
    SW_REQUIRE_TRUE( restored.start( "steps", 1 ) == QuestStartResult::Ok );
    SW_EXPECT_TRUE( restored.findCurrentStage( "steps" )->_id == hashed_string( "second" ) );
}

/** @brief [QuestLogTest] 카탈로그 검사: 실패에는 동작만, `retryDelay` 는 `Delayed` 와, 체크포인트 정책은 `checkpoint` 단계와 짝이다 */
SW_TEST_CASE( QuestRetryTest, RejectsMismatchedRetryData )
{
    SW_EXPECT_LOG( "QuestCatalog.FailureRewards" );
    SW_EXPECT_LOG( "QuestCatalog.RetryDelayMismatch" );
    SW_EXPECT_LOG( "QuestCatalog.CheckpointMismatch" );
    SW_EXPECT_LOG( "QuestCatalog.QuestInvalidFieldsSkipped" );

    QuestCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<QuestCatalog>
  <Quest id="pays"><Stage id="a" complete="true"/><Failure xp="1"/></Quest>
  <Quest id="waits" retry="Delayed"><Stage id="a" complete="true"/></Quest>
  <Quest id="marks"><Stage id="a" complete="true" checkpoint="true"/></Quest>
</QuestCatalog>)",
                                                   "QuestRetryTest" ) );
    SW_EXPECT_TRUE( catalog.isEmpty() );
}

/** @brief [QuestLogTest] 목표 없는 단계는 바로 넘어간다. 서로를 가리키는 단계는 멈추지 않고 실패가 된다 */
SW_TEST_CASE_F( QuestLogTest, StageChains )
{
    SW_REQUIRE_TRUE( _log.start( "chain", 1 ) == QuestStartResult::Ok );
    SW_EXPECT_TRUE( _log.getStatus( "chain" ) == QuestStatus::Completed );
    SW_REQUIRE_TRUE( _log.start( "loop", 1 ) == QuestStartResult::Ok );
    SW_EXPECT_TRUE( _log.getStatus( "loop" ) == QuestStatus::Failed );
}

/**
 * @brief [QuestLogTest] 보상 동작이 다른 퀘스트를 시작해 진행 목록이 다시 할당돼도 단계를 넘기던 퀘스트는 끝까지 간다
 * @details 변이: 단계 진입이 진행 참조를 보상 뒤에도 그대로 쓰면 놓아 준 버퍼에 써서 giver 가 Completed 로 남지 않는다(ASan 은 heap-use-after-free).
 */
SW_TEST_CASE( QuestLogRewardTest, RewardActionStartingQuestKeepsProgress )
{
    QuestCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kRewardStartsQuestXML, "QuestLogRewardTest" ) );
    QuestLog        log{ catalog };
    GameplayContext context;
    context.set<QuestLogTestSlot>( &log );
    log.setActionContext( context );

    SW_REQUIRE_TRUE( log.start( "first", 1 ) == QuestStartResult::Ok );
    SW_REQUIRE_TRUE( log.start( "second", 1 ) == QuestStartResult::Ok );
    SW_REQUIRE_TRUE( log.start( "third", 1 ) == QuestStartResult::Ok );
    SW_REQUIRE_TRUE( log.start( "giver", 1 ) == QuestStartResult::Ok );

    SW_EXPECT_TRUE( log.getStatus( "receiver" ) == QuestStatus::Completed );
    SW_EXPECT_TRUE( log.getStatus( "giver" ) == QuestStatus::Completed );
    SW_EXPECT_EQUAL( 1, log.findProgress( "giver" )->_completedCount );
    SW_EXPECT_TRUE( log.findProgress( "giver" )->_stageID == hashed_string( "done" ) );
}

/** @brief [QuestLogTest] 저장: 단계 · 개수 · 시간 · 완료 횟수 · 선택 대기가 되돌아오고 알림은 없다 */
SW_TEST_CASE_F( QuestLogTest, StateRoundTrips )
{
    finishIntro();
    SW_REQUIRE_TRUE( _log.start( "wolves", 2 ) == QuestStartResult::Ok );
    (void)_log.notify( "Kill", "wolf" );
    SW_REQUIRE_TRUE( _log.start( "timed", 1 ) == QuestStartResult::Ok );
    _log.update( 2.0f );

    Archive archive;
    _log.writeState( archive );

    QuestLog restored{ _catalog };
    Archive  reading( archive.getData(), archive.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_TRUE( restored.getStatus( "intro" ) == QuestStatus::Completed );
    SW_EXPECT_EQUAL( 1, restored.findProgress( "intro" )->_completedCount );
    SW_EXPECT_EQUAL( 1, restored.findProgress( "wolves" )->_listCount[0] );
    SW_EXPECT_NEAR( 2.0f, restored.findProgress( "timed" )->_stageTime, 1.0e-5f );
    SW_EXPECT_TRUE( restored.takeEvents().empty() );
}

/** @brief [QuestLogTest] 꺼낸 알림은 다시 나오지 않는다 — 걸음마다 꺼내는 쪽이 같은 보상을 되풀이해 주지 않는다 */
SW_TEST_CASE_F( QuestLogTest, TakenEventsDoNotComeBack )
{
    finishIntro();
    SW_EXPECT_FALSE( _log.takeEvents().empty() );
    SW_EXPECT_TRUE( _log.takeEvents().empty() );
    SW_REQUIRE_TRUE( _log.start( "wolves", 2 ) == QuestStartResult::Ok );
    for ( const QuestEvent& event : _log.takeEvents() )
    {
        SW_EXPECT_TRUE( event._questID == hashed_string( "wolves" ) );
    }
}

/** @brief [QuestLogTest] 저장 뒤 데이터가 바뀌어도 열린다: 목표 수가 늘면 세기가 범위를 넘지 않고, 지워진 단계는 실패로 두어 다시 받을 수 있으며, 지워진 퀘스트는 버린다 */
SW_TEST_CASE_F( QuestLogTest, SaveSurvivesChangedData )
{
    SW_EXPECT_LOG( "QuestLog.QuestLogSavedStageNot" );
    SW_EXPECT_LOG( "QuestLog.QuestLogSavedQuestNot" );
    finishIntro();
    SW_REQUIRE_TRUE( _log.start( "wolves", 2 ) == QuestStartResult::Ok );
    (void)_log.notify( "Kill", "wolf", 1 );
    SW_REQUIRE_TRUE( _log.start( "gather", 1 ) == QuestStartResult::Ok );

    Archive archive;
    _log.writeState( archive );

    QuestCatalog changed;
    SW_REQUIRE_TRUE( changed.loadFromDetachedText( kChangedQuestXML, "QuestLogTest" ) );
    QuestLog restored{ changed };
    Archive  reading( archive.getData(), archive.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );

    SW_EXPECT_TRUE( restored.getStatus( "intro" ) == QuestStatus::NotStarted ); // 지워졌다
    const QuestProgress* pWolves = restored.findProgress( "wolves" );
    SW_REQUIRE_TRUE( pWolves != nullptr );
    SW_REQUIRE_EQUAL( size_t( 4 ), pWolves->_listCount.size() );
    SW_EXPECT_EQUAL( 1, pWolves->_listCount[0] );
    SW_EXPECT_EQUAL( 1, restored.notify( "Kill", "fox" ) ); // 저장본에 없던 네 번째 칸이다
    SW_EXPECT_TRUE( restored.getStatus( "gather" ) == QuestStatus::Failed );
    SW_EXPECT_TRUE( restored.evaluateStart( "gather", 1 ) == QuestStartResult::Ok );
}

/** @brief [QuestLogTest] 망가진 저장은 거절하고 있던 일지를 그대로 둔다 */
SW_TEST_CASE_F( QuestLogTest, BrokenSaveIsRefused )
{
    finishIntro();
    Archive archive;
    _log.writeState( archive );
    Archive truncated( archive.getData(), archive.getSize() - 1 );
    SW_EXPECT_FALSE( _log.readState( truncated ) );
    SW_EXPECT_TRUE( _log.getStatus( "intro" ) == QuestStatus::Completed );
}

/** @brief [QuestLogTest] 카탈로그 검사: 없는 단계로 가면 로드가 실패하고(참조 표), 끝나지 못하는 단계는 알리기만 하고, 단계 없는 퀘스트와 같은 id 의 단계는 파일째 거절한다(카탈로그는 전부 아니면 없음) */
SW_TEST_CASE( QuestCatalogTest, ReportsBrokenQuests )
{
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" ); // 다음 단계 · 갈래 둘
    SW_EXPECT_LOG( "QuestCatalog.QuestStageDeadEnd" );
    SW_EXPECT_LOG( "QuestCatalog.QuestNoStages" );
    SW_EXPECT_LOG( "QuestCatalog.QuestDuplicateStage" );
    SW_EXPECT_LOG( "QuestCatalog.QuestInvalidFieldsSkipped" );

    QuestCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<QuestCatalog>
  <Quest id="deadEnd"><Stage id="a"/></Quest>
  <Quest id="empty"/>
  <Quest id="duplicate"><Stage id="a" complete="true"/><Stage id="a" fail="true"/></Quest>
</QuestCatalog>)",
                                                   "QuestLogTest" ) );
    SW_EXPECT_TRUE( catalog.isEmpty() );

    // 끝나지 못하는 단계는 알리기만 하고 퀘스트는 들어간다
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<QuestCatalog><Quest id="deadEnd"><Stage id="a"/></Quest></QuestCatalog>)", "QuestLogTest" ) );
    SW_EXPECT_TRUE( catalog.find( "deadEnd" ) != nullptr );

    // 없는 단계(gone)는 로드 실패다. 카탈로그는 부르기 전 값 그대로다(새 카탈로그에 읽어 옮긴다).
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<QuestCatalog>
  <Quest id="next"><Stage id="a" next="gone"/></Quest>
  <Quest id="branch"><Stage id="a"><Branch choice="x" next="gone"/></Stage></Quest>
</QuestCatalog>)",
                                                   "QuestLogTest" ) );
    SW_EXPECT_TRUE( catalog.find( "next" ) == nullptr );
    SW_EXPECT_TRUE( catalog.find( "deadEnd" ) != nullptr );

    // 한 단계의 같은 선택지 둘은 뒤의 갈래에 닿지 못한다 — 로드 실패다
    SW_EXPECT_LOG( "QuestCatalog.QuestDuplicateChoice" );
    SW_EXPECT_LOG( "QuestCatalog.QuestInvalidFieldsSkipped" );
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<QuestCatalog>
  <Quest id="choice"><Stage id="a"><Branch choice="x" next="b"/><Branch choice="x" next="c"/></Stage><Stage id="b" complete="true"/><Stage id="c" fail="true"/></Quest>
</QuestCatalog>)",
                                                   "QuestLogTest" ) );
    SW_EXPECT_TRUE( catalog.find( "choice" ) == nullptr );
}

SW_TEST_FILE_END()
