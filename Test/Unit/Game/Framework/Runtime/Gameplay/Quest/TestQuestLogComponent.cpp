// QuestLogComponentTest — 일지 주인이 "game" 채널의 쓰러짐 · 상호작용 완료 · 연출 신호를 구독해, 자기가 조종하는 폰이 한 것만 Defeat(대상 태그) · Interact(이름) · Cue(신호 이름)로 세는지 본다(nogpu, 헤드리스).
#include "pch.h"

#include "Core/Event/EventDispatcherSubsystem.h"
#include "Core/File/FileUtil.h"
#include "Core/String/Name/TagID.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"
#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Flow/GameEventUtil.h"
#include "Game/Framework/Runtime/Base/Trigger/TriggerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Controller/PlayerControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityEventData.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickCueEvent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/IInteractionAuthority.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLogComponent.h"

#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Game/Framework/Runtime/Base/Trigger/TriggerComponentTestAccess.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestQuestLogComponent )

using namespace sw;

namespace
{
    constexpr const utf8* kQuestXML = R"(<QuestCatalog>
  <Quest id="hunt"><Stage id="kill" next="end"><Objective type="Defeat" tag="Enemy.Wolf" count="2"/></Stage><Stage id="end" complete="true"/></Quest>
  <Quest id="scare"><Stage id="enter" next="end"><Objective type="Cue" target="Cue.Scare"/></Stage><Stage id="end" complete="true"/></Quest>
  <Quest id="shrine"><Stage id="pray" next="end"><Objective type="Interact" target="pray"/></Stage><Stage id="end" complete="true"/></Quest>
</QuestCatalog>)";
} // namespace

/**
 * @brief [QuestLogComponentTest] 자기 폰이 쓰러뜨린 태그 맞는 대상 · 자기 폰의 상호작용만 센다 — 다른 폰이 한 일과 태그가 다른 대상은 세지 않는다
 */
SW_TEST_CASE( QuestLogComponentTest, CountsOnlyWhatItsOwnPawnDid )
{
    SW_EXPECT_LOG( "Control.AxisActionNotInInputMap" ); // 기본 폰의 Look 축이 빈 입력 맵에 없다 — 이 테스트는 퀘스트 세기만 본다
    EventDispatcherSubsystem dispatcher;
    SubsystemCollection      scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed<EventDispatcherSubsystem>( &dispatcher ) );
    game::ScopedGameScope scopedScope( scope );

    const TagID enemyTag = "Enemy.Wolf"_tag; // 쓰러뜨림 목표의 대상은 선언된 태그여야 카탈로그가 읽힌다
    QuestCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kQuestXML, "QuestLogComponentTest" ) );

    GameObjectManager          manager;
    GameObject*                pController = manager.createGameObject( hashed_string( "Controller" ) );
    QuestLogComponent*         pQuests     = pController->addComponent<QuestLogComponent>();
    PlayerControllerComponent* pPlayer     = pController->addComponent<PlayerControllerComponent>();
    GameObject*                pPawnObject = manager.createGameObject( hashed_string( "Pawn" ) );
    PawnComponent*             pPawn       = pPawnObject->addComponent<PawnComponent>();
    GameObject*                pStranger   = manager.createGameObject( hashed_string( "Stranger" ) ); // 조종자 없는 몸(다른 플레이어 · AI 자리)
    GameObject*                pEnemy      = manager.createGameObject( hashed_string( "Enemy" ) );
    GameObject*                pAnimal     = manager.createGameObject( hashed_string( "Animal" ) );
    pEnemy->addTag( enemyTag );
    pAnimal->addTag( "Animal.Deer"_tag );
    SW_REQUIRE_TRUE( pQuests->initialize( catalog ) == GameStateInitResult::Fresh );
    manager.beginPlay();
    pPlayer->possess( *pPawn );
    QuestLog& log = pQuests->requireQuestLog();
    SW_REQUIRE_TRUE( log.start( hashed_string( "hunt" ), 1 ) == QuestStartResult::Ok );
    SW_REQUIRE_TRUE( log.start( hashed_string( "shrine" ), 1 ) == QuestStartResult::Ok );
    SW_REQUIRE_TRUE( log.start( hashed_string( "scare" ), 1 ) == QuestStartResult::Ok );

    AbilityOwnerDiedEvent died;
    died._target     = pEnemy->getHandle();
    died._instigator = pStranger->getHandle();
    GameEventUtil::send( died ); // 남이 쓰러뜨렸다 — 세지 않는다
    died._target     = pAnimal->getHandle();
    died._instigator = pPawnObject->getHandle();
    GameEventUtil::send( died ); // 태그가 다른 대상 — 세지 않는다
    died._target = pEnemy->getHandle();
    GameEventUtil::send( died );
    SW_EXPECT_TRUE( log.getStatus( hashed_string( "hunt" ) ) == QuestStatus::Active ); // 2 마리 중 1
    GameEventUtil::send( died );
    SW_EXPECT_TRUE( log.getStatus( hashed_string( "hunt" ) ) == QuestStatus::Completed );

    InteractionCompletedEvent completed;
    completed._request._interactor  = pStranger->getHandle();
    completed._request._interaction = hashed_string( "pray" );
    GameEventUtil::send( completed ); // 남이 했다 — 세지 않는다
    SW_EXPECT_TRUE( log.getStatus( hashed_string( "shrine" ) ) == QuestStatus::Active );
    completed._request._interactor = pPawnObject->getHandle();
    GameEventUtil::send( completed );
    SW_EXPECT_TRUE( log.getStatus( hashed_string( "shrine" ) ) == QuestStatus::Completed );

    GimmickCueEvent cue;
    cue._cue    = hashed_string( "Cue.Scare" );
    cue._target = pStranger->getHandle();
    GameEventUtil::send( cue ); // 남이 트리거에 들어갔다 — 세지 않는다
    cue._target = GameObjectHandle{};
    GameEventUtil::send( cue ); // 부른 쪽이 없는 신호(폭발 · 파괴) — 세지 않는다
    SW_EXPECT_TRUE( log.getStatus( hashed_string( "scare" ) ) == QuestStatus::Active );
    cue._target = pPawnObject->getHandle();
    GameEventUtil::send( cue );
    SW_EXPECT_TRUE( log.getStatus( hashed_string( "scare" ) ) == QuestStatus::Completed );
}

/**
 * @brief [QuestLogComponentTest] 쓰러뜨림 목표의 대상은 태그 칸(`tag`)이고 태그 등록 표에 선언된 태그다 — 오타는 영영 세지 않는 목표가 아니라 카탈로그 읽기 오류다.
 *        이름 칸(`target`)에 적은 쓰러뜨림 목표도 읽기 오류다(이름으로는 세지 않는다).
 */
SW_TEST_CASE( QuestLogComponentTest, DefeatTargetMustBeADeclaredTag )
{
    SW_EXPECT_LOG( "DeclaredNameRegistry.Undeclared" );
    SW_EXPECT_LOG( "XMLFields.ValueUnreadable" ); // 오타 태그는 칸 읽기가 거절한다
    SW_EXPECT_LOG( "QuestCatalog.ObjectiveTargetInvalid" );
    SW_EXPECT_LOG( "QuestCatalog.QuestInvalidFieldsSkipped" ); // 두 파일 모두 그 퀘스트를 넣지 않는다
    QuestCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<QuestCatalog>
  <Quest id="hunt"><Stage id="kill" next="end"><Objective type="Defeat" tag="Enemy.Wolff"/></Stage><Stage id="end" complete="true"/></Quest>
</QuestCatalog>)",
                                                   "QuestLogComponentTest" ) );
    (void)"Enemy.Wolf"_tag;
    QuestCatalog named;
    SW_EXPECT_FALSE( named.loadFromDetachedText( R"(<QuestCatalog>
  <Quest id="hunt"><Stage id="kill" next="end"><Objective type="Defeat" target="Enemy.Wolf"/></Stage><Stage id="end" complete="true"/></Quest>
</QuestCatalog>)",
                                                 "QuestLogComponentTest" ) );
}

/**
 * @brief [QuestLogComponentTest] 태그 대상 목표(`Defeat`)도 월드 목표 마커가 묻는 "열린 목표" 다(`QuestLog::isTagObjectiveOpen` — `QuestObjectiveMarkerComponent` 의 태그 대상).
 *        같은 글자를 이름 대상으로 물으면 열려 있지 않고, 다 세면 닫힌다.
 */
SW_TEST_CASE( QuestLogComponentTest, TagObjectiveIsOpenForTheMarker )
{
    const TagID  enemyTag = "Enemy.Wolf"_tag;
    const TagID  otherTag = "Animal.Deer"_tag;
    QuestCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kQuestXML, "QuestLogComponentTest" ) );
    QuestLog            log{ catalog };
    const hashed_string hunt( "hunt" );
    const hashed_string defeat =QuestObjective::getCountedTypeName( QuestTrackedObjectiveType::Defeat );
    SW_EXPECT_FALSE( log.isTagObjectiveOpen( hunt, defeat, enemyTag ) ); // 받기 전
    SW_REQUIRE_TRUE( log.start( hunt, 1 ) == QuestStartResult::Ok );
    SW_EXPECT_TRUE( log.isTagObjectiveOpen( hunt, defeat, enemyTag ) );
    SW_EXPECT_FALSE( log.isTagObjectiveOpen( hunt, defeat, otherTag ) );
    SW_EXPECT_FALSE( log.isObjectiveOpen( hunt, defeat, hashed_string( "Enemy.Wolf" ) ) ); // 태그 대상은 이름으로 세지 않는다
    (void)log.notifyTag( defeat, enemyTag, 2 );
    SW_EXPECT_FALSE( log.isTagObjectiveOpen( hunt, defeat, enemyTag ) );
}

/** @brief [QuestLogComponentTest] 카탈로그가 다시 읽히면 일지가 진행을 지킨 채 새 판에 묶인다 — 더한 퀘스트를 바로 받을 수 있다 */
SW_TEST_CASE( QuestLogComponentTest, ReloadedCatalogKeepsTheProgress )
{
    (void)"Enemy.Wolf"_tag;
    const test::ScopedScratchDomain domain;
    const string                    id           = test::ScopedScratchDomain::makeID( "reload.quest.xml" ).str();
    const auto                      writeCatalog = [&domain]( string_view xml )
    { return FileUtil::writeFile( domain.makeDiskPath( "reload.quest.xml" ), xml ).has_value(); };
    SW_REQUIRE_TRUE( writeCatalog( kQuestXML ) );
    const SharedAssetRef<QuestCatalog> catalog = SharedAssetCache<QuestCatalog>::load( id );
    SW_REQUIRE_TRUE( catalog != nullptr );

    EventDispatcherSubsystem dispatcher;
    SubsystemCollection      scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed<EventDispatcherSubsystem>( &dispatcher ) );
    game::ScopedGameScope scopedScope( scope );
    GameObjectManager     manager;
    QuestLogComponent*    pQuests = manager.createGameObject( hashed_string( "Controller" ) )->addComponent<QuestLogComponent>();
    SW_REQUIRE_NOT_NULL( pQuests );
    SW_REQUIRE_TRUE( pQuests->initialize( *catalog ) == GameStateInitResult::Fresh );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pQuests->requireQuestLog().start( hashed_string( "hunt" ), 1 ) == QuestStartResult::Ok );
    SW_EXPECT_FALSE( pQuests->requireQuestLog().start(hashed_string( "extra" ), 1 ) == QuestStartResult::Ok );

    SW_REQUIRE_TRUE( writeCatalog( R"(<QuestCatalog>
  <Quest id="hunt"><Stage id="kill" next="end"><Objective type="Defeat" tag="Enemy.Wolf" count="3"/></Stage><Stage id="end" complete="true"/></Quest>
  <Quest id="extra"><Stage id="enter" next="end"><Objective type="Cue" target="Cue.Scare"/></Stage><Stage id="end" complete="true"/></Quest>
</QuestCatalog>)" ) );
    SW_REQUIRE_TRUE( SharedAssetCache<QuestCatalog>::reloadShared( id ) );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_TRUE( pQuests->requireQuestLog().getStatus( hashed_string( "hunt" ) ) == QuestStatus::Active );
    SW_EXPECT_TRUE( pQuests->requireQuestLog().start(hashed_string( "extra" ), 1 ) == QuestStartResult::Ok );
    manager.endPlay();
}

/** @brief [QuestLogComponentTest] `quest.start` 동작은 들어온 폰을 조종하는 플레이어의 일지에 넣는다. 이미 받은 퀘스트 · 일지 없는 몸은 실패이고 모르는 퀘스트는 오류다 */
SW_TEST_CASE( QuestLogComponentTest, StartActionGivesTheQuestToThePlayerOfThePawn )
{
    SW_EXPECT_LOG( "Control.AxisActionNotInInputMap" ); // 기본 폰의 Look 축이 빈 입력 맵에 없다
    SW_EXPECT_LOG( "QuestActions.UnknownQuest" );
    EventDispatcherSubsystem dispatcher;
    SubsystemCollection      scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed<EventDispatcherSubsystem>( &dispatcher ) );
    game::ScopedGameScope scopedScope( scope );
    (void)"Enemy.Wolf"_tag;
    QuestCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kQuestXML, "QuestLogComponentTest" ) );

    GameObjectManager          manager;
    GameObject*                pController = manager.createGameObject( hashed_string( "Controller" ) );
    QuestLogComponent*         pQuests     = pController->addComponent<QuestLogComponent>();
    PlayerControllerComponent* pPlayer     = pController->addComponent<PlayerControllerComponent>();
    GameObject*                pPawnObject = manager.createGameObject( hashed_string( "Pawn" ) );
    PawnComponent*             pPawn       = pPawnObject->addComponent<PawnComponent>();
    GameObject*                pAnimal     = manager.createGameObject( hashed_string( "Animal" ) );
    TriggerComponent*          pBoard      = manager.createGameObject( hashed_string( "Board" ) )->addComponent<TriggerComponent>();
    TriggerComponentTestAccess::setOnce( *pBoard, false );
    SW_REQUIRE_TRUE( pQuests->initialize( catalog ) == GameStateInitResult::Fresh );
    manager.beginPlay();
    pPlayer->possess( *pPawn );

    SW_REQUIRE_TRUE( pBoard->setEnterActions( "quest.start(hunt)" ) );
    SW_EXPECT_FALSE( pBoard->activate( pAnimal ) );
    SW_EXPECT_TRUE( pBoard->activate( pPawnObject ) );
    SW_EXPECT_TRUE( pQuests->requireQuestLog().getStatus( hashed_string( "hunt" ) ) == QuestStatus::Active );
    SW_EXPECT_FALSE( pBoard->activate( pPawnObject ) );
    SW_REQUIRE_TRUE( pBoard->setEnterActions( "quest.start(no_such_quest)" ) );
    SW_EXPECT_FALSE( pBoard->activate( pPawnObject ) );
    manager.endPlay();
}

SW_TEST_FILE_END()
