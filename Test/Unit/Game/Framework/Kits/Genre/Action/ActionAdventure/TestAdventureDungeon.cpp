#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureDungeonCatalog.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h"
#include "Game/Framework/Runtime/World/Land/AreaGraph.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Gimmick/GimmickTestUtil.h"

SW_TEST_FILE_BEGIN( TestAdventureDungeon )
using namespace sw;

namespace
{
    /** @struct AdventureDungeonStateTestAccess @brief `AdventureDungeonState` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AdventureDungeonStateTestAccess
    {
        static constexpr const utf8* kAddTriggerImpulse = "addTriggerImpulse";

        static bool addTriggerImpulse( AdventureDungeonState& self, const hashed_string& dungeonID, const hashed_string& nodeID, float32 amount = 1.0f ) { return test::ReflectedMethod<bool( const hashed_string&, const hashed_string&, float32 )>::call( self, kAddTriggerImpulse, dungeonID, nodeID, amount ); }
    };
} // namespace

// AdventureDungeonTest — 던전 규칙: 작은 열쇠 · 보스 열쇠 · 조건 문, 던전마다 따로 세는 열쇠, 상자 보상과 지도 · 나침반, 장치 회로(스위치 · 눌림판 · 시간제 · 횃불), 상태 왕복과 깨진 바이트, 카탈로그 거절.
// 결함: 저장에 없는 던전이 지금 진행을 그대로 물려받았다(새 상태여야 한다) · 겹친 문 · 상자 id 를 말없이 받았다. 키트 Game_ActionAdventure(nogpu).
// 회로 스텝은 0.25 초(2 진수로 맞아떨어진다)라 초를 스텝 수로 센다. 입력은 다음 스텝에 반영된다.

namespace
{
    constexpr const utf8* kDungeonXML = R"(<AdventureDungeons>
  <Dungeon id="forest" region="ForestTemple">
    <Lock id="d1" key="SmallKey" flag="forest.d1"/>
    <Lock id="d2" key="SmallKey" flag="forest.d2"/>
    <Lock id="boss" key="BossKey" consumeKey="false" flag="forest.boss"/>
    <Lock id="crack" flag="forest.crack" requires="flag(bombs)>=1"/>
    <Treasure id="keys" area="hall" item="SmallKey" count="2" flag="forest.keys"/>
    <Treasure id="bossKey" item="BossKey" flag="forest.bossKey"/>
    <Treasure id="map" item="Map" flag="forest.map"/>
    <Treasure id="compass" item="Compass" flag="forest.compass"/>
    <Treasure id="gold" item="Rupee" count="50" flag="forest.gold"/>
    <Gimmick stepTime="0.25">
      <Node id="eye" type="Interaction"/>
      <Node id="eyeOn" type="Latch"/>
      <Node id="eyeFlag" type="Flag" flag="forest.eye"/>
      <Node id="clock" type="Interaction"/>
      <Node id="clockHold" type="Pulse" seconds="2"/>
      <Node id="clockFlag" type="Flag" flag="forest.clock"/>
      <Node id="plate" type="PressurePlate"/>
      <Node id="plateFlag" type="Flag" flag="forest.plate"/>
      <Node id="latch" type="PressurePlate" latch="1"/>
      <Node id="latchFlag" type="Flag" flag="forest.latch"/>
      <Node id="torches" type="Interaction"/>
      <Node id="torchesLit" type="Counter" target="2" window="3"/>
      <Node id="torchesFlag" type="Flag" flag="forest.torches"/>
      <Node id="slowTorches" type="Interaction"/>
      <Node id="slowTorchesLit" type="Counter" target="2"/>
      <Wire from="eye.OnUsed" to="eyeOn.Set"/>
      <Wire from="eyeOn.Out" to="eyeFlag.In"/>
      <Wire from="clock.OnUsed" to="clockHold.In"/>
      <Wire from="clockHold.Out" to="clockFlag.In"/>
      <Wire from="plate.Pressed" to="plateFlag.In"/>
      <Wire from="latch.Pressed" to="latchFlag.In"/>
      <Wire from="torches.OnUsed" to="torchesLit.Count"/>
      <Wire from="torchesLit.Reached" to="torchesFlag.In"/>
      <Wire from="slowTorches.OnUsed" to="slowTorchesLit.Count"/>
    </Gimmick>
  </Dungeon>
  <Dungeon id="cave" region="Cave">
    <Lock id="d1" key="SmallKey" flag="cave.d1"/>
  </Dungeon>
</AdventureDungeons>)";

    const sw::hashed_string kForest{ "forest" };
    const sw::hashed_string kCave{ "cave" };
    const sw::hashed_string kNowhere{ "nowhere" };
    const sw::hashed_string kDoor1{ "d1" };
    const sw::hashed_string kDoor2{ "d2" };
    const sw::hashed_string kBossDoor{ "boss" };
    const sw::hashed_string kCrackDoor{ "crack" };
    const sw::hashed_string kKeysChest{ "keys" };
    const sw::hashed_string kBossKeyChest{ "bossKey" };
    const sw::hashed_string kMapChest{ "map" };
    const sw::hashed_string kCompassChest{ "compass" };
    const sw::hashed_string kGoldChest{ "gold" };
    const sw::hashed_string kEye{ "eye" };
    const sw::hashed_string kClock{ "clock" };
    const sw::hashed_string kPlate{ "plate" };
    const sw::hashed_string kLatch{ "latch" };
    const sw::hashed_string kTorches{ "torches" };
    const sw::hashed_string kSlowTorches{ "slowTorches" };
    constexpr const utf8*   kFlagEye     = "forest.eye";
    constexpr const utf8*   kFlagClock   = "forest.clock";
    constexpr const utf8*   kFlagPlate   = "forest.plate";
    constexpr const utf8*   kFlagLatch   = "forest.latch";
    constexpr const utf8*   kFlagTorches = "forest.torches";

    struct AdventureDungeonTestUtil
    {
        /** @brief 회로를 @p stepCount 스텝(0.25 초씩) 돌립니다. 한 번에 넘기면 한 프레임 상한(0.25 초)에 잘린다. */
        static void runSteps( sw::AdventureDungeonState& state, int32 stepCount, sw::GameFlags& flags )
        {
            for ( int32 step = 0; step < stepCount; ++step )
            {
                state.update( sw::GameSeconds{ 0.25f }, flags );
            }
        }

        /** @brief 노드 @p nodeID 의 출력 @p pPort 입니다. */
        static bool readOutput( const sw::AdventureDungeonState& state, const sw::hashed_string& nodeID, const utf8* pPort )
        {
            const sw::Gimmick*        pCircuit = state.findCircuit( kForest );
            const sw::optional<int32> node     = pCircuit != nullptr ? pCircuit->findNode( nodeID ) : sw::optional<int32>{};
            return node.has_value() && sw::test::GimmickTestUtil::isOutputOn( *pCircuit, *node, sw::hashed_string( pPort ) );
        }

        /** @brief 횃불 Counter @p nodeID 의 켜진 수(int[0])입니다. */
        static int32 readLitCount( const sw::AdventureDungeonState& state, const sw::hashed_string& nodeID )
        {
            const sw::Gimmick*        pCircuit = state.findCircuit( kForest );
            const sw::optional<int32> node     = pCircuit != nullptr ? pCircuit->findNode( nodeID ) : sw::optional<int32>{};
            return node.has_value() ? pCircuit->getIntState( *node, 0 ) : -1;
        }

        /** @brief 던전 하나짜리 바이트를 씁니다. 회로는 노드 @p nodeCount 개로, 모두 id @p nodeID · 종류 @p nodeType · 정수 슬롯 하나(0)입니다. */
        static void writeOneDungeon( sw::Archive& outArchive, const sw::hashed_string& dungeonID, int32 smallKeys, uint8 bBossKey, uint32 nodeCount = 0,
                                     const sw::hashed_string& nodeID = {}, const sw::hashed_string& nodeType = {} )
        {
            outArchive << static_cast<uint32>( 1 );
            sw::StateIO::writeName( outArchive, dungeonID );
            outArchive << smallKeys;
            outArchive << static_cast<int32>( 0 );
            outArchive << bBossKey;
            outArchive << static_cast<uint8>( SW_FALSE );
            outArchive << static_cast<uint8>( SW_FALSE );
            outArchive << static_cast<uint32>( 0 ); // 스텝 번호
            outArchive << 0.0f;                     // 누적 시간
            outArchive << nodeCount;
            for ( uint32 node = 0; node < nodeCount; ++node )
            {
                outArchive << nodeID.getHash();
                outArchive << nodeType.getHash();
                outArchive << static_cast<uint32>( 0 ); // 출력
                outArchive << static_cast<uint32>( 0 ); // 지난 입력
                outArchive << 0.0f;                     // 트리거 값
                outArchive << 0.0f;                     // 충격
                outArchive << static_cast<uint16>( 0 ); // 상태 판
                outArchive << static_cast<uint32>( 0 ); // 실수 슬롯 수
                outArchive << static_cast<uint32>( 1 ); // 정수 슬롯 수
                outArchive << static_cast<int32>( 0 );
            }
        }
    };
} // namespace

/** @brief 던전 표를 읽습니다. 표의 조건이 읽는 플래그(`bombs`)와 문 · 상자 · 회로 Flag 노드의 플래그를 먼저 선언한다. */
template <typename TCatalog>
static bool loadDungeonCatalog( TCatalog& catalog )
{
    sw::test::TestRunner::declareTestFlags( { "bombs", "forest.d1", "forest.d2", "forest.boss", "forest.crack", "forest.keys", "forest.bossKey", "forest.map", "forest.compass", "forest.gold",
                                  "forest.eye", "forest.clock", "forest.plate", "forest.latch", "forest.torches", "cave.d1" } );
    return catalog.loadFromDetachedText( kDungeonXML, "AdventureDungeonTest" );
}

/**
 * @brief [AdventureDungeonTest] 작은 열쇠 문은 열쇠 하나를 쓰고 플래그를 세우며, 다시 열 때 열쇠를 또 쓰지 않는다. 열쇠는 던전마다 따로 센다
 */
SW_TEST_CASE( AdventureDungeonTest, SmallKeysOpenDoorsAndBelongToOneDungeon )
{
    sw::AdventureDungeonCatalog catalog;
    SW_REQUIRE_TRUE( loadDungeonCatalog( catalog ) );
    sw::AdventureDungeonState state{ catalog };
    sw::GameFlags flags;

    SW_EXPECT_TRUE( state.openDoor( kForest, kDoor1, flags ) == sw::AdventureDoorResult::NeedSmallKey );
    SW_EXPECT_TRUE( state.addSmallKey( kForest, 2 ) );
    SW_EXPECT_FALSE( state.addSmallKey( kForest, 0 ) );
    SW_EXPECT_FALSE( state.addSmallKey( kForest, -3 ) );
    SW_EXPECT_FALSE( state.addSmallKey( kNowhere ) );
    SW_EXPECT_EQUAL( 2, state.findProgress( kForest )->_smallKeyCount );

    SW_EXPECT_TRUE( state.openDoor( kCave, kDoor1, flags ) == sw::AdventureDoorResult::NeedSmallKey ); // 다른 던전의 열쇠

    SW_EXPECT_TRUE( state.openDoor( kForest, kDoor1, flags ) == sw::AdventureDoorResult::Opened );
    SW_EXPECT_TRUE( flags.hasFlag( sw::test::TestRunner::declareTestFlag( "forest.d1" ) ) );
    SW_EXPECT_FALSE( flags.hasFlag( sw::test::TestRunner::declareTestFlag( "cave.d1" ) ) );
    SW_EXPECT_TRUE( state.openDoor( kForest, kDoor1, flags ) == sw::AdventureDoorResult::AlreadyOpen );
    SW_EXPECT_EQUAL( 1, state.findProgress( kForest )->_smallKeyCount );
    SW_EXPECT_EQUAL( 1, state.findProgress( kForest )->_smallKeyUsedCount );

    SW_EXPECT_TRUE( state.openDoor( kForest, kDoor2, flags ) == sw::AdventureDoorResult::Opened );
    SW_EXPECT_EQUAL( 0, state.findProgress( kForest )->_smallKeyCount );

    SW_EXPECT_TRUE( state.openDoor( kForest, sw::hashed_string( "ghost" ), flags ) == sw::AdventureDoorResult::UnknownDoor );
    SW_EXPECT_TRUE( state.openDoor( kNowhere, kDoor1, flags ) == sw::AdventureDoorResult::UnknownDoor );

    sw::vector<sw::AdventureDungeonEvent> listEvent;
    state.pollEvents( listEvent );
    SW_EXPECT_EQUAL( 2, sw::VectorUtil::countBy<&sw::AdventureDungeonEvent::_type>( listEvent, sw::AdventureDungeonEventType::DoorOpened ) );
}

/**
 * @brief [AdventureDungeonTest] 보스 문은 보스 열쇠를 쓰지 않고 작은 열쇠로 열리지 않으며, 조건 문은 플래그 식이 참일 때만 열린다
 */
SW_TEST_CASE( AdventureDungeonTest, BossAndConditionDoors )
{
    sw::AdventureDungeonCatalog catalog;
    SW_REQUIRE_TRUE( loadDungeonCatalog( catalog ) );
    sw::AdventureDungeonState state{ catalog };
    sw::GameFlags     flags;
    sw::ItemStackList reward;

    SW_REQUIRE_TRUE( state.addSmallKey( kForest ) );
    SW_EXPECT_TRUE( state.openDoor( kForest, kBossDoor, flags ) == sw::AdventureDoorResult::NeedBossKey );
    SW_EXPECT_EQUAL( 1, state.findProgress( kForest )->_smallKeyCount );
    SW_REQUIRE_TRUE( state.openTreasure( kForest, kBossKeyChest, flags, reward ) );
    SW_EXPECT_TRUE( state.openDoor( kForest, kBossDoor, flags ) == sw::AdventureDoorResult::Opened );
    SW_EXPECT_TRUE( state.findProgress( kForest )->_bBossKey == SW_TRUE );

    SW_EXPECT_TRUE( state.openDoor( kForest, kCrackDoor, flags ) == sw::AdventureDoorResult::ConditionNotMet );
    flags.setFlag( sw::test::TestRunner::declareTestFlag( "bombs" ), 1 );
    SW_EXPECT_TRUE( state.openDoor( kForest, kCrackDoor, flags ) == sw::AdventureDoorResult::Opened );
}

/**
 * @brief [AdventureDungeonTest] 던전 아이템은 던전이 가져가고 나머지는 보상으로 나오며, 같은 상자는 한 번만 열린다. 모르는 상자 · 던전은 거짓이다
 */
SW_TEST_CASE( AdventureDungeonTest, TreasuresGoToTheDungeonOrTheReward )
{
    sw::AdventureDungeonCatalog catalog;
    SW_REQUIRE_TRUE( loadDungeonCatalog( catalog ) );
    sw::AdventureDungeonState state{ catalog };
    sw::GameFlags     flags;
    sw::ItemStackList reward;

    SW_EXPECT_TRUE( state.openTreasure( kForest, kKeysChest, flags, reward ) );
    SW_EXPECT_EQUAL( 2, state.findProgress( kForest )->_smallKeyCount );
    SW_EXPECT_TRUE( reward.isEmpty() );
    SW_EXPECT_FALSE( state.openTreasure( kForest, kKeysChest, flags, reward ) );
    SW_EXPECT_EQUAL( 2, state.findProgress( kForest )->_smallKeyCount );

    SW_EXPECT_TRUE( state.openTreasure( kForest, kGoldChest, flags, reward ) );
    SW_EXPECT_EQUAL( 50, reward.getItemCount( sw::hashed_string( "Rupee" ) ) );

    SW_EXPECT_FALSE( state.openTreasure( kForest, sw::hashed_string( "ghost" ), flags, reward ) );
    SW_EXPECT_FALSE( state.openTreasure( kNowhere, kKeysChest, flags, reward ) );

    sw::vector<sw::AdventureDungeonEvent> listEvent;
    state.pollEvents( listEvent );
    SW_REQUIRE_EQUAL( size_t( 2 ), listEvent.size() );
    SW_EXPECT_TRUE( listEvent[1]._type == sw::AdventureDungeonEventType::TreasureOpened );
    SW_EXPECT_EQUAL( sw::hashed_string( "Rupee" ), listEvent[1]._item );
    SW_EXPECT_EQUAL( 50, listEvent[1]._count );
}

/**
 * @brief [AdventureDungeonTest] 지도가 있어야 던전 지역만 드러나고, 나침반이 있어야 아직 열지 않은 상자를 표시한다(이미 연 상자는 빠진다)
 */
SW_TEST_CASE( AdventureDungeonTest, MapRevealsAndCompassMarks )
{
    sw::AdventureDungeonCatalog catalog;
    SW_REQUIRE_TRUE( loadDungeonCatalog( catalog ) );
    sw::AdventureDungeonState state{ catalog };
    sw::GameFlags     flags;
    sw::ItemStackList reward;

    sw::AreaGraph graph;
    sw::AreaDef   hall;
    hall._id     = sw::hashed_string( "hall" );
    hall._region = sw::hashed_string( "ForestTemple" );
    SW_REQUIRE_TRUE( graph.addArea( hall ) );
    sw::AreaDef outside;
    outside._id     = sw::hashed_string( "outside" );
    outside._region = sw::hashed_string( "Field" );
    SW_REQUIRE_TRUE( graph.addArea( outside ) );

    SW_EXPECT_EQUAL( 0, state.revealMap( kForest, graph ) );
    SW_EXPECT_FALSE( graph.isDiscovered( sw::hashed_string( "hall" ) ) );
    SW_EXPECT_EQUAL( 0, state.revealMap( kNowhere, graph ) );
    SW_REQUIRE_TRUE( state.openTreasure( kForest, kMapChest, flags, reward ) );
    SW_EXPECT_EQUAL( 1, state.revealMap( kForest, graph ) );
    SW_EXPECT_TRUE( graph.isDiscovered( sw::hashed_string( "hall" ) ) );
    SW_EXPECT_FALSE( graph.isDiscovered( sw::hashed_string( "outside" ) ) );
    SW_EXPECT_EQUAL( 0, state.revealMap( kForest, graph ) );

    sw::vector<const sw::AdventureTreasureDef*> listMarker;
    listMarker.push_back( nullptr );
    state.collectCompassMarker( kForest, flags, listMarker );
    SW_EXPECT_TRUE( listMarker.empty() );
    SW_REQUIRE_TRUE( state.openTreasure( kForest, kCompassChest, flags, reward ) );
    state.collectCompassMarker( kForest, flags, listMarker );
    SW_REQUIRE_EQUAL( size_t( 3 ), listMarker.size() ); // keys · bossKey · gold
    SW_EXPECT_EQUAL( kKeysChest, listMarker[0]->_id );
    SW_EXPECT_EQUAL( sw::hashed_string( "hall" ), listMarker[0]->_area );
    SW_EXPECT_EQUAL( kGoldChest, listMarker[2]->_id );
    SW_EXPECT_TRUE( reward.isEmpty() );
}

/**
 * @brief [AdventureDungeonTest] 스위치(Interaction → Latch)는 다음 스텝에 켜져 그대로 남고 플래그를 세운다. 트리거가 아닌 노드 · 모르는 노드 · 던전에는 입력을 넣지 못한다
 */
SW_TEST_CASE( AdventureDungeonTest, SwitchesStayOn )
{
    sw::AdventureDungeonCatalog catalog;
    SW_REQUIRE_TRUE( loadDungeonCatalog( catalog ) );
    sw::AdventureDungeonState state{ catalog };
    sw::GameFlags flags;

    SW_EXPECT_TRUE( AdventureDungeonStateTestAccess::addTriggerImpulse( state, kForest, kEye ) );
    SW_EXPECT_FALSE( flags.hasFlag( sw::test::TestRunner::declareTestFlag( kFlagEye ) ) ); // 입력은 다음 스텝에 반영된다
    AdventureDungeonTestUtil::runSteps( state, 1, flags );
    SW_EXPECT_TRUE( AdventureDungeonTestUtil::readOutput( state, sw::hashed_string( "eyeFlag" ), "On" ) );
    SW_EXPECT_TRUE( flags.hasFlag( sw::test::TestRunner::declareTestFlag( kFlagEye ) ) );
    SW_EXPECT_TRUE( AdventureDungeonStateTestAccess::addTriggerImpulse( state, kForest, kEye ) ); // 켜진 채 다시 쳐도 알림은 하나다
    AdventureDungeonTestUtil::runSteps( state, 40, flags );
    SW_EXPECT_TRUE( flags.hasFlag( sw::test::TestRunner::declareTestFlag( kFlagEye ) ) );

    SW_EXPECT_FALSE( AdventureDungeonStateTestAccess::addTriggerImpulse( state, kForest, sw::hashed_string( "eyeOn" ) ) ); // 연산자
    SW_EXPECT_FALSE( AdventureDungeonStateTestAccess::addTriggerImpulse( state, kForest, sw::hashed_string( "ghost" ) ) );
    SW_EXPECT_FALSE( AdventureDungeonStateTestAccess::addTriggerImpulse( state, kNowhere, kEye ) );
    SW_EXPECT_FALSE( state.setTriggerValue( kNowhere, kPlate, 1.0f ) );
    SW_EXPECT_TRUE( state.findCircuit( kNowhere ) == nullptr );
    SW_EXPECT_FALSE( state.findCircuit( kCave )->isBuilt() ); // 장치 없는 던전

    sw::vector<sw::AdventureDungeonEvent> listEvent;
    state.pollEvents( listEvent );
    SW_REQUIRE_EQUAL( size_t( 1 ), listEvent.size() );
    SW_EXPECT_TRUE( listEvent[0]._type == sw::AdventureDungeonEventType::DeviceActivated );
    SW_EXPECT_EQUAL( sw::hashed_string( "eyeFlag" ), listEvent[0]._id );
}

/**
 * @brief [AdventureDungeonTest] 시간제 스위치(Interaction → Pulse 2 초 = 8 스텝)는 친 스텝부터 8 스텝 켜져 있다가 꺼지고, 다시 치면 처음부터 센다. 0 · 음수 시간은 흐르지 않는다
 */
SW_TEST_CASE( AdventureDungeonTest, TimedSwitchExpiresAndRestarts )
{
    sw::AdventureDungeonCatalog catalog;
    SW_REQUIRE_TRUE( loadDungeonCatalog( catalog ) );
    sw::AdventureDungeonState state{ catalog };
    sw::GameFlags flags;

    SW_REQUIRE_TRUE( AdventureDungeonStateTestAccess::addTriggerImpulse( state, kForest, kClock ) );
    AdventureDungeonTestUtil::runSteps( state, 4, flags );
    SW_EXPECT_TRUE( flags.hasFlag( sw::test::TestRunner::declareTestFlag( kFlagClock ) ) );
    SW_REQUIRE_TRUE( AdventureDungeonStateTestAccess::addTriggerImpulse( state, kForest, kClock ) ); // 다시 8 스텝
    state.update( sw::GameSeconds{ 0.0f }, flags );
    state.update( sw::GameSeconds{ -5.0f }, flags );
    AdventureDungeonTestUtil::runSteps( state, 8, flags );
    SW_EXPECT_TRUE( flags.hasFlag( sw::test::TestRunner::declareTestFlag( kFlagClock ) ) );
    AdventureDungeonTestUtil::runSteps( state, 1, flags );
    SW_EXPECT_FALSE( AdventureDungeonTestUtil::readOutput( state, sw::hashed_string( "clockFlag" ), "On" ) );
    SW_EXPECT_FALSE( flags.hasFlag( sw::test::TestRunner::declareTestFlag( kFlagClock ) ) );

    sw::vector<sw::AdventureDungeonEvent> listEvent;
    state.pollEvents( listEvent );
    SW_EXPECT_EQUAL( 1, sw::VectorUtil::countBy<&sw::AdventureDungeonEvent::_type>( listEvent, sw::AdventureDungeonEventType::DeviceActivated ) );
    SW_EXPECT_EQUAL( 1, sw::VectorUtil::countBy<&sw::AdventureDungeonEvent::_type>( listEvent, sw::AdventureDungeonEventType::DeviceDeactivated ) );
}

/**
 * @brief [AdventureDungeonTest] 눌림판은 누르는 동안만 켜지고, 걸쇠 눌림판(latch="1")은 한 번 눌리면 남는다
 */
SW_TEST_CASE( AdventureDungeonTest, PressurePlatesAndLatches )
{
    sw::AdventureDungeonCatalog catalog;
    SW_REQUIRE_TRUE( loadDungeonCatalog( catalog ) );
    sw::AdventureDungeonState state{ catalog };
    sw::GameFlags flags;

    SW_REQUIRE_TRUE( state.setTriggerValue( kForest, kPlate, 1.0f ) );
    AdventureDungeonTestUtil::runSteps( state, 1, flags );
    SW_EXPECT_TRUE( flags.hasFlag( sw::test::TestRunner::declareTestFlag( kFlagPlate ) ) );
    SW_REQUIRE_TRUE( state.setTriggerValue( kForest, kPlate, 0.0f ) );
    AdventureDungeonTestUtil::runSteps( state, 1, flags );
    SW_EXPECT_FALSE( flags.hasFlag( sw::test::TestRunner::declareTestFlag( kFlagPlate ) ) );

    SW_REQUIRE_TRUE( state.setTriggerValue( kForest, kLatch, 1.0f ) );
    AdventureDungeonTestUtil::runSteps( state, 1, flags );
    SW_REQUIRE_TRUE( state.setTriggerValue( kForest, kLatch, 0.0f ) );
    AdventureDungeonTestUtil::runSteps( state, 4, flags );
    SW_EXPECT_TRUE( flags.hasFlag( sw::test::TestRunner::declareTestFlag( kFlagLatch ) ) );

    sw::vector<sw::AdventureDungeonEvent> listEvent;
    state.pollEvents( listEvent );
    SW_EXPECT_EQUAL( 2, sw::VectorUtil::countBy<&sw::AdventureDungeonEvent::_type>( listEvent, sw::AdventureDungeonEventType::DeviceActivated ) );
    SW_EXPECT_EQUAL( 1, sw::VectorUtil::countBy<&sw::AdventureDungeonEvent::_type>( listEvent, sw::AdventureDungeonEventType::DeviceDeactivated ) );
}

/**
 * @brief [AdventureDungeonTest] 횃불(Interaction → Counter window 3 초 = 12 스텝)은 첫 불을 붙인 스텝부터 12 스텝 안에 다 켜야 풀리고, 못 켜면 0 으로 돌아가며, 풀린 뒤에는 시간이 지나도 꺼지지 않는다
 */
SW_TEST_CASE( AdventureDungeonTest, TorchGroupsNeedAllTorchesInTime )
{
    sw::AdventureDungeonCatalog catalog;
    SW_REQUIRE_TRUE( loadDungeonCatalog( catalog ) );
    sw::AdventureDungeonState state{ catalog };
    sw::GameFlags           flags;
    const sw::hashed_string lit( "torchesLit" );

    SW_EXPECT_TRUE( AdventureDungeonStateTestAccess::addTriggerImpulse( state, kForest, kTorches ) );
    AdventureDungeonTestUtil::runSteps( state, 8, flags );
    SW_EXPECT_EQUAL( 1, AdventureDungeonTestUtil::readLitCount( state, lit ) );
    AdventureDungeonTestUtil::runSteps( state, 3, flags );
    SW_EXPECT_EQUAL( 1, AdventureDungeonTestUtil::readLitCount( state, lit ) );
    AdventureDungeonTestUtil::runSteps( state, 1, flags ); // 12 스텝째에 창이 닫힌다
    SW_EXPECT_EQUAL( 0, AdventureDungeonTestUtil::readLitCount( state, lit ) );
    SW_EXPECT_TRUE( AdventureDungeonTestUtil::readOutput( state, lit, "OnFail" ) );
    SW_EXPECT_FALSE( flags.hasFlag( sw::test::TestRunner::declareTestFlag( kFlagTorches ) ) );

    SW_EXPECT_TRUE( AdventureDungeonStateTestAccess::addTriggerImpulse( state, kForest, kTorches ) );
    AdventureDungeonTestUtil::runSteps( state, 8, flags ); // 첫 불에서 창이 다시 열린다
    SW_EXPECT_TRUE( AdventureDungeonStateTestAccess::addTriggerImpulse( state, kForest, kTorches ) );
    AdventureDungeonTestUtil::runSteps( state, 1, flags );
    SW_EXPECT_TRUE( AdventureDungeonTestUtil::readOutput( state, lit, "Reached" ) );
    SW_EXPECT_TRUE( flags.hasFlag( sw::test::TestRunner::declareTestFlag( kFlagTorches ) ) );
    AdventureDungeonTestUtil::runSteps( state, 400, flags );
    SW_EXPECT_TRUE( flags.hasFlag( sw::test::TestRunner::declareTestFlag( kFlagTorches ) ) );
    SW_EXPECT_EQUAL( 2, AdventureDungeonTestUtil::readLitCount( state, lit ) );

    // 창이 없는 Counter 는 기다려도 0 으로 돌아가지 않는다.
    SW_EXPECT_TRUE( AdventureDungeonStateTestAccess::addTriggerImpulse( state, kForest, kSlowTorches ) );
    AdventureDungeonTestUtil::runSteps( state, 400, flags );
    SW_EXPECT_EQUAL( 1, AdventureDungeonTestUtil::readLitCount( state, sw::hashed_string( "slowTorchesLit" ) ) );
}

/**
 * @brief [AdventureDungeonTest] 카탈로그 없이 만들 수 없고(기본 생성자 없음), 갓 만든 상태는 진행과 알림이 비어 있다
 */
SW_TEST_CASE( AdventureDungeonTest, FreshStateIsEmpty )
{
    static_assert( std::is_default_constructible_v<sw::AdventureDungeonState> == false, "AdventureDungeonState 는 카탈로그와 함께만 만든다" );
    sw::AdventureDungeonCatalog catalog;
    SW_REQUIRE_TRUE( loadDungeonCatalog( catalog ) );
    sw::AdventureDungeonState state{ catalog };
    SW_EXPECT_EQUAL( 0, state.findProgress( kForest )->_smallKeyCount );
    SW_EXPECT_FALSE( AdventureDungeonTestUtil::readOutput( state, sw::hashed_string( "eyeOn" ), "Out" ) );
    sw::vector<sw::AdventureDungeonEvent> listEvent;
    state.pollEvents( listEvent );
    SW_EXPECT_TRUE( listEvent.empty() );
}

/**
 * @brief [AdventureDungeonTest] 쓰고 읽으면 열쇠 · 회로 상태(시간제 스위치 남은 스텝 · 횃불 수와 창)까지 이어져 원본과 같은 스텝에 꺼지고, 쌓인 알림은 비운다
 */
SW_TEST_CASE( AdventureDungeonTest, StateRoundTripResumes )
{
    sw::AdventureDungeonCatalog catalog;
    SW_REQUIRE_TRUE( loadDungeonCatalog( catalog ) );
    sw::AdventureDungeonState original{ catalog };
    sw::GameFlags flags;
    SW_REQUIRE_TRUE( original.addSmallKey( kCave, 3 ) );
    SW_REQUIRE_TRUE( AdventureDungeonStateTestAccess::addTriggerImpulse( original, kForest, kClock ) );
    SW_REQUIRE_TRUE( AdventureDungeonStateTestAccess::addTriggerImpulse( original, kForest, kTorches ) );
    AdventureDungeonTestUtil::runSteps( original, 4, flags );

    sw::Archive written;
    original.writeState( written );
    sw::AdventureDungeonState restored{ catalog };
    SW_REQUIRE_TRUE( restored.addSmallKey( kForest ) );
    sw::Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );

    SW_EXPECT_EQUAL( 3, restored.findProgress( kCave )->_smallKeyCount );
    SW_EXPECT_EQUAL( 0, restored.findProgress( kForest )->_smallKeyCount );
    SW_EXPECT_EQUAL( 1, AdventureDungeonTestUtil::readLitCount( restored, sw::hashed_string( "torchesLit" ) ) );
    SW_EXPECT_TRUE( AdventureDungeonTestUtil::readOutput( restored, sw::hashed_string( "clockFlag" ), "On" ) );
    SW_EXPECT_EQUAL( original.findCircuit( kForest )->computeStateHash(), restored.findCircuit( kForest )->computeStateHash() );
    sw::vector<sw::AdventureDungeonEvent> listEvent;
    restored.pollEvents( listEvent );
    SW_EXPECT_TRUE( listEvent.empty() );

    sw::GameFlags restoredFlags = flags;
    AdventureDungeonTestUtil::runSteps( restored, 4, restoredFlags ); // 원본에서 4 스텝 지났으니 8 스텝 시간제의 마지막 스텝이다
    SW_EXPECT_TRUE( restoredFlags.hasFlag( sw::test::TestRunner::declareTestFlag( kFlagClock ) ) );
    AdventureDungeonTestUtil::runSteps( restored, 1, restoredFlags );
    SW_EXPECT_FALSE( restoredFlags.hasFlag( sw::test::TestRunner::declareTestFlag( kFlagClock ) ) );
    AdventureDungeonTestUtil::runSteps( restored, 2, restoredFlags );
    SW_EXPECT_EQUAL( 1, AdventureDungeonTestUtil::readLitCount( restored, sw::hashed_string( "torchesLit" ) ) );
    AdventureDungeonTestUtil::runSteps( restored, 1, restoredFlags ); // 12 스텝 창도 닫힌다
    SW_EXPECT_EQUAL( 0, AdventureDungeonTestUtil::readLitCount( restored, sw::hashed_string( "torchesLit" ) ) );
}

/**
 * @brief [AdventureDungeonTest] 결함: 저장에 없는 던전이 지금 진행(열쇠)을 그대로 물려받아 다른 판의 진행이 섞였다. 저장에 있는 던전만 읽고 나머지는 새 상태다
 */
SW_TEST_CASE( AdventureDungeonTest, DungeonsMissingFromTheSaveStartFresh )
{
    sw::AdventureDungeonCatalog catalog;
    SW_REQUIRE_TRUE( loadDungeonCatalog( catalog ) );
    sw::AdventureDungeonState state{ catalog };
    sw::GameFlags flags;
    SW_REQUIRE_TRUE( state.addSmallKey( kForest, 5 ) );
    SW_REQUIRE_TRUE( AdventureDungeonStateTestAccess::addTriggerImpulse( state, kForest, kEye ) );
    AdventureDungeonTestUtil::runSteps( state, 1, flags );

    sw::Archive written;
    AdventureDungeonTestUtil::writeOneDungeon( written, kCave, 2, SW_FALSE );
    sw::Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( state.readState( reading ) );
    SW_EXPECT_EQUAL( 2, state.findProgress( kCave )->_smallKeyCount );
    SW_EXPECT_EQUAL( 0, state.findProgress( kForest )->_smallKeyCount );
    SW_EXPECT_FALSE( AdventureDungeonTestUtil::readOutput( state, sw::hashed_string( "eyeOn" ), "Out" ) );
}

/**
 * @brief [AdventureDungeonTest] 세이브 뒤 회로에서 지운 노드는 버리고 읽는다. 같은 id 인데 종류가 바뀐 노드는 거절한다(`GimmickStateMatch::Mismatch`)
 */
SW_TEST_CASE( AdventureDungeonTest, CircuitStateMatchesNodesByID )
{
    sw::AdventureDungeonCatalog catalog;
    SW_REQUIRE_TRUE( loadDungeonCatalog( catalog ) );
    sw::AdventureDungeonState state{ catalog };
    SW_REQUIRE_TRUE( state.addSmallKey( kForest, 5 ) );

    sw::Archive removedNode; // 동굴 회로에는 노드가 없다 — 지운 노드다
    AdventureDungeonTestUtil::writeOneDungeon( removedNode, kCave, 1, SW_FALSE, 1, sw::hashed_string( "gone" ), sw::hashed_string( "Interaction" ) );
    sw::Archive removedReading( removedNode.getData(), removedNode.getSize() );
    SW_EXPECT_TRUE( state.readState( removedReading ) );
    SW_EXPECT_EQUAL( 1, state.findProgress( kCave )->_smallKeyCount );

    SW_REQUIRE_TRUE( state.addSmallKey( kForest, 5 ) );
    sw::Archive changedType; // eye 는 Interaction 이다
    AdventureDungeonTestUtil::writeOneDungeon( changedType, kForest, 0, SW_FALSE, 1, kEye, sw::hashed_string( "Latch" ) );
    sw::Archive changedReading( changedType.getData(), changedType.getSize() );
    SW_EXPECT_FALSE( state.readState( changedReading ) );
    SW_EXPECT_EQUAL( 5, state.findProgress( kForest )->_smallKeyCount );
}

/**
 * @brief [AdventureDungeonTest] 모르는 던전 · 음수 열쇠 · 깨진 표시 · 잘린 바이트를 거절하고 지금 상태를 그대로 둔다
 */
SW_TEST_CASE( AdventureDungeonTest, ReadRejectsBrokenBytes )
{
    sw::AdventureDungeonCatalog catalog;
    SW_REQUIRE_TRUE( loadDungeonCatalog( catalog ) );
    sw::AdventureDungeonState state{ catalog };
    SW_REQUIRE_TRUE( state.addSmallKey( kForest, 5 ) );

    const auto expectRejected = [&state]( const sw::Archive& written )
    {
        sw::Archive reading( written.getData(), written.getSize() );
        SW_EXPECT_FALSE( state.readState( reading ) );
        SW_EXPECT_EQUAL( 5, state.findProgress( kForest )->_smallKeyCount );
    };

    sw::Archive unknownDungeon;
    AdventureDungeonTestUtil::writeOneDungeon( unknownDungeon, kNowhere, 0, SW_FALSE );
    expectRejected( unknownDungeon );

    sw::Archive negativeKeys;
    AdventureDungeonTestUtil::writeOneDungeon( negativeKeys, kCave, -1, SW_FALSE );
    expectRejected( negativeKeys );

    sw::Archive badFlag;
    AdventureDungeonTestUtil::writeOneDungeon( badFlag, kCave, 0, 2 );
    expectRejected( badFlag );

    sw::AdventureDungeonState source{ catalog };
    sw::Archive written;
    source.writeState( written );
    sw::Archive truncated( written.getData(), written.getSize() - 1 );
    SW_EXPECT_FALSE( state.readState( truncated ) );
    SW_EXPECT_EQUAL( 5, state.findProgress( kForest )->_smallKeyCount );
}

/**
 * @brief [AdventureDungeonCatalogTest] 던전 열쇠가 아닌 열쇠 · 다이얼 번호를 적은 문, 모르는 노드 종류 · 플래그 없는 Flag 노드, 회로 둘, 필수 칸이 빠진 원소는 던전마다 오류를 남기고 파일째 거절한다(카탈로그는 전부 아니면 없음)
 */
SW_TEST_CASE( AdventureDungeonCatalogTest, BrokenDungeonsAreSkipped )
{
    SW_EXPECT_LOG( "AdventureDungeon.DoorKeyNotDungeonKey" );
    SW_EXPECT_LOG( "AdventureDungeon.DoorHasCode" );
    SW_EXPECT_LOG( "AdventureDungeon.SecondCircuit" );
    SW_EXPECT_LOG( "AdventureDungeon.DungeonIdErrorsNot" );
    SW_EXPECT_LOG( "XMLFields.RequiredFieldMissing" );
    SW_EXPECT_LOG( "Validation.Issue" ); // 회로 검증의 글(`Gimmick::validate`)

    sw::test::TestRunner::declareTestFlags( { "f" } );
    sw::AdventureDungeonCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<AdventureDungeons>
  <Dungeon id="itemKey" region="r"><Lock id="d" key="Rupee" flag="f"/></Dungeon>
  <Dungeon id="dial" region="r"><Lock id="d" code="1 2" flag="f"/></Dungeon>
  <Dungeon id="unknownType" region="r"><Gimmick><Node id="d" type="TorchGroup"/></Gimmick></Dungeon>
  <Dungeon id="emptyFlag" region="r"><Gimmick><Node id="d" type="Flag"/></Gimmick></Dungeon>
  <Dungeon id="twoCircuits" region="r"><Gimmick><Node id="a" type="Signal"/></Gimmick><Gimmick><Node id="b" type="Signal"/></Gimmick></Dungeon>
  <Dungeon id="noFlag" region="r"><Lock id="d"/></Dungeon>
  <Dungeon id="fine" region="r"><Lock id="d" flag="f"/></Dungeon>
</AdventureDungeons>)",
                                                   "broken" ) );
    SW_EXPECT_TRUE( catalog.isEmpty() );

    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<AdventureDungeons><Dungeon id="fine" region="r"><Lock id="d" flag="f"/></Dungeon></AdventureDungeons>)", "fine" ) );
    SW_EXPECT_TRUE( catalog.find( sw::hashed_string( "fine" ) ) != nullptr );
}

/**
 * @brief [AdventureDungeonCatalogTest] 결함: 같은 id 의 문 · 상자 · 회로 노드를 말없이 받아 뒤의 것에 영영 닿지 못했다. 종류가 다르면 같은 이름을 써도 된다
 */
SW_TEST_CASE( AdventureDungeonCatalogTest, DuplicateIdsInsideADungeonAreRejected )
{
    SW_EXPECT_LOG( "AdventureDungeon.DuplicateId" );
    SW_EXPECT_LOG( "AdventureDungeon.DungeonIdErrorsNot" );
    SW_EXPECT_LOG( "Validation.Issue" ); // 겹친 노드 id 는 회로 검증이 잡는다

    sw::test::TestRunner::declareTestFlags( { "a", "b" } );
    sw::AdventureDungeonCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<AdventureDungeons>
  <Dungeon id="doors" region="r"><Lock id="d" flag="a"/><Lock id="d" flag="b"/></Dungeon>
  <Dungeon id="chests" region="r"><Treasure id="t" item="x" flag="a"/><Treasure id="t" item="y" flag="b"/></Dungeon>
  <Dungeon id="devices" region="r"><Gimmick><Node id="s" type="Signal"/><Node id="s" type="Signal"/></Gimmick></Dungeon>
</AdventureDungeons>)",
                                                   "duplicates" ) );
    SW_EXPECT_TRUE( catalog.isEmpty() ); // 전부 아니면 없음: 겹친 던전 하나로 파일째 거절한다

    SW_REQUIRE_TRUE( catalog.loadFromDetachedText(
        R"(<AdventureDungeons><Dungeon id="fine" region="r"><Lock id="n" flag="a"/><Treasure id="n" item="x" flag="b"/><Gimmick><Node id="n" type="Signal"/></Gimmick></Dungeon></AdventureDungeons>)",
        "fine" ) );
    SW_EXPECT_TRUE( catalog.find( sw::hashed_string( "fine" ) ) != nullptr );
}

/**
 * @brief [AdventureDungeonTest] 장치(`<Device>`)는 손이 닿는 가장 가까운 것을 쓰고, 도구 플래그가 있어야 움직이며, 쓴 다음 회로 스텝에 풀린 플래그가 켜진다. 장치 id 가 곧 회로의 트리거 노드다
 */
SW_TEST_CASE( AdventureDungeonTest, DevicesNeedTheirToolAndFeedTheCircuit )
{
    sw::test::TestRunner::declareTestFlags( { "sluice.tool", "sluice.drained", "sluice.lever" } );
    sw::AdventureDungeonCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<AdventureDungeons>
  <Dungeon id="sluice" region="Sluice">
    <Device id="wheel" at="4,0" needs="sluice.tool"/>
    <Device id="lever" at="10,0"/>
    <Gimmick stepTime="0.25">
      <Node id="wheelOn" type="Latch"/>
      <Node id="drained" type="Flag" flag="sluice.drained"/>
      <Node id="leverOn" type="Latch"/>
      <Node id="leverFlag" type="Flag" flag="sluice.lever"/>
      <Wire from="wheel.OnUsed" to="wheelOn.Set"/>
      <Wire from="wheelOn.Out" to="drained.In"/>
      <Wire from="lever.OnUsed" to="leverOn.Set"/>
      <Wire from="leverOn.Out" to="leverFlag.In"/>
    </Gimmick>
  </Dungeon>
</AdventureDungeons>)",
                                                  "devices" ) );
    const sw::hashed_string   dungeonID{ "sluice" };
    const sw::FlagName        toolFlag    = sw::test::TestRunner::declareTestFlag( "sluice.tool" );
    const sw::FlagName        drainedFlag = sw::test::TestRunner::declareTestFlag( "sluice.drained" );
    sw::AdventureDungeonState state{ catalog };
    sw::GameFlags             flags;

    SW_EXPECT_NULL( state.useDevice( dungeonID, sw::float2{ 7.0f, 0.0f }, 1.5f, flags )._pDevice ); // 둘 다 손이 닿지 않는다
    SW_EXPECT_NULL( state.useDevice( kNowhere, sw::float2{ 4.0f, 0.0f }, 1.5f, flags )._pDevice );

    const sw::AdventureDungeonState::DeviceUse bareHanded = state.useDevice( dungeonID, sw::float2{ 4.5f, 0.0f }, 1.5f, flags );
    SW_REQUIRE_NOT_NULL( bareHanded._pDevice );
    SW_EXPECT_EQUAL( sw::hashed_string( "wheel" ), bareHanded._pDevice->_id );
    SW_EXPECT_FALSE( bareHanded._bUsed ); // 도구가 없다
    AdventureDungeonTestUtil::runSteps( state, 2, flags );
    SW_EXPECT_FALSE( flags.hasFlag( drainedFlag ) );

    flags.setFlag( toolFlag, 1 );
    const sw::AdventureDungeonState::DeviceUse nearest = state.useDevice( dungeonID, sw::float2{ 5.0f, 0.0f }, 10.0f, flags ); // 둘 다 닿지만 바퀴가 가깝다
    SW_REQUIRE_NOT_NULL( nearest._pDevice );
    SW_EXPECT_EQUAL( sw::hashed_string( "wheel" ), nearest._pDevice->_id );
    SW_EXPECT_TRUE( nearest._bUsed );
    SW_EXPECT_FALSE( flags.hasFlag( drainedFlag ) ); // 입력은 다음 스텝에 반영된다
    AdventureDungeonTestUtil::runSteps( state, 1, flags );
    SW_EXPECT_TRUE( flags.hasFlag( drainedFlag ) );
    SW_EXPECT_FALSE( flags.hasFlag( sw::test::TestRunner::declareTestFlag( "sluice.lever" ) ) );

    SW_EXPECT_TRUE( state.useDevice( dungeonID, sw::float2{ 10.5f, 0.0f }, 1.5f, flags )._bUsed ); // 도구를 적지 않은 장치는 맨손으로 움직인다
    AdventureDungeonTestUtil::runSteps( state, 1, flags );
    SW_EXPECT_TRUE( flags.hasFlag( sw::test::TestRunner::declareTestFlag( "sluice.lever" ) ) );
}

/** @brief [AdventureDungeonCatalogTest] 회로 없이 놓은 장치는 써도 아무 일이 없으므로 파일째 거절하고, 회로의 노드와 id 가 겹친 장치는 회로 검증이 거절한다 */
SW_TEST_CASE( AdventureDungeonCatalogTest, DevicesNeedACircuitAndTheirOwnID )
{
    SW_EXPECT_LOG( "AdventureDungeon.DeviceWithoutCircuit" );
    SW_EXPECT_LOG( "AdventureDungeon.DungeonIdErrorsNot" );
    SW_EXPECT_LOG( "Validation.Issue" ); // 겹친 노드 id 는 회로 검증이 잡는다

    sw::AdventureDungeonCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<AdventureDungeons><Dungeon id="loose" region="r"><Device id="wheel" at="0,0"/></Dungeon></AdventureDungeons>)", "loose" ) );
    SW_EXPECT_FALSE( catalog.loadFromDetachedText(
        R"(<AdventureDungeons><Dungeon id="twice" region="r"><Device id="wheel" at="0,0"/><Gimmick><Node id="wheel" type="Signal"/></Gimmick></Dungeon></AdventureDungeons>)", "twice" ) );
    SW_EXPECT_TRUE( catalog.isEmpty() );
}

SW_TEST_FILE_END()
