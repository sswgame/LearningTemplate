// SkirmishMatchTest — RTS 교전 한 판의 규칙(nogpu): 지도 데이터(절벽 레이어 · 시작 지점 · 배치)가 판을 정하고, 필수 칸이 빠지거나 놓을 수 없으면 판을 열지 않음,
// 같은 입력의 두 판(락스텝)이 같은 체크섬을 내고 상태를 쓰고 읽은 판도 같은 체크섬을 냄. 걸음을 돌리는 판은 두 쪽 모두 사람이라 컴퓨터 상대(행동 트리)는 돌지 않는다.
#include "pch.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSCatalog.h"
#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/SkirmishMatch.h"
#include "Game/Framework/Runtime/Character/AI/BehaviorTreeAsset.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSTestWorld.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestSkirmishMatch )

using namespace sw;

namespace
{
    /** @struct SkirmishMatchTestAccess @brief `SkirmishMatch` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SkirmishMatchTestAccess
    {
        static constexpr const utf8* kIsMatchEnded = "isMatchEnded";

        static bool isMatchEnded( const SkirmishMatch& self ) { return test::ReflectedMethod<bool()>::call( self, kIsMatchEnded ); }
    };

    constexpr const utf8* kSkirmishUnitXML = R"(
  <Unit id="minerals" name="minerals" type="Resource" resource="Minerals" amount="1500" footprint="1"/>
  <Unit id="rich_minerals" name="rich_minerals" type="Resource" resource="Minerals" amount="900" footprint="1"/>
  <Unit id="geyser" name="geyser" type="Resource" resource="Gas" amount="2500" footprint="2" needsExtractor="true"/>
  <Unit id="command_center" name="command_center" type="Building" hp="1500" armor="1" footprint="4" depot="true" provides="10" producedBy="worker" buildTime="75" sight="10"><Cost resource="Minerals" amount="400"/></Unit>
  <Unit id="worker" name="worker" hp="60" speed="2.8" radius="0.35" damage="5" range="0.2" cooldown="1.1" worker="true" producedBy="command_center" supply="1" buildTime="13" gatherTime="2.8" cargo="8" sight="7"><Cost resource="Minerals" amount="50"/></Unit>)";

    /** @brief 간헐천이 없는 카탈로그 — 맵 배치가 놓는 유닛이 빠졌다. */
    constexpr const utf8* kNoGeyserUnitXML = R"(
  <Unit id="minerals" name="minerals" type="Resource" resource="Minerals" amount="1500" footprint="1"/>
  <Unit id="rich_minerals" name="rich_minerals" type="Resource" resource="Minerals" amount="900" footprint="1"/>
  <Unit id="command_center" name="command_center" type="Building" hp="1500" armor="1" footprint="4" depot="true" provides="10" producedBy="worker" buildTime="75" sight="10"><Cost resource="Minerals" amount="400"/></Unit>
  <Unit id="worker" name="worker" hp="60" speed="2.8" radius="0.35" damage="5" range="0.2" cooldown="1.1" worker="true" producedBy="command_center" supply="1" buildTime="13" gatherTime="2.8" cargo="8" sight="7"><Cost resource="Minerals" amount="50"/></Unit>)";

    /** @brief 노는 일꾼만 부리는 컴퓨터 상대입니다. */
    constexpr const utf8* kCommanderTreeXML = R"(<BehaviorTree><Sequence name="Root"><Action task="rts.gatherIdle" name="GatherIdle"/></Sequence></BehaviorTree>)";

    constexpr uint8   kBothHuman      = SkirmishMatch::kHumanPlayer0 | SkirmishMatch::kHumanPlayer1;
    constexpr int32   kStartMinerals  = 50;
    constexpr float32 kFrameDelta     = 0.05f;
    constexpr int32   kGatherFrames   = 200; ///< 일꾼이 광물에 닿아 한 번 캐어 올 만큼(10 초)
    constexpr int32   kStartWorkers   = 4;
    constexpr int32   kStartBuildings = 1;
    constexpr int32   kMapWidth       = 40;
    constexpr int32   kMapHeight      = 32;

    /** @brief 테스트 지도 하나 — 남서 · 북동 두 기지와 가운데 절벽 셋입니다. */
    struct SkirmishTestMap
    {
        SkirmishMap    _map;
        TileMapData _tileMap;

        SkirmishTestMap()
        {
            SW_REQUIRE_TRUE( _tileMap.resetTiles( kMapWidth, kMapHeight ) );
            SW_REQUIRE_TRUE( _tileMap.addDataLayer( SkirmishMap::kCliffLayer, 0 ) );
            for ( int32 x = 18; x <= 20; ++x )
            {
                SW_REQUIRE_TRUE( _tileMap.setCellData( 0, x, 16, 1 ) );
            }
            addStart( 0, float2{ 8.0f, 8.0f } );
            addStart( 1, float2{ 30.0f, 24.0f } );
            for ( int32 player = 0; player < 2; ++player )
            {
                addBase( player, player == 0 ? int2{ 6, 6 } : int2{ 28, 22 } );
            }
        }

        void addStart( int32 team, const float2& position )
        {
            SkirmishPlayerStart start;
            start._team     = team;
            start._position = position;
            _map._listPlayerStart.push_back( start );
        }

        /** @brief 본진(@p cell 이 왼쪽 아래) · 그 왼쪽의 광물 · 일꾼 넷입니다. */
        void addBase( int32 player, const int2& cell )
        {
            add( "command_center", player, cell );
            for ( int32 index = 0; index < kStartWorkers; ++index )
            {
                add( "minerals", RTSSimulation::kNoOwner, int2{ cell._x - 5, cell._y + index } );
                add( "worker", player, int2{ cell._x - 2, cell._y + index } );
            }
        }

        void add( const utf8* pUnitID, int32 owner, const int2& cell )
        {
            SkirmishUnitPlacement placement;
            placement._unitID = CatalogKey<RTSUnitDef>{ hashed_string( pUnitID ) };
            placement._owner  = owner;
            placement._cell   = cell;
            _map._listPlacement.push_back( placement );
        }

        [[nodiscard]] bool open( SkirmishMatch& match, const RTSCatalog& catalog, uint8 humanSeatMask, const SkirmishMatchRules& settings,
                                 const BehaviorTreeAsset* pCommanderTree = nullptr ) const
        {
            return match.initialize( catalog, _map, _tileMap, humanSeatMask, settings, kStartMinerals, pCommanderTree );
        }
    };

    SkirmishMatchRules makeSettings()
    {
        SkirmishMatchRules settings;
        settings._huntInterval       = Duration::fromSeconds( 4 );
        settings._arrivedRadius      = 10.0f;
        settings._startMineralRadius = 16.0f;
        settings._statusInterval     = Duration::fromSeconds( 30 );
        settings._units._workerID    = CatalogKey<RTSUnitDef>{ hashed_string{ "worker" } };
        settings._units._depotID     = CatalogKey<RTSUnitDef>{ hashed_string{ "command_center" } };
        return settings;
    }

    void run( SkirmishMatch& match, int32 frames )
    {
        for ( int32 frame = 0; frame < frames; ++frame )
        {
            match.update( GameSeconds{ kFrameDelta }, 1.0f );
        }
    }
} // namespace

/**
 * @brief [SkirmishMatchTest] 새 판은 지도 데이터 그대로다 — 크기 · 절벽 칸 · 플레이어마다의 배치 · 시작 광물
 */
SW_TEST_CASE( SkirmishMatchTest, MatchOpensFromTheMapData )
{
    RTSCatalog catalog;
    SW_REQUIRE_TRUE( test::RTSTestWorld::loadUnits( catalog, kSkirmishUnitXML ) );
    SkirmishMatch         match;
    const SkirmishTestMap map;
    SW_REQUIRE_TRUE( map.open( match, catalog, kBothHuman, makeSettings() ) );

    SW_REQUIRE_EQUAL( 2, match.getPlayerCount() );
    for ( int32 player = 0; player < match.getPlayerCount(); ++player )
    {
        const SkirmishMatch::PlayerSummary summary = match.makeSummary( player );
        SW_EXPECT_EQUAL( kStartWorkers, summary._workers );
        SW_EXPECT_EQUAL( kStartBuildings, summary._buildings );
        SW_EXPECT_EQUAL( 0, summary._army );
        SW_EXPECT_EQUAL( kStartMinerals, summary._primaryBalance );
        SW_EXPECT_TRUE( match.isHumanPlayer( player ) );
        SW_EXPECT_TRUE( match.findAI( player ) == nullptr );
    }
    SW_EXPECT_EQUAL( kMapWidth, match.getWorld().getGrid().getWidth() );
    SW_EXPECT_EQUAL( kMapHeight, match.getWorld().getGrid().getHeight() );
    int32 cliffCount = 0;
    for ( int32 y = 0; y < kMapHeight; ++y )
    {
        for ( int32 x = 0; x < kMapWidth; ++x )
        {
            cliffCount += match.getWorld().isTerrainBlocked( x, y ) ? 1 : 0;
        }
    }
    SW_EXPECT_EQUAL( 3, cliffCount );
    SW_EXPECT_TRUE( match.getWorld().isTerrainBlocked( 18, 16 ) );
    SW_EXPECT_FALSE( match.getWorld().isTerrainBlocked( -1, 0 ) );
    SW_EXPECT_FALSE( match.getWorld().isTerrainBlocked( kMapWidth, 0 ) );
    SW_EXPECT_FALSE( SkirmishMatchTestAccess::isMatchEnded( match ) );
}

/**
 * @brief [SkirmishMatchTest] 지도가 놓는 유닛이 카탈로그에 없으면 조용히 건너뛰지 않고 판을 열지 않는다
 */
SW_TEST_CASE( SkirmishMatchTest, MissingLayoutUnitRefusesTheMatch )
{
    RTSCatalog catalog;
    SW_REQUIRE_TRUE( test::RTSTestWorld::loadUnits( catalog, kNoGeyserUnitXML ) );
    SW_EXPECT_LOG( "SkirmishMatch.MapLayoutPlacesBut" );
    SkirmishTestMap map;
    map.add( "geyser", RTSSimulation::kNoOwner, int2{ 8, 2 } );
    SkirmishMatch match;
    SW_EXPECT_FALSE( map.open( match, catalog, kBothHuman, makeSettings() ) );
}

/**
 * @brief [SkirmishMatchTest] 지도의 필수 칸(절벽 레이어 · 시작 지점 · 배치)이 빠지거나 틀리면(맵 밖 시작 · 없는 주인 · 막힌 칸) 까닭마다 오류이고 판을 열지 않는다
 */
SW_TEST_CASE( SkirmishMatchTest, IncompleteMapRefusesTheMatch )
{
    RTSCatalog catalog;
    SW_REQUIRE_TRUE( test::RTSTestWorld::loadUnits( catalog, kSkirmishUnitXML ) );
    const auto isRefused = [&catalog]( const SkirmishTestMap& map )
    {
        SkirmishMatch match;
        return map.open( match, catalog, kBothHuman, makeSettings() ) == false;
    };
    {
        SW_EXPECT_LOG( "SkirmishMatch.MapLayerMissing" );
        SkirmishTestMap map;
        map._tileMap._listDataLayer.clear();
        SW_EXPECT_TRUE( isRefused( map ) );
    }
    {
        SW_EXPECT_LOG( "SkirmishMatch.MapPlayerCount" );
        SW_EXPECT_LOG( "SkirmishMatch.MapOwnerUnknown" ); // 둘째 기지의 주인이 없어졌다
        SkirmishTestMap map;
        map._map._listPlayerStart.resize( 1 );
        SW_EXPECT_TRUE( isRefused( map ) );
    }
    {
        SW_EXPECT_LOG( "SkirmishMatch.MapStartOutside" );
        SkirmishTestMap map;
        map._map._listPlayerStart[1]._position = float2{ static_cast<float32>( kMapWidth ), 4.0f };
        SW_EXPECT_TRUE( isRefused( map ) );
    }
    {
        SW_EXPECT_LOG( "SkirmishMatch.MapPlacementsMissing" );
        SkirmishTestMap map;
        map._map._listPlacement.clear();
        SW_EXPECT_TRUE( isRefused( map ) );
    }
    {
        SW_EXPECT_LOG( "SkirmishMatch.MapPlacementBlocked" );
        SkirmishTestMap map;
        map.add( "command_center", 0, int2{ 18, 14 } ); // 절벽(18..20, 16)과 겹친다
        SW_EXPECT_TRUE( isRefused( map ) );
    }
}

/**
 * @brief [SkirmishMatchTest] 지도 데이터만 바꾸면 판이 바뀐다 — 세 번째 시작 지점과 배치를 더하면 세 사람 판이고, 절벽을 더하면 같은 입력의 결과(체크섬)가 다르다
 */
SW_TEST_CASE( SkirmishMatchTest, ChangingTheMapChangesTheMatch )
{
    RTSCatalog catalog;
    SW_REQUIRE_TRUE( test::RTSTestWorld::loadUnits( catalog, kSkirmishUnitXML ) );
    SkirmishTestMap threePlayers;
    threePlayers.addStart( 2, float2{ 30.0f, 8.0f } );
    threePlayers.addBase( 2, int2{ 28, 6 } );
    SkirmishMatch match;
    SW_REQUIRE_TRUE( threePlayers.open( match, catalog, 0x7, makeSettings() ) );
    SW_REQUIRE_EQUAL( 3, match.getPlayerCount() );
    SW_EXPECT_TRUE( match.isHumanPlayer( 2 ) );
    SW_EXPECT_EQUAL( kStartWorkers, match.makeSummary( 2 )._workers );
    SW_EXPECT_TRUE( match.getWorld().isEnemy( 0, 2 ) );

    const SkirmishTestMap baseMap;
    SkirmishTestMap       walled;
    for ( int32 y = 4; y <= 12; ++y )
    {
        SW_REQUIRE_TRUE( walled._tileMap.setCellData( 0, 3, y, 1 ) ); // 광물(x 1)과 일꾼(x 4) 사이를 막는다
    }
    SkirmishMatch first;
    SkirmishMatch second;
    SW_REQUIRE_TRUE( baseMap.open( first, catalog, kBothHuman, makeSettings() ) );
    SW_REQUIRE_TRUE( walled.open( second, catalog, kBothHuman, makeSettings() ) );
    run( first, kGatherFrames );
    run( second, kGatherFrames );
    SW_EXPECT_TRUE( first.computeChecksum() != second.computeChecksum() );
}

/**
 * @brief [SkirmishMatchTest] 같은 입력으로 돈 두 판(락스텝)은 체크섬이 같고, 상태를 쓰고 새 판에 읽으면 체크섬이 같다
 */
SW_TEST_CASE( SkirmishMatchTest, LockstepAndStateRoundTripKeepTheChecksum )
{
    RTSCatalog catalog;
    SW_REQUIRE_TRUE( test::RTSTestWorld::loadUnits( catalog, kSkirmishUnitXML ) );
    const SkirmishTestMap map;
    SkirmishMatch         host;
    SkirmishMatch         client;
    SW_REQUIRE_TRUE( map.open( host, catalog, kBothHuman, makeSettings() ) );
    SW_REQUIRE_TRUE( map.open( client, catalog, kBothHuman, makeSettings() ) );
    const uint32 startChecksum = host.computeChecksum();
    run( host, kGatherFrames );
    run( client, kGatherFrames );
    SW_EXPECT_EQUAL( host.computeChecksum(), client.computeChecksum() );
    SW_EXPECT_TRUE( host.computeChecksum() != startChecksum ); // 일꾼이 움직이고 캤다

    Archive written;
    host.writeState( written );
    SkirmishMatch restored;
    SW_REQUIRE_TRUE( map.open( restored, catalog, kBothHuman, makeSettings() ) );
    Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( host.computeChecksum(), restored.computeChecksum() );
}

/**
 * @brief [SkirmishMatchTest] 결함: 사냥 · 상태 타이머가 프레임 시간으로 돌아, 월드가 멈춘 프레임(배속 0)에도 흘러 체크섬이 갈라졌다. 월드 걸음이 같으면 프레임 수가 달라도 체크섬이 같다
 */
SW_TEST_CASE( SkirmishMatchTest, PausedFramesKeepTheChecksum )
{
    RTSCatalog catalog;
    SW_REQUIRE_TRUE( test::RTSTestWorld::loadUnits( catalog, kSkirmishUnitXML ) );
    const SkirmishTestMap map;
    SkirmishMatch         host;
    SkirmishMatch         client;
    SW_REQUIRE_TRUE( map.open( host, catalog, kBothHuman, makeSettings() ) );
    SW_REQUIRE_TRUE( map.open( client, catalog, kBothHuman, makeSettings() ) );
    run( host, kGatherFrames );
    for ( int32 frame = 0; frame < kGatherFrames; ++frame )
    {
        client.update( GameSeconds{ kFrameDelta }, 0.0f );
        client.update( GameSeconds{ kFrameDelta }, 1.0f );
    }
    SW_EXPECT_EQUAL( host.computeChecksum(), client.computeChecksum() );
}

/**
 * @brief [SkirmishMatchTest] 임무 트리거는 사람이 0 번을 맡은 판에서 조건마다 한 번 터진다 — 시간이 지나면 증원이 오고, 적 본진이 없으면 이기며, 상태를 읽은 판은 다시 터뜨리지 않는다
 */
SW_TEST_CASE( SkirmishMatchTest, MissionTriggersFireOnceAndDeclareTheWinner )
{
    RTSCatalog catalog;
    SW_REQUIRE_TRUE( test::RTSTestWorld::loadUnits( catalog, kSkirmishUnitXML ) );
    SkirmishTestMap map;
    SkirmishTrigger wave;
    wave._id        = hashed_string( "wave" );
    wave._condition = SkirmishTriggerCondition::Elapsed;
    wave._delay     = Duration::fromSeconds( 1 );
    SkirmishUnitPlacement spawn;
    spawn._unitID = CatalogKey<RTSUnitDef>{ hashed_string( "worker" ) };
    spawn._owner  = 0;
    spawn._cell   = int2{ 12, 6 };
    wave._listSpawn.push_back( spawn );
    SkirmishTrigger victory;
    victory._id          = hashed_string( "victory" );
    victory._condition   = SkirmishTriggerCondition::AtMost;
    victory._player      = 0;
    victory._unitID      = CatalogKey<RTSUnitDef>{ hashed_string( "worker" ) };
    victory._count       = kStartWorkers + 1;
    victory._position    = float2{ 8.0f, 8.0f };
    victory._radius      = 1.0f; // 반지름 안에는 일꾼이 거의 없어 곧 맞는다
    victory._winningTeam = 0;
    map._map._listTrigger = { wave };

    SkirmishMatch match;
    SW_REQUIRE_TRUE( map.open( match, catalog, kBothHuman, makeSettings() ) );
    run( match, 10 );
    SW_EXPECT_EQUAL( 0, match.countFiredTriggers() );
    run( match, 30 );
    SW_EXPECT_EQUAL( 1, match.countFiredTriggers() );
    SW_EXPECT_EQUAL( kStartWorkers + 1, match.makeSummary( 0 )._workers );

    Archive written;
    match.writeState( written );
    SkirmishMatch restored;
    SW_REQUIRE_TRUE( map.open( restored, catalog, kBothHuman, makeSettings() ) );
    Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    run( restored, 40 );
    SW_EXPECT_EQUAL( kStartWorkers + 1, restored.makeSummary( 0 )._workers );

    map._map._listTrigger = { victory };
    SkirmishMatch won;
    SW_REQUIRE_TRUE( map.open( won, catalog, kBothHuman, makeSettings() ) );
    run( won, 2 );
    SW_REQUIRE_TRUE( SkirmishMatchTestAccess::isMatchEnded( won ) );
    SW_EXPECT_TRUE( won.getWorld().getWinningTeam() == optional<int32>( 0 ) );
}

/**
 * @brief [SkirmishMatchTest] 리플레이는 적어 둔 명령을 같은 걸음에 내 원래 판과 같은 상태가 되고, 그동안 새 명령은 받지 않는다. 세이브를 읽은 판은 리플레이하지 못한다
 */
SW_TEST_CASE( SkirmishMatchTest, ReplayReproducesTheMatch )
{
    RTSCatalog catalog;
    SW_REQUIRE_TRUE( test::RTSTestWorld::loadUnits( catalog, kSkirmishUnitXML ) );
    const SkirmishTestMap map;
    SkirmishMatch         played;
    SW_REQUIRE_TRUE( map.open( played, catalog, kBothHuman, makeSettings() ) );
    run( played, 40 );
    vector<RTSUnitID> listWorker;
    played.getWorld().collectUnits( []( const RTSUnit& unit )
    { return unit._owner == 0 && unit.isMobile(); }, listWorker );
    RTSCommand command;
    command._type     = RTSCommandType::GroupMove;
    command._listUnit = listWorker;
    command._target   = float3{ 14.0f, 0.0f, 14.0f };
    SW_REQUIRE_TRUE( played.applyCommand( 0, command ) > 0 );
    run( played, 60 );
    SW_REQUIRE_TRUE( played.canReplay() );

    // 새 판을 열지 못해 되돌린 기록으로도 같은 리플레이가 된다.
    played.restoreReplayLog( played.takeReplayLog() );
    SW_EXPECT_FALSE( played.isReplaying() );
    SW_REQUIRE_TRUE( played.canReplay() );

    SkirmishMatch replayed;
    SW_REQUIRE_TRUE( map.open( replayed, catalog, kBothHuman, makeSettings() ) );
    replayed.playReplay( played.takeReplayLog() );
    SW_EXPECT_EQUAL( 1, replayed.countPendingReplay() );
    SW_EXPECT_EQUAL( 0, replayed.applyCommand( 0, command ) );
    run( replayed, 100 );
    SW_EXPECT_EQUAL( 0, replayed.countPendingReplay() );
    SW_EXPECT_EQUAL( played.computeChecksum(), replayed.computeChecksum() );

    Archive written;
    played.writeState( written );
    SkirmishMatch loaded;
    SW_REQUIRE_TRUE( map.open( loaded, catalog, kBothHuman, makeSettings() ) );
    Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( loaded.readState( reading ) );
    SW_EXPECT_FALSE( loaded.canReplay() );
}

/**
 * @brief [SkirmishMatchTest] 도는 판에서 사람 자리를 컴퓨터에 넘기면(자동 플레이) 컴퓨터 상대가 서고 되찾으면 사라진다. 중간에 주인이 바뀐 판은 리플레이하지 않는다
 */
SW_TEST_CASE( SkirmishMatchTest, SeatsChangeHandsDuringTheMatch )
{
    RTSCatalog catalog;
    SW_REQUIRE_TRUE( test::RTSTestWorld::loadUnits( catalog, kSkirmishUnitXML ) );
    BehaviorTreeAsset tree;
    SW_REQUIRE_TRUE( tree.loadFromDetachedText( kCommanderTreeXML ) );
    SkirmishMatch         match;
    const SkirmishTestMap map;
    SW_REQUIRE_TRUE( map.open( match, catalog, kBothHuman, makeSettings() ) );
    run( match, 10 );
    SW_EXPECT_TRUE( match.canReplay() );

    match.setHumanMask( SkirmishMatch::kHumanPlayer0, &tree );
    SW_EXPECT_TRUE( match.findAI( 0 ) == nullptr );
    SW_EXPECT_TRUE( match.findAI( 1 ) != nullptr );
    SW_EXPECT_FALSE( match.canReplay() );

    match.setHumanMask( kBothHuman, nullptr );
    SW_EXPECT_TRUE( match.findAI( 1 ) == nullptr );
    SW_EXPECT_TRUE( match.isHumanPlayer( 1 ) );
}

/**
 * @brief [SkirmishMatchTest] 결함: 저장한 뒤 자동 플레이를 바꾸면 세이브를 거절했다. 자동 플레이가 달라도 읽고 지금 값을 지키며, 사람 자리가 다른 판(2 인 대전)의 세이브는 거절한다
 */
SW_TEST_CASE( SkirmishMatchTest, AutoPlayIsNotPartOfTheSavedMatch )
{
    RTSCatalog catalog;
    SW_REQUIRE_TRUE( test::RTSTestWorld::loadUnits( catalog, kSkirmishUnitXML ) );
    BehaviorTreeAsset tree;
    SW_REQUIRE_TRUE( tree.loadFromDetachedText( kCommanderTreeXML ) );
    SkirmishMatchRules settings         = makeSettings();
    settings._opponentAI._thinkInterval = Duration::fromSeconds( 1 );
    settings._rushAI._thinkInterval     = Duration::fromSeconds( 1 );
    settings._macroAI._thinkInterval    = Duration::fromSeconds( 1 );
    const SkirmishTestMap map;
    for ( const uint8 savedMask : { SkirmishMatch::kHumanPlayer0, uint8{ 0 } } )
    {
        const uint8   currentMask = static_cast<uint8>( savedMask ^ SkirmishMatch::kHumanPlayer0 );
        SkirmishMatch saved;
        SW_REQUIRE_TRUE( map.open( saved, catalog, SkirmishMatch::kHumanPlayer0, settings, &tree ) );
        saved.setHumanMask( savedMask, &tree );
        run( saved, kGatherFrames );
        Archive written;
        saved.writeState( written );

        SkirmishMatch loaded;
        SW_REQUIRE_TRUE( map.open( loaded, catalog, SkirmishMatch::kHumanPlayer0, settings, &tree ) );
        loaded.setHumanMask( currentMask, &tree );
        Archive reading( written.getData(), written.getSize() );
        SW_REQUIRE_TRUE( loaded.readState( reading ) );
        SW_EXPECT_EQUAL( uint64{ 0 }, reading.getRemainingBytes() ); // 컴퓨터가 몰던 자리의 바이트까지 읽었다
        SW_EXPECT_EQUAL( currentMask, loaded.getHumanMask() );
        SW_EXPECT_TRUE( ( loaded.findAI( 0 ) == nullptr ) == ( currentMask != 0 ) );
        SW_EXPECT_EQUAL( saved.makeSummary( 0 )._primaryBalance, loaded.makeSummary( 0 )._primaryBalance );
        run( loaded, 10 );

        SkirmishMatch networkMatch;
        SW_REQUIRE_TRUE( map.open( networkMatch, catalog, kBothHuman, settings, &tree ) );
        Archive refused( written.getData(), written.getSize() );
        SW_EXPECT_FALSE( networkMatch.readState( refused ) );
    }
}

SW_TEST_FILE_END()
