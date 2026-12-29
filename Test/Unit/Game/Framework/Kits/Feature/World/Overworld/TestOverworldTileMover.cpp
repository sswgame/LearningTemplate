#include "pch.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Kits/Feature/World/Overworld/OverworldTileMover.h"
#include "Game/Framework/Kits/Feature/World/Overworld/TileMap.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestOverworldTileMover )

using namespace sw;

namespace
{
    /** @struct TileMapTestAccess @brief `TileMap` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TileMapTestAccess
    {
        static constexpr const utf8* kIsFlagSet       = "isFlagSet";
        static constexpr const utf8* kSetFlag         = "setFlag";
        static constexpr const utf8* kSetOrUpdateWarp = "setOrUpdateWarp";

        static bool isFlagSet( const TileMap& self, TileFlagLayer layer, int32 x, int32 y ) { return test::ReflectedMethod<bool( TileFlagLayer, int32, int32 )>::call( self, kIsFlagSet, layer, x, y ); }
        static void setFlag( TileMap& self, TileFlagLayer layer, int32 x, int32 y, bool bSet ) { test::ReflectedMethod<void( TileFlagLayer, int32, int32, bool )>::call( self, kSetFlag, layer, x, y, bSet ); }
        static void setOrUpdateWarp( TileMap& self, const TileWarp& warp ) { test::ReflectedMethod<void( const TileWarp& )>::call( self, kSetOrUpdateWarp, warp ); }
    };

    constexpr const utf8* kSettingsField = "_settings"; ///< `OverworldTileMover::_settings` 의 `PROPERTY( NoSave )` 칸

    /** @brief 이동기가 쓰는 설정의 사본입니다. */
    OverworldTileMoverRules getSettings( const OverworldTileMover& mover ) { return test::ReflectedFieldRead::readReference<OverworldTileMoverRules>( mover, kSettingsField ); }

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

        void applyMove( float32 x, float32 y )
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
            applyMove( 1.0f, 0.0f );
            finishStep();
        }

        static vector<uint8> save( const OverworldTileMover& mover )
        {
            return StateBytesTestUtil::computeStateBytes( mover );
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
    OverworldFixture fixture;
    fixture.applyMove( 0.0f, 1.0f );
    SW_EXPECT_EQUAL( 2, fixture._mover.getTileX() );
    SW_EXPECT_EQUAL( 1, fixture._mover.getTileY() );
    SW_EXPECT_TRUE( fixture._mover.getLocomotion().getFacing() == FacingDirection::Up );
    SW_EXPECT_TRUE( fixture._mover.getLocomotion().getState() == LocomotionState::Walk );
    SW_EXPECT_TRUE( fixture._mover.consumeMovedFlag() );
    SW_EXPECT_FALSE( fixture._mover.consumeMovedFlag() );

    int32 facingX = 0;
    int32 facingY = 0;
    fixture._mover.getFacingTile( facingX, facingY );
    SW_EXPECT_EQUAL( 2, facingX );
    SW_EXPECT_EQUAL( 0, facingY );
}

SW_TEST_CASE( OverworldTileMoverTest, DeadZoneAndUnfinishedStepIgnoreInput )
{
    OverworldFixture fixture;
    fixture.applyMove( 0.4f, 0.4f );
    SW_EXPECT_EQUAL( 2, fixture._mover.getTileX() );
    SW_EXPECT_EQUAL( 2, fixture._mover.getTileY() );

    fixture.applyMove( 1.0f, 0.0f );
    fixture.applyMove( 1.0f, 0.0f ); // 걸음이 끝나기 전 입력은 받지 않는다
    SW_EXPECT_EQUAL( 3, fixture._mover.getTileX() );
    fixture.finishStep();
    SW_EXPECT_TRUE( fixture._mover.getLocomotion().getState() == LocomotionState::Idle );
    fixture.applyMove( 1.0f, 0.0f );
    SW_EXPECT_EQUAL( 4, fixture._mover.getTileX() );
}

SW_TEST_CASE( OverworldTileMoverTest, BlockedTileOnlyTurns )
{
    OverworldFixture fixture;
    fixture._map.setWalkable( 3, 2, false );
    fixture.applyMove( 1.0f, 0.0f );
    SW_EXPECT_EQUAL( 2, fixture._mover.getTileX() );
    SW_EXPECT_TRUE( fixture._mover.getLocomotion().getFacing() == FacingDirection::Right );
    SW_EXPECT_TRUE( fixture._mover.getLocomotion().getState() == LocomotionState::Idle );
    SW_EXPECT_FALSE( fixture._mover.consumeMovedFlag() );

    fixture._mover.setPosition( 4, 4 );
    fixture.applyMove( 1.0f, 0.0f ); // 맵 밖도 막힌 칸이다
    SW_EXPECT_EQUAL( 4, fixture._mover.getTileX() );
}

SW_TEST_CASE( OverworldTileMoverTest, DisabledInputStillFinishesTheStep )
{
    OverworldFixture fixture;
    fixture.applyMove( 1.0f, 0.0f );
    fixture._mover.setInputEnabled( false );
    fixture.finishStep(); // 화면 전환 중에도 걸음은 끝난다
    SW_EXPECT_TRUE( fixture._mover.getLocomotion().getState() == LocomotionState::Idle );
    fixture.applyMove( 1.0f, 0.0f );
    SW_EXPECT_EQUAL( 3, fixture._mover.getTileX() );
}

SW_TEST_CASE( OverworldTileMoverTest, InteractWinsOverMoveAndIsConsumedOnce )
{
    OverworldFixture fixture;
    ControlIntent    intent;
    intent._move = float2{ 1.0f, 0.0f };
    intent.setButton( OverworldFixture::kInteractButton, true );
    intent.addTrigger( OverworldFixture::kInteractButton, 0.0f, 0.0f, ControlViewTick::makePresent() );
    fixture._mover.update( GameSeconds{ 0.0f }, intent, OverworldFixture::kInteractButton );
    SW_EXPECT_EQUAL( 2, fixture._mover.getTileX() );
    SW_EXPECT_TRUE( fixture._mover.getLocomotion().getState() == LocomotionState::Interact );
    SW_EXPECT_TRUE( fixture._mover.consumeInteractRequest() );
    SW_EXPECT_FALSE( fixture._mover.consumeInteractRequest() );

    fixture.finishStep();
    fixture._mover.update( GameSeconds{ 0.0f }, intent, nullopt ); // 버튼이 없는 폰은 상호작용하지 않고 걷는다
    SW_EXPECT_EQUAL( 3, fixture._mover.getTileX() );
    SW_EXPECT_FALSE( fixture._mover.consumeInteractRequest() );
}

// 결함: 걸음 시간 0 이면 타이머가 서지 않아 `Walk` 에 영원히 갇혀 다시는 입력을 받지 못했다.
SW_TEST_CASE( OverworldTileMoverTest, InteractLockExpiresWithTimeAlone )
{
    OverworldFixture fixture;
    ControlIntent    intent;
    intent.setButton( OverworldFixture::kInteractButton, true );
    intent.addTrigger( OverworldFixture::kInteractButton, 0.0f, 0.0f, ControlViewTick::makePresent() );
    fixture._mover.update( GameSeconds{ 0.0f }, intent, OverworldFixture::kInteractButton );
    fixture._mover.advanceTime( GameSeconds{ 1.0f } ); // 대화가 열려 있는 동안
    SW_EXPECT_TRUE( fixture._mover.getLocomotion().getState() == LocomotionState::Idle );
}

SW_TEST_CASE( OverworldTileMoverTest, ZeroStepTimeDoesNotLockTheWalker )
{
    OverworldFixture        fixture;
    OverworldTileMoverRules settings = getSettings( fixture._mover );
    settings._step            = Duration::zero();
    fixture._mover.setSettings( settings );
    fixture.applyMove( 1.0f, 0.0f );
    fixture.applyMove( 1.0f, 0.0f );
    SW_EXPECT_EQUAL( 4, fixture._mover.getTileX() );
}

SW_TEST_CASE( OverworldTileMoverTest, WarpIsRequestedOnceAndWinsOverEncounter )
{
    OverworldFixture fixture;
    TileWarp         warp{};
    warp._tileX       = 3;
    warp._tileY       = 2;
    warp._targetMap   = "maps/next.tilemap.xml";
    warp._targetTileX = 7;
    warp._targetTileY = 8;
    TileMapTestAccess::setOrUpdateWarp( fixture._map, warp );
    TileMapTestAccess::setFlag( fixture._map, TileFlagLayer::Encounter, 3, 2, true );
    OverworldTileMoverRules settings = getSettings( fixture._mover );
    settings._encounterRate          = 1.0f;
    fixture._mover.setSettings( settings );

    fixture.walkRight();
    string path;
    int32  spawnX = 0;
    int32  spawnY = 0;
    SW_REQUIRE_TRUE( fixture._mover.consumeWarpRequest( path, spawnX, spawnY ) );
    SW_EXPECT_TRUE( path == "maps/next.tilemap.xml" );
    SW_EXPECT_EQUAL( 7, spawnX );
    SW_EXPECT_EQUAL( 8, spawnY );
    SW_EXPECT_FALSE( fixture._mover.consumeWarpRequest( path, spawnX, spawnY ) );
    SW_EXPECT_FALSE( fixture._mover.consumeEncounterRequest() );
}

SW_TEST_CASE( OverworldTileMoverTest, EncounterCountsOnlyEncounterTilesByPeriod )
{
    OverworldFixture fixture;
    fixture._mover.setPosition( 0, 2 );
    TileMapTestAccess::setFlag( fixture._map, TileFlagLayer::Encounter, 2, 2, true );
    TileMapTestAccess::setFlag( fixture._map, TileFlagLayer::Encounter, 3, 2, true );
    fixture.walkRight(); // 1,2 는 조우 칸이 아니다
    fixture.walkRight();
    SW_EXPECT_FALSE( fixture._mover.consumeEncounterRequest() );
    fixture.walkRight(); // 조우 칸 두 걸음 = 주기 1 / 0.5
    SW_EXPECT_TRUE( fixture._mover.consumeEncounterRequest() );
    SW_EXPECT_FALSE( fixture._mover.consumeEncounterRequest() );

    OverworldFixture off;
    OverworldTileMoverRules offRules = getSettings( off._mover );
    offRules._encounterRate          = 0.0f;
    off._mover.setSettings( offRules );
    TileMapTestAccess::setFlag( off._map, TileFlagLayer::Encounter, 3, 2, true );
    TileMapTestAccess::setFlag( off._map, TileFlagLayer::Encounter, 4, 2, true );
    off.walkRight();
    off.walkRight();
    SW_EXPECT_FALSE( off._mover.consumeEncounterRequest() );
}

SW_TEST_CASE( OverworldTileMoverTest, StateRoundTripsMidStep )
{
    OverworldFixture fixture;
    fixture.applyMove( 1.0f, 0.0f );
    const vector<uint8> listSaved = OverworldFixture::save( fixture._mover );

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
    OverworldFixture fixture;
    vector<uint8>    listBytes = OverworldFixture::save( fixture._mover );
    listBytes[OverworldFixture::findFlagByteOffset()] |= OverworldFixture::kWarpPendingBit;

    OverworldFixture target;
    target._mover.setPosition( 1, 1 );
    Archive reading( listBytes.data(), listBytes.size() );
    SW_EXPECT_FALSE( target._mover.readState( reading ) );
    SW_EXPECT_EQUAL( 1, target._mover.getTileX() );
}

SW_TEST_CASE( OverworldTileMoverTest, TruncatedOrBadFlagBytesLeaveTheStateAlone )
{
    OverworldFixture fixture;
    fixture._mover.setPosition( 4, 4 );
    const vector<uint8> listSaved = OverworldFixture::save( fixture._mover );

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
    first._targetMap = "maps/a.tilemap.xml";
    TileWarp second{};
    second._tileX     = 1;
    second._tileY     = 1;
    second._targetMap = "maps/b.tilemap.xml";
    TileMapTestAccess::setOrUpdateWarp( map, first );
    TileMapTestAccess::setOrUpdateWarp( map, second );
    first._targetMap = "maps/c.tilemap.xml";
    TileMapTestAccess::setOrUpdateWarp( map, first );
    SW_REQUIRE_NOT_NULL( map.findWarp( 0, 0 ) );
    SW_EXPECT_TRUE( map.findWarp( 0, 0 )->_targetMap == "maps/c.tilemap.xml" );

    map.removeWarp( 0, 0 ); // 뒤 원소의 번호가 당겨져도 찾아야 한다
    SW_EXPECT_TRUE( map.findWarp( 0, 0 ) == nullptr );
    SW_REQUIRE_NOT_NULL( map.findWarp( 1, 1 ) );
    SW_EXPECT_TRUE( map.findWarp( 1, 1 )->_targetMap == "maps/b.tilemap.xml" );
}

SW_TEST_CASE( OverworldTileMapTest, EdgePresetStampsOneEdge )
{
    TileMap map;
    map.resize( 3, 2 );
    map.setWalkable( 1, 0, false );
    map.paintEdgeWarpPreset( 1, "maps/east.tilemap.xml", 5, 6 ); // 동쪽
    SW_EXPECT_TRUE( map.isWalkable( 2, 0 ) );
    SW_EXPECT_TRUE( map.isWalkable( 2, 1 ) );
    SW_EXPECT_FALSE( map.isWalkable( 1, 0 ) );
    SW_REQUIRE_NOT_NULL( map.findWarp( 2, 1 ) );
    SW_EXPECT_EQUAL( 5, map.findWarp( 2, 1 )->_targetTileX );

    map.paintEdgeWarpPreset( 0, "", 0, 0 ); // 대상이 없으면 칠하지 않는다
    SW_EXPECT_TRUE( map.findWarp( 0, 0 ) == nullptr );

    SW_EXPECT_LOG( "AssetRef.WrongType" );
    map.paintEdgeWarpPreset( 0, "maps/north.scene.xml", 0, 0 ); // 타일맵이 아니다 — 같은 맵 워프로 바꿔 칠하지 않는다
    SW_EXPECT_TRUE( map.findWarp( 0, 0 ) == nullptr );
}

/** @brief [OverworldTileMapTest] 통과 표시와 타일 비주얼은 맵 안 칸에만 적힌다. 맵 밖 쓰기는 무시하고 맵 밖 읽기는 기본값이다. */
SW_TEST_CASE( OverworldTileMapTest, PassThroughAndVisualAreWrittenInsideTheMapOnly )
{
    TileMap map;
    map.resize( 3, 2 );
    SW_EXPECT_FALSE( TileMapTestAccess::isFlagSet( map, TileFlagLayer::PassThrough, 1, 1 ) );
    TileMapTestAccess::setFlag( map, TileFlagLayer::PassThrough, 1, 1, true );
    SW_EXPECT_TRUE( TileMapTestAccess::isFlagSet( map, TileFlagLayer::PassThrough, 1, 1 ) );
    SW_EXPECT_FALSE( TileMapTestAccess::isFlagSet( map, TileFlagLayer::PassThrough, 0, 1 ) ); // 이웃 칸은 그대로다
    TileMapTestAccess::setFlag( map, TileFlagLayer::PassThrough, 1, 1, false );
    SW_EXPECT_FALSE( TileMapTestAccess::isFlagSet( map, TileFlagLayer::PassThrough, 1, 1 ) );
    TileMapTestAccess::setFlag( map, TileFlagLayer::PassThrough, 9, 9, true ); // 맵 밖 쓰기는 무시한다
    SW_EXPECT_FALSE( TileMapTestAccess::isFlagSet( map, TileFlagLayer::PassThrough, 9, 9 ) );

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
