#include "pch.h"

#include "Engine/Serialization/Serializer/Archive.h"

#include "Game/Framework/Kits/Feature/World/Overworld/OverworldTileMover.h"
#include "Game/Framework/Kits/Feature/World/Overworld/OverworldZoneTracker.h"
#include "Game/Framework/Kits/Feature/World/Overworld/TileMap.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"

#include "Foundation/Reflection/TypeFqn.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"

SW_TEST_FILE_BEGIN( TestOverworldTileMover )

using namespace sw;

namespace
{
    /** @brief 가운데에 선 폰과 모두 걸을 수 있는 5 x 5 맵입니다. */
    struct OverworldFixture
    {
        static constexpr int32   kInteractButton = 0;
        static constexpr float32 kStepSeconds    = 0.1f;

        TileMap            _map;
        OverworldTileMover _mover;

        OverworldFixture()
        {
            _map.resize( 5, 5 );
            for ( int32 y = 0; y < 5; ++y )
            {
                for ( int32 x = 0; x < 5; ++x )
                {
                    _map.setWalkable( x, y, true );
                }
            }
            _mover.setTileMap( &_map );
            OverworldTileMoverRules settings;
            settings._moveDeadZone  = 0.5f;
            settings._step   = Duration::fromSeconds( kStepSeconds );
            settings._encounterRate = 0.5f;
            _mover.setSettings( settings );
            _mover.setPosition( 2, 2 );
        }

        void push( float32 x, float32 y )
        {
            ControlIntent intent;
            intent._move = float2{ x, y };
            _mover.update( GameSeconds{ 0.0f }, intent, kInteractButton );
        }

        void finishStep()
        {
            ControlIntent intent;
            _mover.update( GameSeconds{ kStepSeconds * 2.0f }, intent, kInteractButton );
        }

        void walkRight()
        {
            push( 1.0f, 0.0f );
            finishStep();
        }

        static vector<uint8> save( const OverworldTileMover& mover )
        {
            Archive archive;
            mover.writeState( archive );
            return vector<uint8>( archive.getData(), archive.getData() + archive.getSize() );
        }

        /** @brief 깃발 바이트 안의 자리입니다(선언 순서대로 낮은 비트부터). 다섯 칸 위의 비트는 칸이 없어 읽기가 거절한다. */
        static constexpr uint8 kWarpPendingBit = 1u << 1;
        static constexpr uint8 kUnusedFlagBit  = 1u << 5;

        /** @brief 깃발 바이트의 자리입니다. 깃발 다섯(이동 · 워프 · 조우 · 상호작용 · 입력)이 한 바이트로 묶여 놓이므로, 입력 깃발만 다른 두 이동기의 바이트를 견줘 처음 다른 자리를 찾는다(머리 · 칸 순서를 베끼지 않는다). */
        static size_t findFlagByteOffset()
        {
            OverworldTileMover inputOn;
            OverworldTileMover inputOff;
            inputOff.setInputEnabled( false );
            const vector<uint8> listOn  = save( inputOn );
            const vector<uint8> listOff = save( inputOff );
            SW_ASSERT( listOn.size() == listOff.size() );
            for ( size_t index = 0; index < listOn.size(); ++index )
            {
                if ( listOn[index] != listOff[index] )
                    return index;
            }
            SW_ASSERT( false );
            return 0;
        }
    };
} // namespace

SW_TEST_CASE( OverworldTileMoverTest, AxisMapsToOneTileAndYIsUp )
{
    OverworldFixture rig;
    rig.push( 0.0f, 1.0f );
    SW_EXPECT_EQUAL( 2, rig._mover.getTileX() );
    SW_EXPECT_EQUAL( 1, rig._mover.getTileY() );
    SW_EXPECT_TRUE( rig._mover.getLocomotion().getFacing() == FacingDirection::Up );
    SW_EXPECT_TRUE( rig._mover.getLocomotion().getState() == LocomotionState::Walk );
    SW_EXPECT_TRUE( rig._mover.consumeMovedFlag() );
    SW_EXPECT_FALSE( rig._mover.consumeMovedFlag() );

    int32 facingX = 0;
    int32 facingY = 0;
    rig._mover.getFacingTile( facingX, facingY );
    SW_EXPECT_EQUAL( 2, facingX );
    SW_EXPECT_EQUAL( 0, facingY );
}

SW_TEST_CASE( OverworldTileMoverTest, DeadZoneAndUnfinishedStepIgnoreInput )
{
    OverworldFixture rig;
    rig.push( 0.4f, 0.4f );
    SW_EXPECT_EQUAL( 2, rig._mover.getTileX() );
    SW_EXPECT_EQUAL( 2, rig._mover.getTileY() );

    rig.push( 1.0f, 0.0f );
    rig.push( 1.0f, 0.0f ); // 걸음이 끝나기 전 입력은 받지 않는다
    SW_EXPECT_EQUAL( 3, rig._mover.getTileX() );
    rig.finishStep();
    SW_EXPECT_TRUE( rig._mover.getLocomotion().getState() == LocomotionState::Idle );
    rig.push( 1.0f, 0.0f );
    SW_EXPECT_EQUAL( 4, rig._mover.getTileX() );
}

SW_TEST_CASE( OverworldTileMoverTest, BlockedTileOnlyTurns )
{
    OverworldFixture rig;
    rig._map.setWalkable( 3, 2, false );
    rig.push( 1.0f, 0.0f );
    SW_EXPECT_EQUAL( 2, rig._mover.getTileX() );
    SW_EXPECT_TRUE( rig._mover.getLocomotion().getFacing() == FacingDirection::Right );
    SW_EXPECT_TRUE( rig._mover.getLocomotion().getState() == LocomotionState::Idle );
    SW_EXPECT_FALSE( rig._mover.consumeMovedFlag() );

    rig._mover.setPosition( 4, 4 );
    rig.push( 1.0f, 0.0f ); // 맵 밖도 막힌 칸이다
    SW_EXPECT_EQUAL( 4, rig._mover.getTileX() );
}

SW_TEST_CASE( OverworldTileMoverTest, DisabledInputStillFinishesTheStep )
{
    OverworldFixture rig;
    rig.push( 1.0f, 0.0f );
    rig._mover.setInputEnabled( false );
    rig.finishStep(); // 화면 전환 중에도 걸음은 끝난다
    SW_EXPECT_TRUE( rig._mover.getLocomotion().getState() == LocomotionState::Idle );
    rig.push( 1.0f, 0.0f );
    SW_EXPECT_EQUAL( 3, rig._mover.getTileX() );
}

SW_TEST_CASE( OverworldTileMoverTest, InteractWinsOverMoveAndIsConsumedOnce )
{
    OverworldFixture rig;
    ControlIntent    intent;
    intent._move = float2{ 1.0f, 0.0f };
    intent.setButton( OverworldFixture::kInteractButton, true );
    intent.addTrigger( OverworldFixture::kInteractButton, 0.0f, 0.0f, ControlViewTick::makePresent() );
    rig._mover.update( GameSeconds{ 0.0f }, intent, OverworldFixture::kInteractButton );
    SW_EXPECT_EQUAL( 2, rig._mover.getTileX() );
    SW_EXPECT_TRUE( rig._mover.getLocomotion().getState() == LocomotionState::Interact );
    SW_EXPECT_TRUE( rig._mover.consumeInteractRequest() );
    SW_EXPECT_FALSE( rig._mover.consumeInteractRequest() );

    rig.finishStep();
    rig._mover.update( GameSeconds{ 0.0f }, intent, nullopt ); // 버튼이 없는 폰은 상호작용하지 않고 걷는다
    SW_EXPECT_EQUAL( 3, rig._mover.getTileX() );
    SW_EXPECT_FALSE( rig._mover.consumeInteractRequest() );
}

// 결함: 걸음 시간 0 이면 타이머가 서지 않아 `Walk` 에 영원히 갇혀 다시는 입력을 받지 못했다.
SW_TEST_CASE( OverworldTileMoverTest, ZeroStepTimeDoesNotLockTheWalker )
{
    OverworldFixture        rig;
    OverworldTileMoverRules settings = rig._mover.getSettings();
    settings._step            = Duration::zero();
    rig._mover.setSettings( settings );
    rig.push( 1.0f, 0.0f );
    rig.push( 1.0f, 0.0f );
    SW_EXPECT_EQUAL( 4, rig._mover.getTileX() );
}

SW_TEST_CASE( OverworldTileMoverTest, WarpIsRequestedOnceAndWinsOverEncounter )
{
    OverworldFixture rig;
    TileWarp         warp{};
    warp._tileX       = 3;
    warp._tileY       = 2;
    warp._targetMap   = "maps/next.xml";
    warp._targetTileX = 7;
    warp._targetTileY = 8;
    rig._map.setOrUpdateWarp( warp );
    rig._map.setEncounter( 3, 2, true );
    OverworldTileMoverRules settings = rig._mover.getSettings();
    settings._encounterRate          = 1.0f;
    rig._mover.setSettings( settings );

    rig.walkRight();
    string path;
    int32  spawnX = 0;
    int32  spawnY = 0;
    SW_REQUIRE_TRUE( rig._mover.consumeWarpRequest( path, spawnX, spawnY ) );
    SW_EXPECT_TRUE( path == "maps/next.xml" );
    SW_EXPECT_EQUAL( 7, spawnX );
    SW_EXPECT_EQUAL( 8, spawnY );
    SW_EXPECT_FALSE( rig._mover.consumeWarpRequest( path, spawnX, spawnY ) );
    SW_EXPECT_FALSE( rig._mover.consumeEncounterRequest() );
}

SW_TEST_CASE( OverworldTileMoverTest, EncounterCountsOnlyEncounterTilesByPeriod )
{
    OverworldFixture rig;
    rig._mover.setPosition( 0, 2 );
    rig._map.setEncounter( 2, 2, true );
    rig._map.setEncounter( 3, 2, true );
    rig.walkRight(); // 1,2 는 조우 칸이 아니다
    rig.walkRight();
    SW_EXPECT_FALSE( rig._mover.consumeEncounterRequest() );
    rig.walkRight(); // 조우 칸 두 걸음 = 주기 1 / 0.5
    SW_EXPECT_TRUE( rig._mover.consumeEncounterRequest() );
    SW_EXPECT_FALSE( rig._mover.consumeEncounterRequest() );

    OverworldFixture off;
    off._mover.setEncounterRate( 0.0f );
    off._map.setEncounter( 3, 2, true );
    off._map.setEncounter( 4, 2, true );
    off.walkRight();
    off.walkRight();
    SW_EXPECT_FALSE( off._mover.consumeEncounterRequest() );
}

SW_TEST_CASE( OverworldTileMoverTest, StateRoundTripsMidStep )
{
    OverworldFixture rig;
    rig.push( 1.0f, 0.0f );
    const vector<uint8> listSaved = OverworldFixture::save( rig._mover );

    OverworldFixture restored;
    Archive          reading( listSaved.data(), listSaved.size() );
    SW_REQUIRE_TRUE( restored._mover.readState( reading ) );
    SW_EXPECT_EQUAL( 3, restored._mover.getTileX() );
    SW_EXPECT_EQUAL( 2, restored._mover.getTileY() );
    SW_EXPECT_TRUE( restored._mover.getLocomotion().getState() == LocomotionState::Walk );
    SW_EXPECT_TRUE( restored._mover.getLocomotion().getFacing() == FacingDirection::Right );
    SW_EXPECT_TRUE( OverworldFixture::save( restored._mover ) == listSaved );
}

// 결함: 꾸민 바이트의 워프 대기 + 빈 맵 경로를 받아 게임이 빈 경로로 맵을 옮기려 했다.
SW_TEST_CASE( OverworldTileMoverTest, CraftedPendingWarpWithoutAMapIsRefused )
{
    OverworldFixture rig;
    vector<uint8>    listBytes = OverworldFixture::save( rig._mover );
    listBytes[OverworldFixture::findFlagByteOffset()] |= OverworldFixture::kWarpPendingBit;

    OverworldFixture target;
    target._mover.setPosition( 1, 1 );
    Archive reading( listBytes.data(), listBytes.size() );
    SW_EXPECT_FALSE( target._mover.readState( reading ) );
    SW_EXPECT_EQUAL( 1, target._mover.getTileX() );
}

SW_TEST_CASE( OverworldTileMoverTest, TruncatedOrBadFlagBytesLeaveTheStateAlone )
{
    OverworldFixture rig;
    rig._mover.setPosition( 4, 4 );
    const vector<uint8> listSaved = OverworldFixture::save( rig._mover );

    OverworldFixture target;
    Archive          truncated( listSaved.data(), listSaved.size() - 1 );
    SW_EXPECT_FALSE( target._mover.readState( truncated ) );
    SW_EXPECT_EQUAL( 2, target._mover.getTileX() );

    vector<uint8> listBadFlag = listSaved;
    listBadFlag[OverworldFixture::findFlagByteOffset()] |= OverworldFixture::kUnusedFlagBit; // 칸이 없는 비트
    Archive badFlag( listBadFlag.data(), listBadFlag.size() );
    SW_EXPECT_FALSE( target._mover.readState( badFlag ) );
    SW_EXPECT_EQUAL( 2, target._mover.getTileX() );
}

// 결함: 걷는 중인데 남은 시간이 없는 상태는 다시 깨어날 길이 없다.
SW_TEST_CASE( OverworldLocomotionTest, BusyStateWithoutATimerIsRefused )
{
    TileStepLocomotion stuck;
    stuck.setState( LocomotionState::Walk );
    Archive writing;
    stuck.writeState( writing );
    Archive            reading( writing.getData(), writing.getSize() );
    TileStepLocomotion target;
    SW_EXPECT_FALSE( target.readState( reading ) );
    SW_EXPECT_TRUE( target.getState() == LocomotionState::Idle );
}

SW_TEST_CASE( OverworldTileMapTest, SolidAndOutsideAreNotWalkable )
{
    TileMap map;
    map.resize( 2, 2 );
    map.setWalkable( 0, 0, true );
    map.setWalkable( 1, 0, false );
    SW_EXPECT_TRUE( map.isWalkable( 0, 0 ) );
    SW_EXPECT_FALSE( map.isSolid( 0, 0 ) );
    SW_EXPECT_TRUE( map.isSolid( 1, 0 ) );
    SW_EXPECT_FALSE( map.isWalkable( -1, 0 ) );
    SW_EXPECT_TRUE( map.isSolid( 2, 2 ) );
    SW_EXPECT_FALSE( map.isEncounterTile( 9, 9 ) );
    map.setWalkable( 9, 9, true ); // 맵 밖 쓰기는 무시한다
    SW_EXPECT_FALSE( map.isWalkable( 9, 9 ) );
}

SW_TEST_CASE( OverworldTileMapTest, WarpsReplaceByTileAndRemoveKeepsTheIndex )
{
    TileMap map;
    map.resize( 3, 3 );
    TileWarp first{};
    first._tileX     = 0;
    first._tileY     = 0;
    first._targetMap = "a";
    TileWarp second{};
    second._tileX     = 1;
    second._tileY     = 1;
    second._targetMap = "b";
    map.setOrUpdateWarp( first );
    map.setOrUpdateWarp( second );
    first._targetMap = "c";
    map.setOrUpdateWarp( first );
    SW_REQUIRE_NOT_NULL( map.findWarp( 0, 0 ) );
    SW_EXPECT_TRUE( map.findWarp( 0, 0 )->_targetMap == "c" );

    map.removeWarp( 0, 0 ); // 뒤 원소의 번호가 당겨져도 찾아야 한다
    SW_EXPECT_TRUE( map.findWarp( 0, 0 ) == nullptr );
    SW_REQUIRE_NOT_NULL( map.findWarp( 1, 1 ) );
    SW_EXPECT_TRUE( map.findWarp( 1, 1 )->_targetMap == "b" );
}

SW_TEST_CASE( OverworldTileMapTest, EdgePresetStampsOneEdge )
{
    TileMap map;
    map.resize( 3, 2 );
    map.setWalkable( 1, 0, false );
    map.paintEdgeWarpPreset( 1, "east", 5, 6 ); // 동쪽
    SW_EXPECT_TRUE( map.isWalkable( 2, 0 ) );
    SW_EXPECT_TRUE( map.isWalkable( 2, 1 ) );
    SW_EXPECT_FALSE( map.isWalkable( 1, 0 ) );
    SW_REQUIRE_NOT_NULL( map.findWarp( 2, 1 ) );
    SW_EXPECT_EQUAL( 5, map.findWarp( 2, 1 )->_targetTileX );

    map.paintEdgeWarpPreset( 0, "", 0, 0 ); // 대상이 없으면 칠하지 않는다
    SW_EXPECT_TRUE( map.findWarp( 0, 0 ) == nullptr );
}

SW_TEST_CASE( OverworldZoneTrackerTest, MapMakesOneActiveZoneWithItsTags )
{
    OverworldZoneTracker tracker;
    SW_EXPECT_TRUE( tracker.getActiveZone() == nullptr );
    SW_EXPECT_TRUE( tracker.getActiveZoneID().empty() );
    SW_EXPECT_FALSE( tracker.isClearGateLocked() );

    SW_EXPECT_LOG( "TagRegistry.Undeclared" );
    SW_EXPECT_FALSE( tracker.setFromMap( "maps/gym.xml", "Gym", 10, 4, "OverworldTest.Undeclared" ) ); // 선언되지 않은 태그는 붙지 않고 실패다
    const TagID indoorTag = "OverworldTest.Indoors"_tag;
    const TagID dungeon = "OverworldTest.Dungeon"_tag;
    (void)"OverworldTest.Gym"_tag;
    SW_REQUIRE_TRUE( tracker.setFromMap( "maps/gym.xml", "Gym", 10, 4, "OverworldTest.Gym, Zone.ClearGate\tOverworldTest.Indoors" ) );
    SW_EXPECT_TRUE( tracker.getActiveZoneID() == "Gym" );
    SW_EXPECT_TRUE( tracker.hasActiveZoneTag( indoorTag ) );
    SW_EXPECT_FALSE( tracker.hasActiveZoneTag( dungeon ) );
    SW_EXPECT_TRUE( tracker.isClearGateLocked() ); // 태그가 잠근다
    SW_EXPECT_EQUAL( 9, tracker.getCameraBounds()._max._x );
    SW_EXPECT_EQUAL( 3, tracker.getCameraBounds()._max._y );

    tracker.setClearGateLocked( false );
    SW_EXPECT_FALSE( tracker.isClearGateLocked() );

    SW_REQUIRE_TRUE( tracker.setFromMap( "maps/town.xml", "", 0, 0 ) ); // 이름이 없으면 경로가 id 다
    SW_EXPECT_TRUE( tracker.getActiveZoneID() == "maps/town.xml" );
    SW_EXPECT_FALSE( tracker.isClearGateLocked() );
    SW_EXPECT_EQUAL( 0, tracker.getCameraBounds()._max._x );

    tracker.activate( "no such zone" );
    SW_EXPECT_TRUE( tracker.getActiveZoneID() == "maps/town.xml" );
    tracker.clear();
    SW_EXPECT_TRUE( tracker.getActiveZone() == nullptr );
    SW_EXPECT_EQUAL( 0, tracker.getCameraBounds()._max._x );
}

/** @brief [OverworldTileMapTest] 통과 표시와 타일 비주얼은 맵 안 칸에만 적힌다. 맵 밖 쓰기는 무시하고 맵 밖 읽기는 기본값이다. */
SW_TEST_CASE( OverworldTileMapTest, PassThroughAndVisualAreWrittenInsideTheMapOnly )
{
    TileMap map;
    map.resize( 3, 2 );
    SW_EXPECT_FALSE( map.isPassThrough( 1, 1 ) );
    map.setPassThrough( 1, 1, true );
    SW_EXPECT_TRUE( map.isPassThrough( 1, 1 ) );
    SW_EXPECT_FALSE( map.isPassThrough( 0, 1 ) ); // 이웃 칸은 그대로다
    map.setPassThrough( 1, 1, false );
    SW_EXPECT_FALSE( map.isPassThrough( 1, 1 ) );
    map.setPassThrough( 9, 9, true ); // 맵 밖 쓰기는 무시한다
    SW_EXPECT_FALSE( map.isPassThrough( 9, 9 ) );

    OverworldTileVisual visual;
    visual._height  = 3;
    visual._tintR   = 10;
    visual._atlasID = 2;
    map.setTileVisual( 2, 1, visual );
    const OverworldTileVisual written = map.getTileVisual( 2, 1 );
    SW_EXPECT_EQUAL( uint8( 3 ), written._height );
    SW_EXPECT_EQUAL( uint8( 10 ), written._tintR );
    SW_EXPECT_EQUAL( uint8( 2 ), written._atlasID );
    SW_EXPECT_EQUAL( uint8( 0 ), map.getTileVisual( 1, 1 )._height ); // 이웃 칸은 그대로다

    map.setTileVisual( 3, 0, visual ); // 맵 밖 쓰기는 무시한다
    SW_EXPECT_EQUAL( uint8( 0 ), map.getTileVisual( 3, 0 )._height );
    SW_EXPECT_EQUAL( OverworldTileVisual{}._tintR, map.getTileVisual( 3, 0 )._tintR ); // 맵 밖 읽기는 기본값이다
}

SW_TEST_FILE_END()
