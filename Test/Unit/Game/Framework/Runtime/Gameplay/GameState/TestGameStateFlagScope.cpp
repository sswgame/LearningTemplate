// GameStateFlagScopeTest — 플래그의 범위(World · Party · Player): 조건 · 동작 · 진행 플래그 · AI 판단이 고르는 표, 저장 왕복, 넷 클라이언트의 쓰기 거절(nogpu, 에셋 없음).
#include "pch.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/ObjectIDRemap.h"
#include "Engine/Gameplay/Behavior/ConditionExpr.h"
#include "Engine/Gameplay/Behavior/GameActionCall.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"
#include "Game/Framework/Runtime/Base/Trigger/TriggerComponent.h"
#include "Game/Framework/Runtime/Character/AI/BehaviorTreeAsset.h"
#include "Game/Framework/Runtime/Character/Control/Controller/AIControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Controller/PlayerControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Controller/PlayerStateComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/GimmickTriggerComponent.h"
#include "Game/Framework/Runtime/Gameplay/Party/CoopGroupComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/PlayerConditions.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLogComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"
#include "Unit/Engine/Data/Asset/Cache/SharedAssetRefTestAccess.h"
#include "Unit/Engine/Data/Serialization/Inherit/MapDataInheritanceSource.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/SceneNetLinkTestBinding.h"
#include "Unit/Game/Framework/Runtime/Character/AI/BehaviorTreeAssetTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Gimmick/GimmickComponentTestAccess.h"

SW_TEST_FILE_BEGIN( TestGameStateFlagScope )

using namespace sw;

namespace
{
    /** @brief 열린 판 상태와 플레이어 셋을 둔 씬입니다. 0 · 1 은 한 협동 파티에 앉고 2 는 파티가 없습니다. */
    struct FlagScopeFixture
    {
        static constexpr uint32 kPlayerCount = 3;

        const FlagName      _world{ test::TestRunner::declareTestFlag( "flagScopeTest.world" ) };
        const FlagName      _party{ test::TestRunner::declareTestFlag( "flagScopeTest.party", FlagLifetime::Permanent, FlagScope::Party ) };
        const FlagName      _player{ test::TestRunner::declareTestFlag( "flagScopeTest.player", FlagLifetime::Permanent, FlagScope::Player ) };
        GameObjectManager   _manager{};
        GameStateComponent* _pState{ nullptr };
        GameObject*         _pGroupObject{ nullptr };
        GameObject*         _arrPlayer[kPlayerCount]{};

        FlagScopeFixture()
        {
            _pState = _manager.createGameObject( hashed_string( "Town" ) )->addComponent<GameStateComponent>();
            SW_REQUIRE_NOT_NULL( _pState );
            SW_REQUIRE_TRUE( _pState->initialize( GameStateDesc{} ) == GameStateInitResult::Fresh );
            const utf8* const arrName[kPlayerCount] = { "SeatedA", "SeatedB", "Solo" };
            for ( uint32 index = 0; index < kPlayerCount; ++index )
            {
                _arrPlayer[index] = _manager.createGameObject( hashed_string( arrName[index] ) );
                SW_REQUIRE_NOT_NULL( _arrPlayer[index]->addComponent<PlayerStateComponent>() );
            }
            _pGroupObject                    = _manager.createGameObject( hashed_string( "Group" ) );
            CoopGroupComponent* const pGroup = _pGroupObject->addComponent<CoopGroupComponent>();
            SW_REQUIRE_NOT_NULL( pGroup );
            vector<CoopSeatDef> listSeat( 2 );
            listSeat[0]._player                                                          = _arrPlayer[0]->getHandle();
            listSeat[1]._player                                                          = _arrPlayer[1]->getHandle();
            test::ReflectedFieldRead::edit<vector<CoopSeatDef>>( *pGroup, "_listSeatDef" ) = std::move( listSeat );
        }

        /** @brief 플레이어 @p player 의 문맥에서 게임 데이터의 조건식 @p pText 를 평가합니다. */
        bool check( GameObject& player, const utf8* pText ) const
        {
            GameplayContext world;
            PlayerConditions::fill( player, &_manager, world );
            ConditionExpr expr;
            return ConditionExpr::compile( pText, "GameStateFlagScopeTest", expr, GameFlags::makeSubjectNameResolver() ) && expr.evaluate( world );
        }

        /** @brief 플레이어 @p player 의 문맥에서 게임 데이터의 동작 @p pText 를 부릅니다. */
        ActionResult invoke( GameObject& player, const utf8* pText ) const
        {
            GameActionCall call;
            if ( GameActionCall::compileText( pText, "GameStateFlagScopeTest", call ) == false )
                return ActionResult::Failed;
            ActionContext context;
            PlayerConditions::fillForActions( player, &_manager, context._world );
            return call.invoke( context );
        }

        GameFlags& getPlayerFlags( uint32 index ) const { return _arrPlayer[index]->getComponent<PlayerStateComponent>()->getProgressFlags(); }

        /** @brief 협동 파티의 플래그 @p flag 값입니다. */
        int32 getPartyFlag( const FlagName& flag ) const
        {
            const GameFlags* const pFlags = _pState->findOpenFlags( FlagScope::Party, _arrPlayer[0] );
            SW_EXPECT_NOT_NULL( pFlags );
            return pFlags != nullptr ? pFlags->getFlag( flag ) : 0;
        }
    };
} // namespace

/** @brief [GameStateFlagScopeTest] 같은 조건 · 동작이 선언한 범위의 표를 고른다. 월드 플래그는 모두, 파티 플래그는 같은 파티, 개인 플래그는 그 플레이어만 본다 */
SW_TEST_CASE( GameStateFlagScopeTest, DeclaredScopeDecidesWhoSeesTheFlag )
{
    const FlagScopeFixture fixture;
    GameObject&            first  = *fixture._arrPlayer[0];
    GameObject&            second = *fixture._arrPlayer[1];
    GameObject&            solo   = *fixture._arrPlayer[2];
    SW_EXPECT_TRUE( fixture.invoke( first, "flag.set(flagScopeTest.world)" ) == ActionResult::Succeeded );
    SW_EXPECT_TRUE( fixture.invoke( first, "flag.set(flagScopeTest.party)" ) == ActionResult::Succeeded );
    SW_EXPECT_TRUE( fixture.invoke( first, "flag.add(flagScopeTest.player, 2)" ) == ActionResult::Succeeded );

    SW_EXPECT_TRUE( fixture.check( first, "flag(flagScopeTest.world) == 1 && flag(flagScopeTest.party) == 1 && flag(flagScopeTest.player) == 2" ) );
    SW_EXPECT_TRUE( fixture.check( second, "flag(flagScopeTest.world) == 1 && flag(flagScopeTest.party) == 1 && !flag(flagScopeTest.player)" ) );
    SW_EXPECT_TRUE( fixture.check( solo, "flag(flagScopeTest.world) == 1 && !flag(flagScopeTest.party) && !flag(flagScopeTest.player)" ) );

    SW_EXPECT_EQUAL( 1, fixture._pState->getFlags().getFlag( fixture._world ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, fixture._pState->getFlags().getCount() );
    SW_EXPECT_EQUAL( 1, fixture.getPartyFlag( fixture._party ) );
    SW_EXPECT_EQUAL( 2, fixture.getPlayerFlags( 0 ).getFlag( fixture._player ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, fixture.getPlayerFlags( 0 ).getCount() ); // 파티에 앉은 플레이어의 파티 플래그는 개인 표에 없다
}

/** @brief [GameStateFlagScopeTest] 파티가 없는 플레이어의 파티 플래그는 그 플레이어의 몫이고, 다른 파티의 값과 섞이지 않는다 */
SW_TEST_CASE( GameStateFlagScopeTest, PartyFlagWithoutAPartyIsThePlayers )
{
    const FlagScopeFixture fixture;
    SW_EXPECT_TRUE( fixture.invoke( *fixture._arrPlayer[1], "flag.set(flagScopeTest.party)" ) == ActionResult::Succeeded );
    SW_EXPECT_TRUE( fixture.invoke( *fixture._arrPlayer[2], "flag.set(flagScopeTest.party, 5)" ) == ActionResult::Succeeded );
    SW_EXPECT_EQUAL( 1, fixture.getPartyFlag( fixture._party ) );
    SW_EXPECT_EQUAL( 5, fixture.getPlayerFlags( 2 ).getFlag( fixture._party ) );
    SW_EXPECT_TRUE( fixture.check( *fixture._arrPlayer[2], "flag(flagScopeTest.party) == 5" ) );
}

/** @brief [GameStateFlagScopeTest] 폰을 주체로 물어도 플래그는 폰을 쥔 조종자의 몫이다(폰이 바뀌어도 남는다). 주체가 없으면 월드 플래그만 찾힌다 */
SW_TEST_CASE( GameStateFlagScopeTest, PawnFlagsBelongToItsController )
{
    SW_EXPECT_LOG( "Control.AxisActionNotInInputMap" ); // 기본 폰의 Look 축이 빈 입력 맵에 없다
    FlagScopeFixture                 fixture;
    GameObject* const                pPawnObject = fixture._manager.createGameObject( hashed_string( "Pawn" ) );
    PawnComponent* const             pPawn       = pPawnObject->addComponent<PawnComponent>();
    PlayerControllerComponent* const pController = fixture._arrPlayer[2]->addComponent<PlayerControllerComponent>();
    SW_REQUIRE_NOT_NULL( pPawn );
    SW_REQUIRE_NOT_NULL( pController );
    fixture._manager.beginPlay();
    SW_EXPECT_NULL( fixture._pState->findOpenFlags( FlagScope::Player, pPawnObject ) ); // 쥔 플레이어가 없는 폰은 몫이 없다
    pController->possess( *pPawn );
    SW_EXPECT_TRUE( fixture._pState->findOpenFlags( FlagScope::Player, pPawnObject ) == &fixture.getPlayerFlags( 2 ) );

    SW_EXPECT_NULL( fixture._pState->findOpenFlags( FlagScope::Player, nullptr ) );
    SW_EXPECT_NULL( fixture._pState->findOpenFlags( FlagScope::Party, nullptr ) );
    SW_EXPECT_TRUE( fixture._pState->findOpenFlags( FlagScope::World, nullptr ) == &fixture._pState->getFlags() );
}

/** @brief [GameStateFlagScopeTest] 세 범위가 저장 왕복을 넘는다. 파티 몫은 파티 오브젝트의 새 id 로 옮겨지고, 이 판에 없는 파티의 몫은 버려진다 */
SW_TEST_CASE( GameStateFlagScopeTest, EveryScopeSurvivesTheSave )
{
    const FlagScopeFixture saved;
    SW_REQUIRE_TRUE( saved.invoke( *saved._arrPlayer[0], "flag.set(flagScopeTest.world, 3)" ) == ActionResult::Succeeded );
    SW_REQUIRE_TRUE( saved.invoke( *saved._arrPlayer[0], "flag.set(flagScopeTest.party, 4)" ) == ActionResult::Succeeded );
    SW_REQUIRE_TRUE( saved.invoke( *saved._arrPlayer[0], "flag.set(flagScopeTest.player, 5)" ) == ActionResult::Succeeded );
    SW_REQUIRE_TRUE( saved.invoke( *saved._arrPlayer[2], "flag.set(flagScopeTest.party, 6)" ) == ActionResult::Succeeded );

    const uint64   savedPartyID = saved._pGroupObject->getObjectID();
    vector<uint64> listRecorded;
    Archive        written;
    written.setObjectIDRecord( &listRecorded );
    saved._pState->writeState( written );
    SW_EXPECT_TRUE( listRecorded == vector<uint64>{ savedPartyID } );

    const FlagScopeFixture restored;
    SW_REQUIRE_TRUE( restored.invoke( *restored._arrPlayer[0], "flag.set(flagScopeTest.party, 9)" ) == ActionResult::Succeeded ); // 읽기가 지울 앞 판의 값
    ObjectIDRemap remap;
    remap._mapObjectID.insert_or_assign( savedPartyID, restored._pGroupObject->getObjectID() );
    Archive reading( written.getData(), written.getSize() );
    reading.setObjectIDRemap( &remap );
    SW_REQUIRE_TRUE( restored._pState->readState( reading ) );
    SW_EXPECT_EQUAL( 3, restored._pState->getFlags().getFlag( restored._world ) );
    SW_EXPECT_EQUAL( 4, restored.getPartyFlag( restored._party ) );

    for ( const uint32 index : { 0u, 2u } )
    {
        Archive playerBytes;
        saved._arrPlayer[index]->getComponent<PlayerStateComponent>()->writeState( playerBytes );
        Archive playerReading( playerBytes.getData(), playerBytes.getSize() );
        SW_REQUIRE_TRUE( restored._arrPlayer[index]->getComponent<PlayerStateComponent>()->readState( playerReading ) );
    }
    SW_EXPECT_EQUAL( 5, restored.getPlayerFlags( 0 ).getFlag( restored._player ) );
    SW_EXPECT_EQUAL( 6, restored.getPlayerFlags( 2 ).getFlag( restored._party ) );

    const ObjectIDRemap missingParty{};
    Archive             orphan( written.getData(), written.getSize() );
    orphan.setObjectIDRemap( &missingParty );
    SW_REQUIRE_TRUE( restored._pState->readState( orphan ) );
    SW_EXPECT_EQUAL( 3, restored._pState->getFlags().getFlag( restored._world ) );
    SW_EXPECT_EQUAL( 0, restored.getPartyFlag( restored._party ) );
}

/** @brief [GameStateFlagScopeTest] 넷 클라이언트의 월드는 어느 범위의 플래그도 바꾸지 못하고 읽기만 한다. 서버의 월드는 바꾼다 */
SW_TEST_CASE( GameStateFlagScopeTest, ClientWorldCannotWriteFlags )
{
    FlagScopeFixture        fixture;
    GameObject&             player   = *fixture._arrPlayer[0];
    TriggerComponent* const pTrigger = fixture._manager.createGameObject( hashed_string( "Gate" ) )->addComponent<TriggerComponent>();
    SW_REQUIRE_NOT_NULL( pTrigger );
    pTrigger->setProgressFlag( fixture._world );
    fixture.getPlayerFlags( 0 ).setFlag( fixture._player, 7 ); // 서버가 복제해 준 값
    {
        const SceneNetLinkTestBinding client( fixture._manager, NetPeerRole::Client );
        SW_EXPECT_TRUE( fixture.invoke( player, "flag.set(flagScopeTest.world)" ) == ActionResult::Failed );
        SW_EXPECT_TRUE( fixture.invoke( player, "flag.add(flagScopeTest.party, 1)" ) == ActionResult::Failed );
        SW_EXPECT_TRUE( fixture.invoke( player, "flag.set(flagScopeTest.player, 1)" ) == ActionResult::Failed );
        SW_EXPECT_FALSE( pTrigger->activate( &player ) );
        SW_EXPECT_EQUAL( size_t{ 0 }, fixture._pState->getFlags().getCount() );
        SW_EXPECT_TRUE( fixture.check( player, "flag(flagScopeTest.player) == 7 && !flag(flagScopeTest.party)" ) );
    }
    const SceneNetLinkTestBinding server( fixture._manager, NetPeerRole::Server ); // 클라이언트였던 월드는 링크가 비어도 정하지 않는다
    SW_EXPECT_TRUE( pTrigger->activate( &player ) );
    SW_EXPECT_EQUAL( 1, fixture._pState->getFlags().getFlag( fixture._world ) );
    SW_EXPECT_TRUE( fixture.invoke( player, "flag.set(flagScopeTest.player, 1)" ) == ActionResult::Succeeded );
}

/** @brief [GameStateFlagScopeTest] 결함: 넷 클라이언트의 일지도 실패한 퀘스트의 `flag.set` 을 불러 경고를 냈다. 플래그는 서버의 일지만 쓰고, 클라이언트는 경고 없이 지나간다 */
SW_TEST_CASE( GameStateFlagScopeTest, ClientQuestLogLeavesFlagRewardsToTheServer )
{
    FlagScopeFixture fixture;
    QuestCatalog     catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"xml(<QuestCatalog><Quest id="picnic"><Stage id="invite" next="done"><Objective type="Talk" target="a"/></Stage><Stage id="done" complete="true"/>
        <Failure><Action call="flag.set(flagScopeTest.world)"/></Failure></Quest></QuestCatalog>)xml",
                                                   "GameStateFlagScopeTest" ) );
    const auto failQuest = [&fixture, &catalog]
    {
        QuestLog log{ catalog };
        QuestLogComponent::bindActionContext( log, &fixture._manager, fixture._arrPlayer[0] );
        return log.start( "picnic", 1 ) == QuestStartResult::Ok && log.fail( "picnic" );
    };
    {
        const SceneNetLinkTestBinding client( fixture._manager, NetPeerRole::Client );
        SW_EXPECT_TRUE( failQuest() ); // 경고가 나면 선언하지 않은 로그라 이 테스트가 진다
        SW_EXPECT_EQUAL( size_t{ 0 }, fixture._pState->getFlags().getCount() );
    }
    const SceneNetLinkTestBinding server( fixture._manager, NetPeerRole::Server );
    SW_EXPECT_TRUE( failQuest() );
    SW_EXPECT_EQUAL( 1, fixture._pState->getFlags().getFlag( fixture._world ) );
}

/** @brief [GameStateFlagScopeTest] 결함: 콘텐츠 규칙과 논리 회로가 넷 클라이언트의 월드 플래그를 썼다. 둘 다 서버의 월드에서만 쓴다 */
SW_TEST_CASE( GameStateFlagScopeTest, RulesAndCircuitsWriteFlagsOnlyOnTheServer )
{
    FlagScopeFixture             fixture;
    const FlagName               ruleFlag = test::TestRunner::declareTestFlag( "flagScopeTest.rule" );
    ContentRulesComponent* const pRules   = fixture._manager.createGameObject( hashed_string( "Rules" ) )->addComponent<ContentRulesComponent>();
    SW_REQUIRE_NOT_NULL( pRules );
    ContentRuleDef rule;
    rule._id           = hashed_string( "flagScopeTest" );
    rule._defaultValue = 1;
    rule._flag         = ruleFlag;
    test::ReflectedFieldRead::edit<vector<ContentRuleDef>>( *pRules, "_listRule" ).push_back( rule );

    GameObject* const pPuzzle = fixture._manager.createGameObject( hashed_string( "Puzzle" ) );
    pPuzzle->addComponent<GimmickTriggerComponent>(); // Signal 노드가 읽는 컴포넌트
    GimmickComponent* const pGimmick = pPuzzle->addComponent<GimmickComponent>();
    SW_REQUIRE_NOT_NULL( pGimmick );
    pGimmick->addNode( hashed_string( "signal" ), hashed_string( "Signal" ), "" );
    pGimmick->addNode( hashed_string( "done" ), hashed_string( "Flag" ), "flag=flagScopeTest.world" );
    pGimmick->addWire( "signal.Active", "done.In" );
    SW_REQUIRE_TRUE( GimmickComponentTestAccess::rebuild( *pGimmick ) );
    fixture._manager.beginPlay();
    {
        const SceneNetLinkTestBinding client( fixture._manager, NetPeerRole::Client );
        Gimmick& circuit = pGimmick->getCircuit();
        circuit.setTriggerValue( circuit.findNode( hashed_string( "signal" ) ).value(), 1.0f );
        circuit.step();
        pGimmick->captureCheckpoint();
        pGimmick->restoreCheckpoint(); // 작동기와 플래그를 다시 적용한다
        test::ReflectedMethod<void()>::call( *pRules, "mirrorFlags" );
        SW_EXPECT_EQUAL( size_t{ 0 }, fixture._pState->getFlags().getCount() );
    }
    const SceneNetLinkTestBinding server( fixture._manager, NetPeerRole::Server );
    pGimmick->restoreCheckpoint();
    test::ReflectedMethod<void()>::call( *pRules, "mirrorFlags" );
    SW_EXPECT_EQUAL( 1, fixture._pState->getFlags().getFlag( fixture._world ) );
    SW_EXPECT_EQUAL( 1, fixture._pState->getFlags().getFlag( ruleFlag ) );
}

/** @brief [GameStateFlagScopeTest] 결함: 주체 없는 문맥에서 파티 · 플레이어 플래그를 물으면 조용히 0 이었다. 오류를 남긴다. 월드 플래그는 주체 없이도 찾힌다 */
SW_TEST_CASE( GameStateFlagScopeTest, SubjectFlagWithoutASubjectIsAnError )
{
    const FlagScopeFixture fixture;
    SW_EXPECT_LOG( "GameConditions.FlagWithoutSubject" );
    GameplayContext world;
    GameConditions::fillWritableFlags( &fixture._manager, nullptr, world );
    SW_EXPECT_NULL( GameConditions::findFlags( world, fixture._player ) );
    SW_EXPECT_NULL( GameConditions::findWritableFlags( world, fixture._party ) );
    SW_EXPECT_TRUE( GameConditions::findWritableFlags( world, fixture._world ) == &fixture._pState->getFlags() );
}

/** @brief [GameStateFlagScopeTest] 개인 진행 플래그를 적은 볼륨은 플레이어마다 한 번 일하고, 플레이어가 아닌 활성자에는 오류를 남기고 일하지 않는다 */
SW_TEST_CASE( GameStateFlagScopeTest, PlayerProgressFlagFiresOncePerPlayer )
{
    SW_EXPECT_LOG( "Trigger.ProgressFlagNoSession" );
    FlagScopeFixture        fixture;
    TriggerComponent* const pTrigger = fixture._manager.createGameObject( hashed_string( "Gate" ) )->addComponent<TriggerComponent>();
    SW_REQUIRE_NOT_NULL( pTrigger );
    pTrigger->setProgressFlag( fixture._player );
    SW_EXPECT_FALSE( pTrigger->hasFired() ); // 활성자 없이 묻는 정상 길이라 `FlagWithoutSubject` 오류가 없다
    SW_EXPECT_TRUE( pTrigger->activate( fixture._arrPlayer[0] ) );
    SW_EXPECT_FALSE( pTrigger->activate( fixture._arrPlayer[0] ) );
    SW_EXPECT_TRUE( pTrigger->activate( fixture._arrPlayer[1] ) );
    SW_EXPECT_EQUAL( 2, pTrigger->getFireCount() );
    SW_EXPECT_EQUAL( 0, fixture.getPlayerFlags( 2 ).getFlag( fixture._player ) );
    SW_EXPECT_FALSE( pTrigger->activate( fixture._pGroupObject ) );
}

/** @brief [GameStateFlagScopeTest] 결함: 조종자의 판단 문맥에 플래그 표가 없어 트리가 월드 플래그를 늘 0 으로 읽고 `flag.set` 은 실패했다. 조종자보다 늦게 열린 판 상태의 플래그도 다음 판단부터 읽고 쓴다 */
SW_TEST_CASE( GameStateFlagScopeTest, AIThinkReadsAndWritesWorldFlags )
{
    const FlagName                 alarm = test::TestRunner::declareTestFlag( "aiTreeTest.alarm" );
    const FlagName                 seen  = test::TestRunner::declareTestFlag( "aiTreeTest.seen" );
    test::MapDataInheritanceSource source;
    BehaviorTreeAsset              asset;
    SW_REQUIRE_TRUE( BehaviorTreeAssetTestAccess::loadFromDetachedText( asset,
                                                                        R"(<BehaviorTree><Sequence><Condition test="flag(aiTreeTest.alarm) == 2"/><Action task="flag.set" flag="aiTreeTest.seen"/><Action task="ai.state" state="Alarm"/></Sequence></BehaviorTree>)",
                                                                        "alarm.bt.xml", source ) );
    GameObjectManager            manager;
    GameStateComponent* const    pState      = manager.createGameObject( hashed_string( "Town" ) )->addComponent<GameStateComponent>();
    PawnComponent* const         pPawn       = manager.createGameObject( hashed_string( "Guard" ) )->addComponent<PawnComponent>();
    AIControllerComponent* const pController = manager.createGameObject( hashed_string( "GuardAI" ) )->addComponent<AIControllerComponent>();
    SW_REQUIRE_NOT_NULL( pState );
    SW_REQUIRE_NOT_NULL( pPawn );
    SW_REQUIRE_NOT_NULL( pController );
    test::ReflectedFieldRead::edit<SharedAssetRef<BehaviorTreeAsset>>( *pController, "_pBehaviorTree" ) = SharedAssetRefTestAccess::borrow( &asset );
    test::ReflectedFieldRead::edit<BehaviorTreeRunner>( *pController, "_runner" ).initialize( &asset.getTree() );
    test::ReflectedFieldRead::write( *pController, "_bTreePrepared", true );

    const ControlFrameContext frame{};
    ControlIntent             intent;
    pController->produceIntent( frame, *pPawn, intent );
    SW_EXPECT_TRUE( pController->getStateName().empty() );

    SW_REQUIRE_TRUE( pState->initialize( GameStateDesc{} ) == GameStateInitResult::Fresh );
    pState->getFlags().setFlag( alarm, 2 );
    pController->produceIntent( frame, *pPawn, intent );
    SW_EXPECT_TRUE( pController->getStateName() == hashed_string( "Alarm" ) );
    SW_EXPECT_EQUAL( 1, pState->getFlags().getFlag( seen ) );
}

SW_TEST_FILE_END()
