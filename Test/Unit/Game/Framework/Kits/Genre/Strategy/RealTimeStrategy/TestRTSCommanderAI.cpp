// RTSCommanderAITest — 지휘관 AI: 생각 빈도, 공격 알림 거르기, 작업 일곱의 조건과 내리는 명령, 상태 바이트. 작업 하나만 잎으로 둔 트리로 돌려 작업의 규칙만 본다. 키트 Game_RealTimeStrategy(nogpu).
#include "pch.h"

#include "Engine/Gameplay/Behavior/ActionRegistry.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSCatalog.h"
#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSCommanderAI.h"
#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSSimulation.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateIOTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSSimulationTestAccess.h"
#include "Unit/Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSTestWorld.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestRTSCommanderAI )

using namespace sw;

namespace
{
    // getter 가 없는 칸은 반사로 읽는다. 칸 이름은 여기 한 곳에만 적는다(이름이 바뀌면 `requireCodeProperty` 가 치명 오류로 멈춘다).
    constexpr const utf8* kPlayerField = "_player";
    constexpr const utf8* kAttackWaveCountField = "_attackWaveCount";
    constexpr const utf8* kBlackboardField      = "_blackboard";

    const Blackboard& getBlackboard( const RTSCommanderAI& ai )
    {
        return test::ReflectedFieldRead::readReference<Blackboard>( ai, kBlackboardField );
    }

    constexpr const utf8* kCommanderUnitXML = R"(
  <Unit id="minerals" name="minerals" type="Resource" resource="Minerals" amount="1500" footprint="1"/>
  <Unit id="command_center" name="command_center" type="Building" hp="1500" armor="1" footprint="4" depot="true" provides="10" producedBy="worker" buildTime="75" sight="10"><Cost resource="Minerals" amount="400"/></Unit>
  <Unit id="supply_depot" name="supply_depot" type="Building" hp="500" armor="1" footprint="2" provides="8" producedBy="worker" buildTime="25" sight="6"><Cost resource="Minerals" amount="100"/></Unit>
  <Unit id="barracks" name="barracks" type="Building" hp="1000" armor="1" footprint="3" producedBy="worker" buildTime="40" sight="6"><Cost resource="Minerals" amount="150"/></Unit>
  <Unit id="worker" name="worker" hp="60" speed="2.8" radius="0.35" damage="5" range="0.2" cooldown="1.1" worker="true" producedBy="command_center" supply="1" buildTime="13" gatherTime="2.8" cargo="8" sight="7"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="marine" name="marine" hp="40" speed="2.25" radius="0.35" damage="6" range="4" cooldown="0.86" targets="Ground,Air" producedBy="barracks" supply="1" buildTime="18" sight="7"><Cost resource="Minerals" amount="50"/></Unit>)";

    /** @brief 플레이어 넷을 꾸린 빈 판과, 작업 하나로 된 트리를 도는 AI 입니다. 플레이어 0 이 AI 이고 1 은 같은 팀, 2 · 3 은 적입니다. */
    struct CommanderFixture
    {
        static inline const hashed_string      kMinerals{ "minerals" };
        static inline const hashed_string      kDepot{ "command_center" };
        static inline const hashed_string      kSupply{ "supply_depot" };
        static inline const hashed_string      kBarracks{ "barracks" };
        static inline const hashed_string      kWorker{ "worker" };
        static inline const hashed_string      kMarine{ "marine" };
        static constexpr BlackboardKey<float3> kThreat{ "Threat" }; // 지휘관이 선언한 키와 같은 이름 · 종류
        static inline int32                    s_thinkCount = 0;

        RTSCatalog          _catalog;
        optional<RTSSimulation> _world;
        Wallet              _wallet;
        Wallet              _arrOtherWallet[3];
        RTSCommanderAI      _ai;
        RTSCommanderAIRules _settings;
        RTSCommanderUnits   _units;

        /** @brief 생각한 횟수를 세는 작업입니다. */
        static ActionResult taskCountThink( BehaviorContext& )
        {
            ++s_thinkCount;
            return ActionResult::Succeeded;
        }

        [[nodiscard]] bool setUp()
        {
            s_thinkCount = 0;
            if ( test::RTSTestWorld::loadUnits( _catalog, kCommanderUnitXML ) == false || RTSSimulation::tryEmplace( _world, _catalog, 48, 48 ) == false )
                return false;
            _wallet.add( _world->getSettings()._listResource.front(), 1000 );
            (void)_world->addPlayer( 0, _wallet, float3{ 6.0f, 0.0f, 6.0f } );
            (void)_world->addPlayer( 0, _arrOtherWallet[0], float3{ 8.0f, 0.0f, 8.0f } );   // 같은 팀 - 가장 가깝지만 적이 아니다
            (void)_world->addPlayer( 1, _arrOtherWallet[1], float3{ 25.0f, 0.0f, 25.0f } ); // 가까운 적
            (void)_world->addPlayer( 1, _arrOtherWallet[2], float3{ 42.0f, 0.0f, 42.0f } ); // 먼 적
            _units._workerID                = CatalogKey<RTSUnitDef>{ kWorker };
            _units._depotID                 = CatalogKey<RTSUnitDef>{ kDepot };
            _units._supplyID                = CatalogKey<RTSUnitDef>{ kSupply };
            _units._productionID            = CatalogKey<RTSUnitDef>{ kBarracks };
            _units._armyUnitID              = CatalogKey<RTSUnitDef>{ kMarine };
            _settings._thinkInterval        = Duration::fromMilliseconds( 500 );
            _settings._defendRadius         = 14.0f;
            _settings._resourceSearchRadius = 16.0f;
            _settings._workerTarget         = 14;
            _settings._productionTarget     = 2;
            _settings._attackArmySize       = 8;
            _settings._supplyMargin         = 3;
            _settings._buildSiteMinRadius   = 3;
            _settings._buildSiteMaxRadius   = 12;
            return true;
        }

        /** @brief 테스트가 만든 작업 @p function 하나로 된 트리로 AI 를 시작합니다(생각 횟수를 세는 작업 등). */
        void start( BehaviorTaskFunction function, int32 player = 0 )
        {
            BehaviorTree tree;
            const int32  root = tree.addSequence( nullopt, "Root" ).value();
            (void)tree.addAction( root, "Task", function );
            _ai.initialize( &*_world, player, _settings, _units, tree );
        }

        /** @brief 등록된 동작 @p pAction(`rts.defend` 등) 하나로 된 트리로 AI 를 시작합니다. 설정(`_settings`)을 고친 뒤에 부릅니다. */
        void start( const utf8* pAction, int32 player = 0 )
        {
            GameActionCall call;
            SW_REQUIRE_TRUE( GameActionCall::compileText( pAction, "RTSCommanderAITest", call ) );
            BehaviorTree tree;
            const int32  root = tree.addSequence( nullopt, "Root" ).value();
            (void)tree.addAction( root, "Task", call );
            _ai.initialize( &*_world, player, _settings, _units, tree );
        }

        /** @brief 생각 간격 하나를 흘립니다. 한 번 생각합니다(첫 번째는 시작하자마자, 그 뒤는 간격이 찰 때). */
        void think() { _ai.update( GameSeconds{ _settings._thinkInterval.toSecondsFloat32() } ); }

        RTSUnitID spawnDepot( int32 owner = 0 ) { return _world->spawnUnit( kDepot, owner, float3{ 4.5f, 0.0f, 4.5f } ); }
        RTSUnitID spawnMinerals() { return _world->spawnUnit( kMinerals, RTSSimulation::kNoOwner, float3{ 14.5f, 0.0f, 4.5f } ); }
        RTSUnitID spawnWorker( float32 z = 12.5f ) { return _world->spawnUnit( kWorker, 0, float3{ 10.5f, 0.0f, z } ); }
        RTSUnitID spawnMarine( float32 x = 12.5f ) { return _world->spawnUnit( kMarine, 0, float3{ x, 0.0f, 14.5f } ); }

        const RTSOrder* findOrder( RTSUnitID unitID ) const
        {
            const RTSUnit* pUnit = _world->findUnit( unitID );
            return pUnit != nullptr ? pUnit->findOrder() : nullptr;
        }
        size_t countProduction( RTSUnitID unitID ) const
        {
            const RTSUnit* pUnit = _world->findUnit( unitID );
            return pUnit != nullptr ? pUnit->_listProduction.size() : 0;
        }

        RTSEvent makeAttackEvent( const float3& position, int32 player = 0 ) const
        {
            RTSEvent event;
            event._type     = RTSEvent::Type::UnderAttack;
            event._player   = player;
            event._position = position;
            return event;
        }
    };

    struct RTSCommanderAITestUtil
    {
        /** @brief `writeState` 와 같은 모양의 바이트를 @p inoutAI 로 읽습니다. */
        static bool readFixture( RTSCommanderAI& inoutAI, float32 thinkTimer, int32 attackWaveCount )
        {
            Archive written;
            // 리플렉션 머리 뒤 칸은 선언 차례(생각 타이머, 공격 횟수)다. 무한대 · NaN 타이머를 꾸미려고 Countdown 을 거치지 않고 실수를 바로 쓴다
            StateIOTestAccess::writeReflectedHeader<RTSCommanderAI>( written );
            written << thinkTimer;
            written << attackWaveCount;
            return sw::StateBytesTestUtil::readFrom( written, inoutAI );
        }
    };
} // namespace

/**
 * @brief [RTSCommanderAITest] 월드가 없거나 없는 플레이어를 맡은 AI 는 생각하지 않는다
 */
SW_TEST_CASE( RTSCommanderAITest, DoesNotThinkWithoutWorldOrPlayer )
{
    RTSCommanderAI idle;
    idle.update( GameSeconds{ 1.0f } ); // 시작하지 않아도 죽지 않는다
    SW_EXPECT_EQUAL( -1, test::ReflectedFieldRead::read<int32>( idle, kPlayerField ) );

    CommanderFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    fixture.start( &CommanderFixture::taskCountThink, 9 );
    fixture.think();
    SW_EXPECT_EQUAL( 0, CommanderFixture::s_thinkCount );
}

/**
 * @brief [RTSCommanderAITest] 시작하자마자 한 번 생각하고, 간격이 차기 전에는 다시 생각하지 않는다
 */
SW_TEST_CASE( RTSCommanderAITest, ThinksAtOnceThenWaitsForTheInterval )
{
    CommanderFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    fixture._settings._thinkInterval = Duration::fromMilliseconds( 500 );
    fixture.start( &CommanderFixture::taskCountThink );
    fixture._ai.update( GameSeconds{ 0.1f } );
    SW_EXPECT_EQUAL( 1, CommanderFixture::s_thinkCount );
    fixture._ai.update( GameSeconds{ 0.1f } );
    fixture._ai.update( GameSeconds{ 0.1f } );
    SW_EXPECT_EQUAL( 1, CommanderFixture::s_thinkCount );
    fixture._ai.update( GameSeconds{ 0.4f } );
    SW_EXPECT_EQUAL( 2, CommanderFixture::s_thinkCount );
}

/**
 * @brief [RTSCommanderAITest] 결함: 간격이 찰 때 지나친 시간을 버려 생각 빈도가 프레임률에 매였다(0.2 초 프레임에 0.5 초 간격이면 0.6 초마다). 늦음을 다음 간격으로 넘겨 긴 시간의 빈도가 설계값이다
 */
SW_TEST_CASE( RTSCommanderAITest, ThinkRateDoesNotDependOnFrameTime )
{
    CommanderFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    fixture._settings._thinkInterval = Duration::fromMilliseconds( 500 );
    fixture.start( &CommanderFixture::taskCountThink );
    for ( int32 frame = 0; frame < 50; ++frame ) // 10 초
    {
        fixture._ai.update( GameSeconds{ 0.2f } );
    }
    SW_EXPECT_TRUE( CommanderFixture::s_thinkCount >= 20 );
    SW_EXPECT_TRUE( CommanderFixture::s_thinkCount <= 21 );
}

/**
 * @brief [RTSCommanderAITest] 공격 알림은 내 플레이어의 "공격받음" 이고 본진 반경 안일 때만 위협으로 적는다. 본진이 없으면 어디든 막으러 간다
 */
SW_TEST_CASE( RTSCommanderAITest, NotifyFiltersAttackEvents )
{
    CommanderFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    fixture._settings._defendRadius = 10.0f;
    fixture.start( &CommanderFixture::taskCountThink );

    fixture._ai.notify( fixture.makeAttackEvent( float3{ 40.0f, 0.0f, 40.0f } ) );
    SW_EXPECT_TRUE( getBlackboard( fixture._ai ).isSet( CommanderFixture::kThreat ) ); // 본진 없음
    fixture.start( &CommanderFixture::taskCountThink );                               // 블랙보드를 비운다
    SW_EXPECT_FALSE( getBlackboard( fixture._ai ).isSet( CommanderFixture::kThreat ) );

    const RTSUnitID depotID = fixture.spawnDepot();
    SW_REQUIRE_TRUE( depotID.isValid() );
    const float3 depot = fixture._world->findUnit( depotID )->_position;

    fixture._ai.notify( fixture.makeAttackEvent( depot + float3{ 30.0f, 0.0f, 0.0f } ) ); // 반경 밖
    SW_EXPECT_FALSE( getBlackboard( fixture._ai ).isSet( CommanderFixture::kThreat ) );
    fixture._ai.notify( fixture.makeAttackEvent( depot + float3{ 2.0f, 0.0f, 0.0f }, 1 ) ); // 다른 플레이어
    SW_EXPECT_FALSE( getBlackboard( fixture._ai ).isSet( CommanderFixture::kThreat ) );
    RTSEvent otherType = fixture.makeAttackEvent( depot + float3{ 2.0f, 0.0f, 0.0f } );
    otherType._type    = RTSEvent::Type::UnitDied;
    fixture._ai.notify( otherType );
    SW_EXPECT_FALSE( getBlackboard( fixture._ai ).isSet( CommanderFixture::kThreat ) );

    fixture._ai.notify( fixture.makeAttackEvent( depot + float3{ 2.0f, 0.0f, 0.0f } ) );
    const sw::optional<float3> threat = getBlackboard( fixture._ai ).get( CommanderFixture::kThreat );
    SW_REQUIRE_TRUE( threat.has_value() );
    SW_EXPECT_NEAR( depot._x + 2.0f, threat->_x, 1.0e-4f );
}

/**
 * @brief [RTSCommanderAITest] 막기: 위협이 없으면 아무것도 안 한다. 있으면 전투 유닛만 공격 이동으로 보내고(일꾼은 그대로) 위협을 지운다
 */
SW_TEST_CASE( RTSCommanderAITest, DefendSendsArmyAndClearsThreat )
{
    CommanderFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    const RTSUnitID marineID = fixture.spawnMarine();
    const RTSUnitID workerID = fixture.spawnWorker();
    fixture.start( "rts.defend" );
    fixture.think();
    SW_EXPECT_NULL( fixture.findOrder( marineID ) );

    const float3 threat{ 20.0f, 0.0f, 20.0f };
    fixture._ai.notify( fixture.makeAttackEvent( threat ) );
    fixture.think();
    const RTSOrder* pOrder = fixture.findOrder( marineID );
    SW_REQUIRE_NOT_NULL( pOrder );
    SW_EXPECT_TRUE( pOrder->_type == RTSOrderType::AttackMove );
    SW_EXPECT_NEAR( threat._x, pOrder->_target._x, 1.0e-4f );
    SW_EXPECT_NULL( fixture.findOrder( workerID ) );
    SW_EXPECT_FALSE( getBlackboard( fixture._ai ).isSet( CommanderFixture::kThreat ) );
}

/**
 * @brief [RTSCommanderAITest] 노는 일꾼 보내기: 내 본진 둘레의 광물로 일꾼만 보낸다. 내 본진이 없거나 광물이 없으면 보내지 않는다
 */
SW_TEST_CASE( RTSCommanderAITest, GatherIdleSendsOnlyWorkersWhenDepotAndMineralsExist )
{
    CommanderFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    const RTSUnitID workerID = fixture.spawnWorker();
    const RTSUnitID marineID = fixture.spawnMarine();
    fixture.start( "rts.gatherIdle" );

    SW_REQUIRE_TRUE( fixture.spawnDepot( 1 ).isValid() ); // 남의 본진은 내 본진이 아니다
    fixture.think();
    SW_EXPECT_NULL( fixture.findOrder( workerID ) );

    CommanderFixture noMinerals;
    SW_REQUIRE_TRUE( noMinerals.setUp() );
    const RTSUnitID loneWorkerID = noMinerals.spawnWorker();
    SW_REQUIRE_TRUE( noMinerals.spawnDepot().isValid() );
    noMinerals.start( "rts.gatherIdle" );
    noMinerals.think();
    SW_EXPECT_NULL( noMinerals.findOrder( loneWorkerID ) );

    CommanderFixture ready;
    SW_REQUIRE_TRUE( ready.setUp() );
    const RTSUnitID readyWorkerID = ready.spawnWorker();
    const RTSUnitID readyMarineID = ready.spawnMarine();
    SW_REQUIRE_TRUE( ready.spawnDepot().isValid() );
    const RTSUnitID mineralID = ready.spawnMinerals();
    SW_REQUIRE_TRUE( mineralID.isValid() );
    ready.start( "rts.gatherIdle" );
    ready.think();
    const RTSOrder* pOrder = ready.findOrder( readyWorkerID );
    SW_REQUIRE_NOT_NULL( pOrder );
    SW_EXPECT_TRUE( pOrder->_type == RTSOrderType::Gather );
    SW_EXPECT_TRUE( pOrder->_targetUnit == mineralID );
    SW_EXPECT_NULL( ready.findOrder( readyMarineID ) );
    SW_EXPECT_NULL( fixture.findOrder( marineID ) );
}

/**
 * @brief [RTSCommanderAITest] 일꾼 만들기: 목표 수 아래이고 본진이 놀 때만 한 번에 하나 넣는다. 대기열이 찼거나 목표에 닿으면 넣지 않아 돈을 쓰지 않는다
 */
SW_TEST_CASE( RTSCommanderAITest, TrainWorkersStopsAtTargetAndOneAtATime )
{
    CommanderFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    fixture._settings._workerTarget = 3;
    const RTSUnitID depotID     = fixture.spawnDepot();
    SW_REQUIRE_TRUE( fixture.spawnWorker().isValid() );
    fixture.start( "rts.trainWorkers" );
    const int64 mineralsBefore = fixture._world->getBalance( 0, sw::hashed_string( "Minerals" ) );

    fixture.think();
    SW_EXPECT_EQUAL( size_t( 1 ), fixture.countProduction( depotID ) );
    fixture.think();
    SW_EXPECT_EQUAL( size_t( 1 ), fixture.countProduction( depotID ) ); // 노는 본진만
    SW_EXPECT_EQUAL( mineralsBefore - 50, fixture._world->getBalance( 0, sw::hashed_string( "Minerals" ) ) );

    CommanderFixture atTarget;
    SW_REQUIRE_TRUE( atTarget.setUp() );
    atTarget._settings._workerTarget = 1;
    const RTSUnitID fullDepotID      = atTarget.spawnDepot();
    SW_REQUIRE_TRUE( atTarget.spawnWorker().isValid() );
    atTarget.start( "rts.trainWorkers" );
    atTarget.think();
    SW_EXPECT_EQUAL( size_t( 0 ), atTarget.countProduction( fullDepotID ) );
}

/**
 * @brief [RTSCommanderAITest] 보급 건물: 남은 보급이 여유보다 많으면 짓지 않는다. 적으면 짓되 지으러 가는 동안 또 시키지 않고, 일꾼은 다 지은 뒤 다시 캐러 간다
 */
SW_TEST_CASE( RTSCommanderAITest, BuildSupplyWaitsForMarginAndDoesNotRepeat )
{
    CommanderFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    SW_REQUIRE_TRUE( fixture.spawnDepot().isValid() );
    SW_REQUIRE_TRUE( fixture.spawnMinerals().isValid() );
    const RTSUnitID workerID = fixture.spawnWorker();
    const RTSUnitID spareID  = fixture.spawnWorker( 14.5f );
    (void)fixture._world->update( GameSeconds{ 0.1f }, 1.0f ); // 보급을 센다: 상한 10, 쓴 2

    fixture._settings._supplyMargin = 3;
    fixture.start( "rts.buildSupply" );
    fixture.think();
    SW_EXPECT_NULL( fixture.findOrder( workerID ) );
    SW_EXPECT_NULL( fixture.findOrder( spareID ) );

    fixture._settings._supplyMargin = 8;
    fixture.start( "rts.buildSupply" );
    fixture.think();
    const RTSOrder* pFirst  = fixture.findOrder( workerID );
    const RTSOrder* pSecond = fixture.findOrder( spareID );
    SW_REQUIRE_TRUE( ( pFirst != nullptr ) != ( pSecond != nullptr ) ); // 한 명만 간다
    const RTSOrder* pOrder = pFirst != nullptr ? pFirst : pSecond;
    SW_EXPECT_TRUE( pOrder->_type == RTSOrderType::Build );
    SW_EXPECT_TRUE( pOrder->_buildID == CommanderFixture::kSupply );
    const RTSUnit* pBuilder = fixture._world->findUnit( pFirst != nullptr ? workerID : spareID );
    SW_REQUIRE_EQUAL( size_t( 2 ), pBuilder->_listOrder.size() );
    SW_EXPECT_TRUE( pBuilder->_listOrder.back()._type == RTSOrderType::Gather );

    fixture.think();
    SW_EXPECT_TRUE( ( fixture.findOrder( workerID ) != nullptr ) != ( fixture.findOrder( spareID ) != nullptr ) ); // 또 시키지 않는다
}

/**
 * @brief [RTSCommanderAITest] 자원이 모자라면 짓지 않고(자리도 찾지 않는다), 비용이 차면 다음 생각에 짓는다. 지휘관이 먼저 묻는 비용 답은 건설 명령이 거절하는 이유와 같다
 */
SW_TEST_CASE( RTSCommanderAITest, ConstructionWaitsUntilTheCostIsCovered )
{
    CommanderFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    SW_REQUIRE_TRUE( fixture.spawnDepot().isValid() );
    const RTSUnitID workerID = fixture.spawnWorker();
    SW_REQUIRE_TRUE( workerID.isValid() );
    const hashed_string resource = fixture._world->getSettings()._listResource.front();
    SW_REQUIRE_TRUE( fixture._wallet.trySpend( resource, 851 ) ); // 1000 에서 149 — 막사 150 에 하나 모자란다
    fixture._settings._workerTarget = 2;
    fixture.start( "rts.buildProduction" );
    fixture.think();
    SW_EXPECT_NULL( fixture.findOrder( workerID ) );
    const RTSUnitDef* pBarracks = fixture._world->getCatalog().find( CommanderFixture::kBarracks );
    SW_REQUIRE_NOT_NULL( pBarracks );
    SW_EXPECT_TRUE( fixture._world->evaluateCost( 0, *pBarracks ) == RTSCommandResult::NotEnoughResources );
    SW_EXPECT_TRUE( fixture._world->issueBuild( workerID, CommanderFixture::kBarracks, int2{ 20, 20 } ) == RTSCommandResult::NotEnoughResources );

    fixture._wallet.add( resource, 1 );
    fixture.think();
    SW_REQUIRE_NOT_NULL( fixture.findOrder( workerID ) );
    SW_EXPECT_TRUE( fixture.findOrder( workerID )->_buildID == CommanderFixture::kBarracks );
}

/**
 * @brief [RTSCommanderAITest] 건설 일꾼 고르기: 노는 일꾼이 캐러 가는 일꾼보다 먼저이고, 다른 일을 하는 일꾼은 뽑지 않는다
 */
SW_TEST_CASE( RTSCommanderAITest, ConstructionPrefersIdleWorkerAndSkipsBusyOnes )
{
    CommanderFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    SW_REQUIRE_TRUE( fixture.spawnDepot().isValid() );
    const RTSUnitID mineralID = fixture.spawnMinerals();
    const RTSUnitID gatherID  = fixture.spawnWorker();
    const RTSUnitID idleID    = fixture.spawnWorker( 14.5f );
    SW_REQUIRE_TRUE( fixture._world->issueGather( gatherID, mineralID ) == RTSCommandResult::Ok );
    fixture._settings._workerTarget = 2;
    fixture.start( "rts.buildProduction" );
    fixture.think();
    SW_EXPECT_TRUE( fixture.findOrder( gatherID )->_type == RTSOrderType::Gather );
    SW_REQUIRE_NOT_NULL( fixture.findOrder( idleID ) );
    SW_EXPECT_TRUE( fixture.findOrder( idleID )->_type == RTSOrderType::Build );

    CommanderFixture busy;
    SW_REQUIRE_TRUE( busy.setUp() );
    SW_REQUIRE_TRUE( busy.spawnDepot().isValid() );
    const RTSUnitID movingID = busy.spawnWorker();
    SW_REQUIRE_TRUE( RTSSimulationTestAccess::issueMove( *busy._world, movingID, float3{ 30.5f, 0.0f, 30.5f } ) == RTSCommandResult::Ok );
    busy._settings._workerTarget = 2;
    busy.start( "rts.buildProduction" );
    busy.think();
    SW_EXPECT_TRUE( busy.findOrder( movingID )->_type == RTSOrderType::Move );
    SW_EXPECT_EQUAL( 0, busy._world->countPlanned( 0, CommanderFixture::kBarracks ) );
}

/**
 * @brief [RTSCommanderAITest] 생산 건물: 목표 수에 닿았거나 일꾼이 목표의 절반에 못 미치면 짓지 않는다
 */
SW_TEST_CASE( RTSCommanderAITest, BuildProductionChecksTargetAndWorkerCount )
{
    CommanderFixture tooFewWorkers;
    SW_REQUIRE_TRUE( tooFewWorkers.setUp() );
    SW_REQUIRE_TRUE( tooFewWorkers.spawnDepot().isValid() );
    const RTSUnitID loneID                = tooFewWorkers.spawnWorker();
    tooFewWorkers._settings._workerTarget = 4; // 2 명은 있어야 시작한다
    tooFewWorkers.start( "rts.buildProduction" );
    tooFewWorkers.think();
    SW_EXPECT_NULL( tooFewWorkers.findOrder( loneID ) );

    CommanderFixture atTarget;
    SW_REQUIRE_TRUE( atTarget.setUp() );
    SW_REQUIRE_TRUE( atTarget.spawnDepot().isValid() );
    SW_REQUIRE_TRUE( atTarget._world->spawnUnit( CommanderFixture::kBarracks, 0, float3{ 20.5f, 0.0f, 20.5f } ).isValid() );
    const RTSUnitID idleID               = atTarget.spawnWorker();
    atTarget._settings._workerTarget     = 2;
    atTarget._settings._productionTarget = 1;
    atTarget.start( "rts.buildProduction" );
    atTarget.think();
    SW_EXPECT_NULL( atTarget.findOrder( idleID ) );

    atTarget._settings._productionTarget = 2;
    atTarget.start( "rts.buildProduction" );
    atTarget.think();
    SW_REQUIRE_NOT_NULL( atTarget.findOrder( idleID ) );
    SW_EXPECT_TRUE( atTarget.findOrder( idleID )->_buildID == CommanderFixture::kBarracks );
}

/**
 * @brief [RTSCommanderAITest] 병력 만들기: 노는 생산 건물마다 하나씩 넣고, 이미 만드는 건물에는 더 넣지 않는다
 */
SW_TEST_CASE( RTSCommanderAITest, TrainArmyFillsEachIdleProducerOnce )
{
    CommanderFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    const RTSUnitID firstID  = fixture._world->spawnUnit( CommanderFixture::kBarracks, 0, float3{ 20.5f, 0.0f, 20.5f } );
    const RTSUnitID secondID = fixture._world->spawnUnit( CommanderFixture::kBarracks, 0, float3{ 30.5f, 0.0f, 20.5f } );
    SW_REQUIRE_TRUE( firstID.isValid() && secondID.isValid() );
    fixture.start( "rts.trainArmy" );
    fixture.think();
    SW_EXPECT_EQUAL( size_t( 1 ), fixture.countProduction( firstID ) );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture.countProduction( secondID ) );
    fixture.think();
    SW_EXPECT_EQUAL( size_t( 1 ), fixture.countProduction( firstID ) );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture.countProduction( secondID ) );
}

/**
 * @brief [RTSCommanderAITest] 공격: 노는 병력이 정한 수에 못 미치면 가지 않는다. 차면 가장 가까운 적의 시작 지점으로 공격 이동하고 횟수를 센다(같은 팀은 더 가까워도 고르지 않는다)
 */
SW_TEST_CASE( RTSCommanderAITest, AttackWaitsForArmyAndTargetsNearestEnemy )
{
    CommanderFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    fixture._settings._attackArmySize = 2;
    const RTSUnitID firstID       = fixture.spawnMarine( 12.5f );
    fixture.start( "rts.attack" );
    fixture.think();
    SW_EXPECT_EQUAL( 0, test::ReflectedFieldRead::read<int32>( fixture._ai, kAttackWaveCountField ) );
    SW_EXPECT_NULL( fixture.findOrder( firstID ) );

    const RTSUnitID secondID = fixture.spawnMarine( 14.5f );
    fixture.think();
    SW_EXPECT_EQUAL( 1, test::ReflectedFieldRead::read<int32>( fixture._ai, kAttackWaveCountField ) );
    const RTSOrder* pOrder = fixture.findOrder( secondID );
    SW_REQUIRE_NOT_NULL( pOrder );
    SW_EXPECT_TRUE( pOrder->_type == RTSOrderType::AttackMove );
    SW_EXPECT_NEAR( 25.0f, pOrder->_target._x, 1.0e-4f );
    SW_EXPECT_NEAR( 25.0f, pOrder->_target._z, 1.0e-4f );
    SW_EXPECT_NOT_NULL( fixture.findOrder( firstID ) );

    fixture.think(); // 이제 노는 병력이 없다
    SW_EXPECT_EQUAL( 1, test::ReflectedFieldRead::read<int32>( fixture._ai, kAttackWaveCountField ) );
}

/**
 * @brief [RTSCommanderAITest] 상태 바이트: 쓴 값을 그대로 읽는다 - 남은 생각 시간이 이어져 간격 안에서는 생각하지 않는다
 */
SW_TEST_CASE( RTSCommanderAITest, StateRoundTripKeepsTimerAndWaveCount )
{
    CommanderFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    fixture.start( &CommanderFixture::taskCountThink );
    SW_REQUIRE_TRUE( RTSCommanderAITestUtil::readFixture( fixture._ai, 0.4f, 3 ) );
    SW_EXPECT_EQUAL( 3, test::ReflectedFieldRead::read<int32>( fixture._ai, kAttackWaveCountField ) );

    Archive written;
    fixture._ai.writeState( written );
    Archive reading( written.getData(), written.getSize() );
    // 리플렉션 머리(타입 판 + 칸 배치 해시) 뒤에 생각 타이머, 공격 횟수 칸이다
    uint32  version         = 0;
    uint64  layoutHash      = 0;
    float32 thinkTimer      = 0.0f;
    int32   attackWaveCount = 0;
    reading >> version;
    reading >> layoutHash;
    reading >> thinkTimer;
    reading >> attackWaveCount;
    SW_EXPECT_NEAR( 0.4f, thinkTimer, 1.0e-6f );
    SW_EXPECT_EQUAL( 3, attackWaveCount );

    fixture._ai.update( GameSeconds{ 0.1f } );
    SW_EXPECT_EQUAL( 0, CommanderFixture::s_thinkCount );
    fixture._ai.update( GameSeconds{ 0.4f } );
    SW_EXPECT_EQUAL( 1, CommanderFixture::s_thinkCount );
}

/**
 * @brief [RTSCommanderAITest] 결함: 무한대 타이머를 받아 AI 가 영영 생각하지 않았다. 깨진 바이트(음수 횟수 · 무한대 타이머 · 잘린 데이터)를 거절하고 상태를 둔다
 */
SW_TEST_CASE( RTSCommanderAITest, ReadStateRefusesCorruptBytes )
{
    CommanderFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    fixture.start( &CommanderFixture::taskCountThink );
    SW_REQUIRE_TRUE( RTSCommanderAITestUtil::readFixture( fixture._ai, 0.0f, 2 ) );

    SW_EXPECT_FALSE( RTSCommanderAITestUtil::readFixture( fixture._ai, 0.5f, -1 ) );
    SW_EXPECT_FALSE( RTSCommanderAITestUtil::readFixture( fixture._ai, std::numeric_limits<float32>::infinity(), 5 ) );
    SW_EXPECT_FALSE( RTSCommanderAITestUtil::readFixture( fixture._ai, std::numeric_limits<float32>::quiet_NaN(), 5 ) );

    Archive written;
    StateIOTestAccess::writeReflectedHeader<RTSCommanderAI>( written );
    written << 0.25f; // 공격 횟수가 없다(잘린 데이터) — 먼저 읽힌 타이머도 되돌아가야 한다
    Archive reading( written.getData(), written.getSize() );
    SW_EXPECT_FALSE( fixture._ai.readState( reading ) );

    SW_EXPECT_EQUAL( 2, test::ReflectedFieldRead::read<int32>( fixture._ai, kAttackWaveCountField ) );
    fixture.think();
    SW_EXPECT_EQUAL( 1, CommanderFixture::s_thinkCount ); // 타이머도 그대로라 바로 생각한다
}

/** @brief [RTSCommanderAITest] 성향은 데이터다 — 한 칸이라도 빠지면(0) 쓸 수 없는 설정이고, 보급 여유 0 은 뜻이 있다 */
SW_TEST_CASE( RTSCommanderAITest, EveryTargetIntervalAndRadiusIsRequired )
{
    RTSCommanderAIRules full;
    full._thinkInterval        = Duration::fromMilliseconds( 500 );
    full._defendRadius         = 14.0f;
    full._resourceSearchRadius = 16.0f;
    full._workerTarget         = 14;
    full._productionTarget     = 2;
    full._attackArmySize       = 8;
    full._buildSiteMinRadius   = 3;
    full._buildSiteMaxRadius   = 12;
    SW_EXPECT_TRUE( full.isSet() );
    SW_EXPECT_FALSE( RTSCommanderAIRules{}.isSet() );
    for ( float32 RTSCommanderAIRules::* pField : { &RTSCommanderAIRules::_defendRadius, &RTSCommanderAIRules::_resourceSearchRadius } )
    {
        RTSCommanderAIRules missing = full;
        missing.*pField             = 0.0f;
        SW_EXPECT_FALSE( missing.isSet() );
    }
    {
        RTSCommanderAIRules missing = full;
        missing._thinkInterval      = Duration::zero();
        SW_EXPECT_FALSE( missing.isSet() );
    }
    for ( int32 RTSCommanderAIRules::* pField : { &RTSCommanderAIRules::_workerTarget, &RTSCommanderAIRules::_productionTarget, &RTSCommanderAIRules::_attackArmySize,
                                                  &RTSCommanderAIRules::_buildSiteMinRadius, &RTSCommanderAIRules::_buildSiteMaxRadius } )
    {
        RTSCommanderAIRules missing = full;
        missing.*pField             = 0;
        SW_EXPECT_FALSE( missing.isSet() );
    }
}

SW_TEST_FILE_END()
