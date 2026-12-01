// IntentRewindTest: 되감기 세션의 키 찍기 · 되돌리기 왕복, 키 바이트 수와 메모리 상한, 나눠 다시 돌기. 앞의 케이스는 상태가 정수 하나인 가짜 세계로 순서만 보고,
// 뒤의 케이스는 실제 장면(`ControlSceneRewindWorld` + 게임 인스턴스 스냅샷)으로 키 왕복과 기록 → 재생 해시를 본다. 키 찍기 · 복원 시간은 bench 케이스가 로그로만 남긴다(nogpu).
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Log/Logger.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/TestFramework/TestCaseRegistration.h"
#include "Core/Time/IClock.h"

#include "Engine/Config/GameTimeScaleSubsystem.h"
#include "Engine/Module/ModuleRegistrationHostSubsystem.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Replay/ReplayFile.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSubsystem.h"

#include "GameFramework/Runtime/Character/Control/ControlSystem.h"
#include "GameFramework/Runtime/Character/Control/Controller/ControlSceneRewindWorld.h"
#include "GameFramework/Runtime/Character/Control/Intent/ControlIntentHistory.h"
#include "GameFramework/Runtime/Character/Control/Intent/IntentRewindSession.h"
#include "GameFramework/Runtime/Character/Replay/ReplayPlayer.h"
#include "GameFramework/Runtime/Character/Replay/ReplayRecorder.h"
#include "GameFramework/Runtime/Character/Replay/ReplaySubsystem.h"
#include "GameFramework/Runtime/Foundation/Flow/GameInstance.h"
#include "GameFramework/Runtime/Foundation/Save/Local/MemoryLocalStore.h"
#include "GameFramework/Runtime/Foundation/Save/LocalStoreSubsystem.h"
#include "GameFramework/Runtime/Foundation/Subsystem/GameSubsystems.h"

namespace
{
    /** @brief 상태가 64 비트 값 하나인 세계입니다. 키는 상태 · 틱을 앞에 적고 @p keyBytes 바이트까지 0 으로 채운다(바이트 수를 테스트가 정한다). */
    class CounterRewindWorld final : public sw::IIntentRewindWorld
    {
    public:
        static constexpr size_t kStateBytes = sizeof( uint64 ) + sizeof( uint32 );

        explicit CounterRewindWorld( size_t keyBytes )
            : _keyBytes{ keyBytes < kStateBytes ? kStateBytes : keyBytes }
        {
        }

        uint32 getTick() const override { return _tick; }
        bool   loadRecording( const sw::ReplayFile& ) override { return true; } // 이 세계는 틀 트랙이 없다
        bool   captureKey( sw::vector<uint8>& outBytes ) override
        {
            outBytes.assign( _keyBytes, uint8{ 0 } );
            sw::ByteOrderCodec::writeUint64( outBytes.data(), _state );
            sw::ByteOrderCodec::writeUint32( outBytes.data() + sizeof( uint64 ), _tick );
            ++_captureCount;
            return true;
        }
        bool restoreKey( uint32 keyTick, const sw::vector<uint8>& bytes ) override
        {
            sw::ByteReader reader( bytes.data(), bytes.size() );
            const uint64   state = reader.readUint64();
            const uint32   tick  = reader.readUint32();
            if ( reader.hasOverflowed() || tick != keyTick )
                return false;
            _state = state;
            _tick  = keyTick;
            ++_restoreCount;
            return true;
        }
        void stepTick() override
        {
            _state = sw::RandomMix::mix64( _state ^ ( static_cast<uint64>( _tick ) + 1 ) );
            ++_tick;
        }
        uint64 stepReplayTick( float32 ) override
        {
            const uint64 headHash = _state;
            stepTick();
            return headHash;
        }

        uint64 getState() const { return _state; }
        uint32 getCaptureCount() const { return _captureCount; }
        uint32 getRestoreCount() const { return _restoreCount; }

    private:
        size_t _keyBytes;
        uint64 _state{ 0x5eedu };
        uint32 _tick{ 0 };
        uint32 _captureCount{ 0 };
        uint32 _restoreCount{ 0 };
    };

    sw::IntentRewindDesc makeConfig( int32 intervalTicks, int32 maxMegabytes )
    {
        sw::IntentRewindDesc config;
        config._intervalTicks = intervalTicks;
        config._maxMegabytes  = maxMegabytes;
        return config;
    }

    /** @brief 호스트 한 프레임처럼 키 찍기 → 틱 하나를 @p tickCount 번 돕니다. @p pListState 가 있으면 틱마다(돌기 전 · 마지막 뒤) 상태를 틱 번호 자리에 적는다. */
    void runHost( sw::IntentRewindSession& session, CounterRewindWorld& world, uint32 tickCount, sw::vector<uint64>* pListState )
    {
        for ( uint32 step = 0; step < tickCount; ++step )
        {
            if ( pListState != nullptr )
                pListState->push_back( world.getState() );
            SW_EXPECT_TRUE( session.captureIfDue() );
            world.stepTick();
        }
        if ( pListState != nullptr )
            pListState->push_back( world.getState() );
    }

    /** @brief 세이브 슬롯이 메모리 저장소인 게임 인스턴스입니다. 기동하지 않고 스냅샷 찍기 · 되돌리기만 쓴다(활성 장면은 테스트의 지역 씬 매니저). */
    class RewindTestGame final : public sw::GameInstance
    {
    public:
        explicit RewindTestGame( sw::MemoryLocalStoreBackend& database )
            : GameInstance( sw::make_unique<sw::LocalStoreSubsystem>( sw::make_unique<sw::MemoryLocalStore>( &database, sw::LocalSealContext{} ) ) )
        {
        }
    };

    /** @brief 지역 씬 매니저에 빈 활성 장면을 세우고 오브젝트 @p objectCount 개(장면 컴포넌트 하나씩)를 둡니다. 실패하면 nullptr 입니다. */
    sw::GameObjectManager* openRewindScene( sw::SceneSubsystem& sceneManager, uint32 objectCount )
    {
        constexpr const utf8* kSceneID = "scenes/rewind.scene";
        sw::Scene* const      pScene   = sceneManager.createEmptyActiveScene( kSceneID );
        if ( pScene == nullptr )
            return nullptr;
        pScene->setSourcePath( kSceneID );
        sw::GameObjectManager* const pManager = pScene->getObjectManager();
        if ( pManager == nullptr )
            return nullptr;
        for ( uint32 index = 0; index < objectCount; ++index )
        {
            sw::GameObject* const pObject = pManager->createGameObject( sw::hashed_string( index == 0 ? "Marker" : "Prop" ) );
            if ( pObject == nullptr || pObject->addComponent<sw::SceneComponent>() == nullptr )
                return nullptr;
        }
        return pManager;
    }
} // namespace

using namespace sw;

/** @brief [IntentRewindTest] 키는 간격의 배수 틱에서 한 번만 찍히고, 버퍼의 바이트 수는 든 키 바이트의 합이다 */
SW_TEST_CASE( IntentRewindTest, KeysAreCapturedOnceOnIntervalTicks )
{
    constexpr size_t    kKeyBytes = 64;
    CounterRewindWorld  world{ kKeyBytes };
    IntentRewindSession session;
    SW_REQUIRE_TRUE( session.initialize( makeConfig( 10, 64 ), &world ) );

    runHost( session, world, 35, nullptr ); // 틱 0 · 10 · 20 · 30 에서 찍는다
    SW_EXPECT_EQUAL( size_t( 4 ), session.getBuffer().getCount() );
    SW_EXPECT_EQUAL( 4 * kKeyBytes, session.getBuffer().getByteCount() );
    SW_EXPECT_EQUAL( 4u, world.getCaptureCount() );

    SW_EXPECT_TRUE( session.captureIfDue() ); // 틱 35 는 차례가 아니다
    SW_EXPECT_EQUAL( 4u, world.getCaptureCount() );
    uint32 earliestTick = 99;
    SW_REQUIRE_TRUE( session.findEarliestSeekableTick( earliestTick ) );
    SW_EXPECT_EQUAL( 0u, earliestTick );
}

/** @brief [IntentRewindTest] 뒤로 가는 되감기는 목표 이하의 가장 가까운 키로 되돌리고 그 뒤 키를 버린 뒤, 나눠 다시 돌아 처음과 같은 상태에 닿는다 */
SW_TEST_CASE( IntentRewindTest, SeekBackReplaysTheRecordedTrajectory )
{
    CounterRewindWorld  world{ 32 };
    IntentRewindSession session;
    SW_REQUIRE_TRUE( session.initialize( makeConfig( 10, 64 ), &world ) );
    vector<uint64> listState;
    runHost( session, world, 50, &listState ); // listState[tick] = 그 틱의 상태, 키는 0 · 10 · 20 · 30 · 40
    SW_REQUIRE_EQUAL( size_t( 51 ), listState.size() );
    SW_REQUIRE_EQUAL( size_t( 5 ), session.getBuffer().getCount() );

    SW_REQUIRE_TRUE( session.beginSeek( 25 ) );
    SW_EXPECT_EQUAL( 1u, world.getRestoreCount() );
    SW_EXPECT_EQUAL( 20u, world.getTick() );
    SW_EXPECT_EQUAL( listState[20], world.getState() );
    SW_EXPECT_EQUAL( size_t( 3 ), session.getBuffer().getCount() ); // 30 · 40 은 갈라질 미래라 버렸다
    SW_EXPECT_TRUE( session.isSeeking() );
    SW_EXPECT_EQUAL( 5u, session.getRemainingTickCount() );

    SW_EXPECT_EQUAL( 3u, session.stepSeek( 2 ) ); // 한 프레임에 두 틱만
    SW_EXPECT_EQUAL( 22u, world.getTick() );
    SW_EXPECT_EQUAL( 0u, session.stepSeek( 100 ) );
    SW_EXPECT_FALSE( session.isSeeking() );
    SW_EXPECT_EQUAL( 25u, world.getTick() );
    SW_EXPECT_EQUAL( listState[25], world.getState() );

    // 그 자리에서 이어 돌면 버린 키를 다시 찍고 처음 궤적의 끝과 같다. 틱 20 의 키는 이미 있어 다시 찍지 않았다.
    runHost( session, world, 25, nullptr );
    SW_EXPECT_EQUAL( listState[50], world.getState() );
    SW_EXPECT_EQUAL( size_t( 5 ), session.getBuffer().getCount() );
    SW_EXPECT_EQUAL( 7u, world.getCaptureCount() );
}

/** @brief [IntentRewindTest] 지금보다 앞의 목표는 되돌리지 않고 앞으로만 돈다 */
SW_TEST_CASE( IntentRewindTest, SeekForwardDoesNotRestore )
{
    CounterRewindWorld  world{ 16 };
    IntentRewindSession session;
    SW_REQUIRE_TRUE( session.initialize( makeConfig( 10, 64 ), &world ) );
    runHost( session, world, 10, nullptr );
    SW_REQUIRE_TRUE( session.beginSeek( 15 ) );
    SW_EXPECT_EQUAL( 0u, world.getRestoreCount() );
    SW_EXPECT_EQUAL( 0u, session.stepSeek( 100 ) );
    SW_EXPECT_EQUAL( 15u, world.getTick() );
    SW_EXPECT_TRUE( session.beginSeek( 15 ) ); // 지금 틱이 목표면 돌 것이 없다
    SW_EXPECT_FALSE( session.isSeeking() );
}

/** @brief [IntentRewindTest] 메모리 상한을 넘으면 가장 오래된 키부터 버리고, 버린 범위로는 되감지 못한다(세계는 그대로). 상한보다 큰 키 하나는 넣지 않는다 */
SW_TEST_CASE( IntentRewindTest, MemoryCapDropsTheOldestKeys )
{
    constexpr size_t    kKeyBytes = size_t{ 400 } * 1024; // 1 MiB 상한에 둘까지 든다
    CounterRewindWorld  world{ kKeyBytes };
    IntentRewindSession session;
    SW_REQUIRE_TRUE( session.initialize( makeConfig( 10, 1 ), &world ) );
    runHost( session, world, 35, nullptr ); // 0 · 10 · 20 · 30 을 찍고 0 · 10 을 버린다
    SW_EXPECT_EQUAL( size_t( 2 ), session.getBuffer().getCount() );
    SW_EXPECT_EQUAL( 2 * kKeyBytes, session.getBuffer().getByteCount() );
    uint32 earliestTick = 0;
    SW_REQUIRE_TRUE( session.findEarliestSeekableTick( earliestTick ) );
    SW_EXPECT_EQUAL( 20u, earliestTick );

    SW_EXPECT_LOG( "IntentRewindSession.IntentRewindSessionNoKeyBefore" );
    SW_EXPECT_FALSE( session.beginSeek( 5 ) );
    SW_EXPECT_EQUAL( 35u, world.getTick() );
    SW_EXPECT_EQUAL( 0u, world.getRestoreCount() );
    SW_EXPECT_FALSE( session.isSeeking() );

    CounterRewindWorld  hugeWorld{ size_t{ 2 } * 1024 * 1024 };
    IntentRewindSession hugeSession;
    SW_REQUIRE_TRUE( hugeSession.initialize( makeConfig( 10, 1 ), &hugeWorld ) );
    SW_EXPECT_LOG( "IntentRewind.RewindKeyTickBytes" );
    SW_EXPECT_FALSE( hugeSession.captureIfDue() );
    SW_EXPECT_EQUAL( size_t( 0 ), hugeSession.getBuffer().getCount() );
}

/** @brief [IntentRewindTest] 세계가 없거나 설정이 범위 밖이면 시작하지 않는다 */
SW_TEST_CASE( IntentRewindTest, RefusesToStartWithoutWorldOrRange )
{
    CounterRewindWorld  world{ 16 };
    IntentRewindSession session;
    SW_EXPECT_LOG( "IntentRewindSession.IntentRewindSessionRefusedStartNo" );
    SW_EXPECT_FALSE( session.initialize( makeConfig( 10, 64 ), nullptr ) );
    SW_EXPECT_LOG( "IntentRewind.IntentRewindBufferRefusedStartSettings" );
    SW_EXPECT_FALSE( session.initialize( makeConfig( 0, 64 ), &world ) );
    SW_EXPECT_EQUAL( 0u, session.getWorldTick() );
}

/** @brief [IntentRewindTest] 실제 장면의 키(게임 인스턴스 스냅샷)는 되돌리면 키 뒤에 생긴 오브젝트를 걷고 조종 틱을 키 틱으로 맞춘다 */
SW_TEST_CASE( IntentRewindTest, SceneKeyRoundTrips )
{
    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const game::ScopedGameScope scoped{ scope };
    GameObjectManager* const    pManager = openRewindScene( sceneManager, 8 );
    SW_REQUIRE_NOT_NULL( pManager );

    MemoryLocalStoreBackend database;
    RewindTestGame          instance{ database };
    ControlSceneRewindWorld world{ instance, *pManager, 1.0f / 60.0f };
    ControlSystem::getOrCreate( *pManager ).setTick( 7 );
    SW_EXPECT_EQUAL( 7u, world.getTick() );

    vector<uint8> key;
    SW_REQUIRE_TRUE( world.captureKey( key ) );
    SW_EXPECT_TRUE( key.empty() == false );

    SW_REQUIRE_NOT_NULL( pManager->createGameObject( hashed_string( "AfterKey" ) ) );
    ControlSystem::getOrCreate( *pManager ).setTick( 12 );
    SW_REQUIRE_TRUE( world.restoreKey( 7, key ) );
    SW_EXPECT_EQUAL( 7u, world.getTick() );
    SW_EXPECT_NULL( pManager->findGameObjectByName( hashed_string( "AfterKey" ) ) );
    SW_EXPECT_NOT_NULL( pManager->findGameObjectByName( hashed_string( "Marker" ) ) );
}

/**
 * @brief [IntentRewindTest] 실제 장면을 기록기로 기록하고 재생기로 열면(첫 키로 되돌린다) 틱마다 같은 자리(조종 단계 첫머리)에서 잰 해시가 기록과 같고, 가운데 키로 탐색해도 같다.
 * @details 장면이 움직이지 않아 dt 가 해시에 들지 않는다. 키 복원 뒤의 장면이 같은 해시를 내는지(오브젝트 번호 · 순서)와 두 자리가 하나인지를 본다.
 *          첫 프레임 앞의 dt 0 프레임은 시작 키를 낡게 해 첫 틱이 도는 프레임에 다시 찍힌다.
 */
SW_TEST_CASE( IntentRewindTest, SceneReplayMatchesRecordedHashes )
{
    constexpr uint32    kTickCount   = 12;
    constexpr uint32    kKeyInterval = 5;
    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const game::ScopedGameScope scoped{ scope };
    GameObjectManager* const    pManager = openRewindScene( sceneManager, 8 );
    SW_REQUIRE_NOT_NULL( pManager );

    MemoryLocalStoreBackend  database;
    RewindTestGame           instance{ database };
    ControlSceneRewindWorld  world{ instance, *pManager, 1.0f / 60.0f };
    ControlSystem&           control = ControlSystem::getOrCreate( *pManager );
    expected<ReplayRecorder> started = ReplayRecorder::start( 1, world, kKeyInterval );
    SW_REQUIRE_TRUE( started.has_value() );
    ReplayRecorder& recorder = *started;
    SW_REQUIRE_TRUE( control.attachReplayRecorder( recorder ) );
    SW_EXPECT_TRUE( recorder.captureKeyIfDue( 0.0f ) );
    pManager->update( 0.0f );
    for ( uint32 tick = 0; tick < kTickCount; ++tick )
    {
        const float32 deltaSeconds = tick % 5 == 0 ? 1.0f / 30.0f : 1.0f / 60.0f;
        SW_EXPECT_TRUE( recorder.captureKeyIfDue( deltaSeconds ) );
        pManager->update( deltaSeconds );
    }
    control.detachReplayRecorder();
    SW_REQUIRE_EQUAL( kTickCount, world.getTick() );

    ReplayPlayer player;
    SW_REQUIRE_TRUE( player.open( recorder.getFile(), &world, 16 ) );
    SW_EXPECT_EQUAL( 0u, world.getTick() );
    SW_EXPECT_EQUAL( kTickCount, player.getEndTick() );
    player.setTicksPerFrame( kTickCount );
    player.update();
    SW_EXPECT_FALSE( player.hasDiverged() );
    SW_EXPECT_TRUE( player.isFinished() );

    SW_REQUIRE_TRUE( player.seek( 7 ) );
    SW_EXPECT_EQUAL( kKeyInterval, world.getTick() );
    player.update();
    SW_EXPECT_EQUAL( 7u, world.getTick() );
    SW_EXPECT_FALSE( player.hasDiverged() );
}

/**
 * @brief [IntentRewindTest] 기록 세션(`ReplaySubsystem`)이 활성 장면을 기록해 파일로 쓰면, 씨앗은 지금 틱에 실리고 그 파일을 재생기로 끝까지 틀어도 갈라지지 않는다.
 * @details 호스트 순서(게임 인스턴스 `update` 뒤에 같은 dt 로 씬 틱)를 손으로 돈다. 두 번째 시작은 거절, 저장하면 기록이 멈춘다.
 */
SW_TEST_CASE( IntentRewindTest, ReplaySessionRecordsSavesAndReplays )
{
    constexpr uint32    kTickCount   = 9;
    constexpr uint32    kKeyInterval = 4;
    constexpr uint32    kSeedTick    = 3;
    constexpr uint32    kSeed        = 0x5eed'0001u;
    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const game::ScopedGameScope scoped{ scope };
    GameObjectManager* const    pManager = openRewindScene( sceneManager, 8 );
    SW_REQUIRE_NOT_NULL( pManager );
    const optional<uint64> buildID = ModuleRegistrationHostSubsystem::findThisBuildID();
    SW_REQUIRE_TRUE( buildID.has_value() );

    MemoryLocalStoreBackend database;
    RewindTestGame          instance{ database };
    ReplaySubsystem         replay{ instance };
    SW_REQUIRE_TRUE( replay.startRecording( kKeyInterval ).has_value() );
    SW_EXPECT_FALSE( replay.startRecording( kKeyInterval ).has_value() );
    for ( uint32 tick = 0; tick < kTickCount; ++tick )
    {
        if ( tick == kSeedTick )
            replay.getWorldSeedSink().notifyDrawn( kSeed );
        replay.update( 1.0f / 60.0f );
        pManager->update( 1.0f / 60.0f );
    }
    const expected<ReplayFile> finished = replay.finishRecording();
    SW_REQUIRE_TRUE( finished.has_value() );
    SW_EXPECT_FALSE( replay.isRecording() );
    SW_EXPECT_FALSE( replay.finishRecording().has_value() );

    vector<uint8> bytes;
    finished->write( bytes );
    ReplayFile file;
    SW_REQUIRE_TRUE( file.read( bytes.data(), bytes.size(), *buildID, "test" ) );
    uint32 seedChunkCount = 0;
    for ( const ReplayChunk& chunk : file.getChunks() )
    {
        if ( chunk._track == ReplayTrack::Seed )
        {
            SW_EXPECT_EQUAL( kSeedTick, chunk._tick );
            ++seedChunkCount;
        }
    }
    SW_EXPECT_EQUAL( 1u, seedChunkCount );

    ControlSceneRewindWorld world{ instance, *pManager, 1.0f / 60.0f };
    ReplayPlayer            player;
    SW_REQUIRE_TRUE( player.open( file, &world, 16 ) );
    SW_EXPECT_EQUAL( kTickCount, player.getEndTick() );
    player.setTicksPerFrame( kTickCount );
    player.update();
    SW_EXPECT_FALSE( player.hasDiverged() );
    SW_EXPECT_TRUE( player.isFinished() );
}

/**
 * @brief [IntentRewindTest] 기록 세션의 재생(`replay.play` · `replay.seek` 의 길)은 트는 동안 게임 시간 정지를 쥐고 프레임마다 기록 틱 하나를 돌며, 탐색한 틱에 선 뒤 끝까지 갈라지지 않고 끝에서 정지를 푼다.
 * @details 호스트 프레임은 세션 `update` 를 손으로 부른다(실제 시간을 기다리지 않는다). 기록 중에는 재생을, 재생 중에는 기록을 시작하지 않는다.
 */
SW_TEST_CASE( IntentRewindTest, ReplaySessionPlaysSeeksAndReleasesThePause )
{
    constexpr uint32       kTickCount   = 9;
    constexpr uint32       kKeyInterval = 4;
    GameTimeScaleSubsystem timeScale;
    SubsystemCollection    scope;
    SceneSubsystem&        sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    SW_REQUIRE_TRUE( scope.registerBorrowed( &timeScale ) );
    const game::ScopedGameScope scoped{ scope };
    GameObjectManager* const    pManager = openRewindScene( sceneManager, 8 );
    SW_REQUIRE_NOT_NULL( pManager );

    MemoryLocalStoreBackend database;
    RewindTestGame          instance{ database };
    ReplaySubsystem         replay{ instance };
    SW_REQUIRE_TRUE( replay.startRecording( kKeyInterval ).has_value() );
    for ( uint32 tick = 0; tick < kTickCount; ++tick )
    {
        replay.update( 1.0f / 60.0f );
        pManager->update( 1.0f / 60.0f );
    }
    expected<ReplayFile> finished = replay.finishRecording();
    SW_REQUIRE_TRUE( finished.has_value() );

    SW_REQUIRE_TRUE( replay.startPlayback( *finished ).has_value() );
    SW_EXPECT_TRUE( replay.isPlaying() );
    SW_EXPECT_TRUE( timeScale.isPaused() );
    SW_EXPECT_FALSE( replay.startRecording( kKeyInterval ).has_value() );
    const ControlSystem* pControl = ControlSystem::find( *pManager );
    SW_REQUIRE_NOT_NULL( pControl );
    SW_EXPECT_EQUAL( 0u, pControl->getTick() );
    replay.update( 1.0f / 60.0f );
    pControl = ControlSystem::find( *pManager );
    SW_REQUIRE_NOT_NULL( pControl );
    SW_EXPECT_EQUAL( 1u, pControl->getTick() );

    SW_REQUIRE_TRUE( replay.seekPlayback( 6 ).has_value() );
    for ( uint32 frame = 0; frame < kTickCount && replay.isPlaying() && replay.findPlayer()->isSeeking(); ++frame )
    {
        replay.update( 1.0f / 60.0f );
    }
    pControl = ControlSystem::find( *pManager );
    SW_REQUIRE_NOT_NULL( pControl );
    SW_EXPECT_EQUAL( 6u, pControl->getTick() );

    for ( uint32 frame = 0; frame < kTickCount && replay.isPlaying(); ++frame )
    {
        replay.update( 1.0f / 60.0f );
    }
    SW_EXPECT_FALSE( replay.isPlaying() );
    SW_EXPECT_FALSE( timeScale.isPaused() );
    pControl = ControlSystem::find( *pManager );
    SW_REQUIRE_NOT_NULL( pControl );
    SW_EXPECT_EQUAL( kTickCount, pControl->getTick() );
}

/**
 * @brief [IntentRewindTest] 로컬 킬캠(`ReplaySubsystem::startKillcam`)은 기록의 마지막 구간을 튼 뒤 죽은 자리로 돌아와 같은 해시에 서고, 기록기가 다시 붙어 기록이 이어진다.
 * @details 죽음은 기록 밖의 상태 바뀜(오브젝트 하나)으로 흉내 낸다. 그 바뀜은 의도에 없으므로, 복귀 뒤의 전체 기록이 끝까지 갈라지지 않으려면 재생기가 죽은 틱의
 *          `Restore` 에서 같은 키로 돌아가야 한다. 호스트 프레임은 세션 `update` 를 손으로 부르고, 킬캠 동안 호스트 씬 틱은 정지(dt 0)다.
 */
SW_TEST_CASE( IntentRewindTest, KillcamReturnsToTheDeathTickAndTheRecordReplays )
{
    constexpr uint32       kDeathTick   = 9;
    constexpr uint32       kAfterTicks  = 3;
    constexpr uint32       kKeyInterval = 4;
    GameTimeScaleSubsystem timeScale;
    SubsystemCollection    scope;
    SceneSubsystem&        sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    SW_REQUIRE_TRUE( scope.registerBorrowed( &timeScale ) );
    const game::ScopedGameScope scoped{ scope };
    GameObjectManager* const    pManager = openRewindScene( sceneManager, 8 );
    SW_REQUIRE_NOT_NULL( pManager );

    MemoryLocalStoreBackend database;
    RewindTestGame          instance{ database };
    ReplaySubsystem         replay{ instance };
    SW_EXPECT_FALSE( replay.startKillcam( Duration::fromSeconds( 0.05 ) ).has_value() ); // 기록 중이 아니다
    SW_REQUIRE_TRUE( replay.startRecording( kKeyInterval ).has_value() );
    for ( uint32 tick = 0; tick < kDeathTick; ++tick )
    {
        replay.update( 1.0f / 60.0f );
        pManager->update( 1.0f / 60.0f );
    }
    SW_REQUIRE_NOT_NULL( pManager->createGameObject( hashed_string( "Downed" ) ) );
    const uint64 deathHash = ControlSystem::computeStateHash( *pManager );

    SW_REQUIRE_TRUE( replay.startKillcam( Duration::fromSeconds( 0.05 ) ).has_value() ); // 3 틱
    SW_EXPECT_TRUE( replay.isKillcam() );
    SW_EXPECT_TRUE( timeScale.isPaused() );
    SW_EXPECT_FALSE( replay.finishRecording().has_value() );
    SW_EXPECT_EQUAL( kDeathTick, replay.findPlayer()->getEndTick() );
    for ( uint32 frame = 0; frame < kDeathTick && replay.isPlaying(); ++frame )
    {
        replay.update( 0.0f );
        pManager->update( 0.0f );
    }
    SW_EXPECT_FALSE( replay.isPlaying() );
    SW_EXPECT_FALSE( timeScale.isPaused() );
    SW_REQUIRE_TRUE( replay.isRecording() );
    const ControlSystem* const pControl = ControlSystem::find( *pManager );
    SW_REQUIRE_NOT_NULL( pControl );
    SW_EXPECT_EQUAL( kDeathTick, pControl->getTick() );
    SW_EXPECT_EQUAL( deathHash, ControlSystem::computeStateHash( *pManager ) );
    SW_EXPECT_NOT_NULL( pManager->findGameObjectByName( hashed_string( "Downed" ) ) );

    for ( uint32 tick = 0; tick < kAfterTicks; ++tick )
    {
        replay.update( 1.0f / 60.0f );
        pManager->update( 1.0f / 60.0f );
    }
    expected<ReplayFile> finished = replay.finishRecording();
    SW_REQUIRE_TRUE( finished.has_value() );
    uint32 restoreCount = 0;
    for ( const ReplayChunk& chunk : finished->getChunks() )
    {
        if ( chunk._track == ReplayTrack::Restore )
        {
            SW_EXPECT_EQUAL( kDeathTick, chunk._tick );
            ++restoreCount;
        }
    }
    SW_EXPECT_EQUAL( 1u, restoreCount );

    ControlSceneRewindWorld world{ instance, *pManager, 1.0f / 60.0f };
    ReplayPlayer            player;
    SW_REQUIRE_TRUE( player.open( *finished, &world, 16 ) );
    SW_EXPECT_EQUAL( kDeathTick + kAfterTicks, player.getEndTick() );
    player.setTicksPerFrame( kDeathTick + kAfterTicks );
    player.update();
    SW_EXPECT_FALSE( player.hasDiverged() );
    SW_EXPECT_TRUE( player.isFinished() );
}

/**
 * @brief [IntentRewindTest] 실제 장면 키 하나의 바이트 수와 찍기 · 복원 시간(ms)입니다. 오브젝트 수마다 로그로만 남긴다.
 * @details 재는 법: Release `App --test --test-run-disabled --test-filter=IntentRewindTest.SceneKeyCost` 5 번, 줄마다 중앙값. 판정은 두지 않는다(리플레이 P0 측정).
 */
SW_TEST_CASE( IntentRewindTest, SceneKeyCost, ._tags = "bench", ._disabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    constexpr uint32 kRounds          = 20;
    const uint32     arrObjectCount[] = { 100, 1000, 10000 };
    for ( const uint32 objectCount : arrObjectCount )
    {
        SubsystemCollection scope;
        SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
        SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
        const game::ScopedGameScope scoped{ scope };
        GameObjectManager* const    pManager = openRewindScene( sceneManager, objectCount );
        SW_REQUIRE_NOT_NULL( pManager );

        MemoryLocalStoreBackend database;
        RewindTestGame          instance{ database };
        ControlSceneRewindWorld world{ instance, *pManager, 1.0f / 60.0f };
        ControlSystem::getOrCreate( *pManager ).setTick( 0 );

        // 측정은 실제 경과라 운영 시계를 이름으로 고른다(게임 층은 OS 시계 헤더를 볼 수 없다).
        const SystemMonotonicClock& clock = SystemMonotonicClock::get();
        vector<uint8>               key;
        const MonotonicNanoseconds  captureStart = clock.now();
        for ( uint32 round = 0; round < kRounds; ++round )
        {
            SW_REQUIRE_TRUE( world.captureKey( key ) );
        }
        const Duration captureTime = clock.now() - captureStart;

        const MonotonicNanoseconds restoreStart = clock.now();
        for ( uint32 round = 0; round < kRounds; ++round )
        {
            SW_REQUIRE_TRUE( world.restoreKey( 0, key ) );
        }
        const Duration restoreTime = clock.now() - restoreStart;

        SW_LOG_INFO_ID( "IntentRewindTest.SceneKeyCost", "%# objects: key %# bytes, capture %# ms, restore %# ms (mean of %#)", objectCount, static_cast<uint64>( key.size() ),
                        ( captureTime / kRounds ).toKeyUnit( constant::time::kNanosecondsPerMillisecond ), ( restoreTime / kRounds ).toKeyUnit( constant::time::kNanosecondsPerMillisecond ), kRounds );
    }
}
