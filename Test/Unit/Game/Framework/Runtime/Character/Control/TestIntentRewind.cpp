// IntentRewindTest: 되감기 세션의 키 찍기 · 되돌리기 왕복, 키 바이트 수와 메모리 상한, 나눠 다시 돌기. 앞의 케이스는 상태가 정수 하나인 가짜 세계로 순서만 보고,
// 뒤의 케이스는 실제 장면(`ControlSceneRewindTarget` + 게임 인스턴스 스냅샷)으로 키 왕복과 기록 → 재생 해시를 본다(물리 씬은 Jolt · Box2D 둘 다). 키 찍기 · 복원 시간은 bench 케이스가 로그로만 남긴다(nogpu).
#include "pch.h"

#define SW_TEST_INTERNAL // 실제 장면 케이스가 엔진 서비스(물리 · 씬)를 직접 세운다

#include "Core/Base/ScopedRollback.h"
#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Time/Clock.h"

#include "Engine/Base/Module/ModuleRegistrationHostSubsystem.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/Subsystem/GameTimeScaleSubsystem.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Platform/Input/RawInputEvent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Physics/Component/RigidBody2DComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/PhysicsSettings.h"
#include "Engine/World/Physics/PhysicsSubsystem.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"
#include "Engine/World/Replay/ReplayFile.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Save/Local/MemoryLocalStoreBackend.h"
#include "Game/Framework/Runtime/Base/Save/LocalStoreSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Controller/ControlSceneRewindTarget.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntentHistory.h"
#include "Game/Framework/Runtime/Character/Control/Intent/IntentRewindSession.h"
#include "Game/Framework/Runtime/Character/Replay/ReplayPlayer.h"
#include "Game/Framework/Runtime/Character/Replay/ReplayRecorder.h"
#include "Game/Framework/Runtime/Character/Replay/ReplaySubsystem.h"
#include "Game/Framework/Runtime/Instance/GameInstance.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Platform/Input/InputSubsystemTestAccess.h"
#include "Unit/Engine/Platform/Input/InputTestUtil.h"
#include "Unit/Engine/World/Replay/ReplayFileTestAccess.h"
#include "Unit/Game/Framework/Runtime/Base/Save/Local/ImmediateLocalStore.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"
#include "Unit/Game/Framework/Runtime/Character/Control/RewindCounterKey.h"
#include "Unit/Game/Framework/Runtime/Instance/GameInstanceTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestIntentRewind )
using namespace sw;

namespace
{
    /** @struct IntentRewindSessionTestAccess @brief `IntentRewindSession` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct IntentRewindSessionTestAccess
    {
        static constexpr const utf8* kCaptureIfDue = "captureIfDue";
        static constexpr const utf8* kIsSeeking = "isSeeking";
        static constexpr const utf8* kGetRemainingTickCount = "getRemainingTickCount";

        static bool   captureIfDue( IntentRewindSession& self ) { return test::ReflectedMethod<bool()>::call( self, kCaptureIfDue ); }
        static bool   isSeeking( const IntentRewindSession& self ) { return test::ReflectedMethod<bool()>::call( self, kIsSeeking ); }
        static uint32 getRemainingTickCount( const IntentRewindSession& self ) { return test::ReflectedMethod<uint32()>::call( self, kGetRemainingTickCount ); }
    };

    /** @struct IntentRewindBufferTestAccess @brief `IntentRewindBuffer` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct IntentRewindBufferTestAccess
    {
        static constexpr const utf8* kListSnapshotField = "_listSnapshot";
        static constexpr const utf8* kByteCountField = "_byteCount";

        static size_t getCount( const IntentRewindBuffer& self ) { return test::ReflectedFieldRead::readReference<vector<IntentRewindBuffer::KeySnapshot>>( self, kListSnapshotField ).size(); }
        static size_t getByteCount( const IntentRewindBuffer& self ) { return test::ReflectedFieldRead::read<size_t>( self, kByteCountField ); }
    };

    /** @brief 상태가 64 비트 값 하나인 세계입니다. 키는 상태 · 틱을 앞에 적고 @p keyBytes 바이트까지 0 으로 채운다(바이트 수를 테스트가 정한다). */
    class CounterRewindWorld final : public sw::IIntentRewindTarget
    {
    public:
        explicit CounterRewindWorld( size_t keyBytes )
            : _keyBytes{ keyBytes }
        {
        }

        uint32 getTick() const override { return _tick; }
        bool   loadRecording( const sw::ReplayFile& ) override { return true; } // 이 세계는 틀 트랙이 없다
        bool   captureKey( sw::vector<uint8>& outBytes ) override
        {
            sw::test::RewindCounterKey::write( outBytes, _state, _tick, _keyBytes );
            ++_captureCount;
            return true;
        }
        bool restoreKey( uint32 keyTick, const sw::vector<uint8>& bytes ) override
        {
            if ( sw::test::RewindCounterKey::read( bytes, keyTick, _state ) == false )
                return false;
            _tick = keyTick;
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
            SW_EXPECT_TRUE( IntentRewindSessionTestAccess::captureIfDue( session ) );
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
            : GameInstance( sw::make_unique<sw::LocalStoreSubsystem>( sw::make_unique<sw::test::ImmediateLocalStore>( &database, sw::LocalSealContext{} ) ) )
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

    /** @brief 물리 리플레이 케이스 하나입니다. 재생은 워커 설정 둘로 한 번씩 돈다. */
    struct PhysicsReplayCase
    {
        const utf8* _pTestName;
        uint8       _b2D : 1;
        /// 3D 는 `_serialStepMaxActiveBodies`(0 이면 늘 잡 워커, 큰 값이면 늘 호출 스레드), 2D 는 `_workerCount2D`(1 이면 한 스레드)
        uint32 _arrReplayWorker[2];
    };
    constexpr PhysicsReplayCase kArrPhysicsReplayCase[] = {
        { "Jolt", SW_FALSE, { 0u, 1000000u }},
        {"Box2D",  SW_TRUE,       { 1u, 4u }}
    };

    /** @brief @p object 에 상자 셰이프 강체(@p b2D 면 2D)를 붙입니다. 2D 는 반 크기의 XY 만 쓴다. */
    bool addBoxBody( sw::GameObject& object, bool b2D, sw::PhysicsBodyType type, const sw::float3& position, const sw::float3& halfExtents )
    {
        if ( b2D )
        {
            sw::RigidBody2DComponent* const pBody = object.addComponent<sw::RigidBody2DComponent>();
            if ( pBody == nullptr )
                return false;
            sw::PhysicsShapeDesc2D box;
            box._type        = sw::PhysicsShapeType2D::Box;
            box._halfExtents = sw::float2{ halfExtents._x, halfExtents._y };
            pBody->setShape( box );
            pBody->setBodyType( type );
            pBody->setMass( 1.0f );
            pBody->setLocalPosition( position );
            return true;
        }
        sw::RigidBodyComponent* const pBody = object.addComponent<sw::RigidBodyComponent>();
        if ( pBody == nullptr )
            return false;
        sw::PhysicsShapeDesc3D box;
        box._type        = sw::PhysicsShapeType3D::Box;
        box._halfExtents = halfExtents;
        pBody->setShape( box );
        pBody->setBodyType( type );
        pBody->setMass( 1.0f );
        pBody->setLocalPosition( position );
        return true;
    }

    /** @brief 바닥 위에 층마다 비켜 쌓아 무너지는 상자 더미(4 열 × 6 층)를 짓습니다. 상자끼리 닿는 접촉이 많아 병렬 스텝의 풀이 차례가 결과에 드러난다. */
    bool createCratePile( sw::GameObjectManager& manager, bool b2D )
    {
        constexpr uint32      kColumnCount = 4;
        constexpr uint32      kLevelCount  = 6;
        sw::GameObject* const pFloor       = manager.createGameObject( sw::hashed_string( "Floor" ) );
        if ( pFloor == nullptr || addBoxBody( *pFloor, b2D, sw::PhysicsBodyType::Static, sw::float3{ 0.0f, -0.5f, 0.0f }, sw::float3{ 20.0f, 0.5f, 20.0f } ) == false )
            return false;
        for ( uint32 column = 0; column < kColumnCount; ++column )
        {
            for ( uint32 level = 0; level < kLevelCount; ++level )
            {
                sw::GameObject* const pCrate   = manager.createGameObject( sw::hashed_string( "Crate" ) );
                const sw::float3      position = sw::float3{ static_cast<float32>( column ) * 2.5f + static_cast<float32>( level ) * 0.3f, 0.5f + static_cast<float32>( level ), 0.0f };
                if ( pCrate == nullptr || addBoxBody( *pCrate, b2D, sw::PhysicsBodyType::Dynamic, position, sw::float3{ 0.5f, 0.5f, 0.5f } ) == false )
                    return false;
            }
        }
        return true;
    }

    /** @brief 캡슐 캐릭터 @p pName 을 발 자리 @p feet 에 둡니다(조종 없음 — 중력만 받는다). */
    bool addCharacter( sw::GameObjectManager& manager, const utf8* pName, const sw::float3& feet )
    {
        sw::GameObject* const                   pObject    = manager.createGameObject( sw::hashed_string( pName ) );
        sw::CharacterControllerComponent* const pCharacter = pObject != nullptr ? pObject->addComponent<sw::CharacterControllerComponent>() : nullptr;
        if ( pCharacter == nullptr )
            return false;
        pCharacter->setLocalPosition( feet );
        return true;
    }

    /** @brief 이름 @p pName 인 오브젝트의 캡슐 캐릭터입니다(키로 되돌리면 오브젝트가 다시 서므로 다시 찾는다). 없으면 nullptr 입니다. */
    sw::CharacterControllerComponent* findCharacter( sw::GameObjectManager& manager, const utf8* pName )
    {
        sw::GameObject* const pObject = manager.findGameObjectByName( sw::hashed_string( pName ) );
        return pObject != nullptr ? pObject->getComponent<sw::CharacterControllerComponent>() : nullptr;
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
    SW_EXPECT_EQUAL( size_t( 4 ), IntentRewindBufferTestAccess::getCount( session.getBuffer() ) );
    SW_EXPECT_EQUAL( 4 * kKeyBytes, IntentRewindBufferTestAccess::getByteCount( session.getBuffer() ) );
    SW_EXPECT_EQUAL( 4u, world.getCaptureCount() );

    SW_EXPECT_TRUE( IntentRewindSessionTestAccess::captureIfDue( session ) ); // 틱 35 는 차례가 아니다
    SW_EXPECT_EQUAL( 4u, world.getCaptureCount() );
    uint32 earliestTick = 99;
    SW_REQUIRE_TRUE( session.tryGetEarliestSeekableTick( earliestTick ) );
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
    SW_REQUIRE_EQUAL( size_t( 5 ), IntentRewindBufferTestAccess::getCount( session.getBuffer() ) );

    SW_REQUIRE_TRUE( session.beginSeek( 25 ) );
    SW_EXPECT_EQUAL( 1u, world.getRestoreCount() );
    SW_EXPECT_EQUAL( 20u, world.getTick() );
    SW_EXPECT_EQUAL( listState[20], world.getState() );
    SW_EXPECT_EQUAL( size_t( 3 ), IntentRewindBufferTestAccess::getCount( session.getBuffer() ) ); // 30 · 40 은 갈라질 미래라 버렸다
    SW_EXPECT_TRUE( IntentRewindSessionTestAccess::isSeeking( session ) );
    SW_EXPECT_EQUAL( 5u, IntentRewindSessionTestAccess::getRemainingTickCount( session ) );

    SW_EXPECT_EQUAL( 3u, session.stepSeek( 2 ) ); // 한 프레임에 두 틱만
    SW_EXPECT_EQUAL( 22u, world.getTick() );
    SW_EXPECT_EQUAL( 0u, session.stepSeek( 100 ) );
    SW_EXPECT_FALSE( IntentRewindSessionTestAccess::isSeeking( session ) );
    SW_EXPECT_EQUAL( 25u, world.getTick() );
    SW_EXPECT_EQUAL( listState[25], world.getState() );

    // 그 자리에서 이어 돌면 버린 키를 다시 찍고 처음 궤적의 끝과 같다. 틱 20 의 키는 이미 있어 다시 찍지 않았다.
    runHost( session, world, 25, nullptr );
    SW_EXPECT_EQUAL( listState[50], world.getState() );
    SW_EXPECT_EQUAL( size_t( 5 ), IntentRewindBufferTestAccess::getCount( session.getBuffer() ) );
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
    SW_EXPECT_FALSE( IntentRewindSessionTestAccess::isSeeking( session ) );
}

/** @brief [IntentRewindTest] 메모리 상한을 넘으면 가장 오래된 키부터 버리고, 버린 범위로는 되감지 못한다(세계는 그대로). 상한보다 큰 키 하나는 넣지 않는다 */
SW_TEST_CASE( IntentRewindTest, MemoryCapDropsTheOldestKeys )
{
    constexpr size_t    kKeyBytes = size_t{ 400 } * 1024; // 1 MiB 상한에 둘까지 든다
    CounterRewindWorld  world{ kKeyBytes };
    IntentRewindSession session;
    SW_REQUIRE_TRUE( session.initialize( makeConfig( 10, 1 ), &world ) );
    runHost( session, world, 35, nullptr ); // 0 · 10 · 20 · 30 을 찍고 0 · 10 을 버린다
    SW_EXPECT_EQUAL( size_t( 2 ), IntentRewindBufferTestAccess::getCount( session.getBuffer() ) );
    SW_EXPECT_EQUAL( 2 * kKeyBytes, IntentRewindBufferTestAccess::getByteCount( session.getBuffer() ) );
    uint32 earliestTick = 0;
    SW_REQUIRE_TRUE( session.tryGetEarliestSeekableTick( earliestTick ) );
    SW_EXPECT_EQUAL( 20u, earliestTick );

    SW_EXPECT_LOG( "IntentRewindSession.IntentRewindSessionNoKeyBefore" );
    SW_EXPECT_FALSE( session.beginSeek( 5 ) );
    SW_EXPECT_EQUAL( 35u, world.getTick() );
    SW_EXPECT_EQUAL( 0u, world.getRestoreCount() );
    SW_EXPECT_FALSE( IntentRewindSessionTestAccess::isSeeking( session ) );

    CounterRewindWorld  hugeWorld{ size_t{ 2 } * 1024 * 1024 };
    IntentRewindSession hugeSession;
    SW_REQUIRE_TRUE( hugeSession.initialize( makeConfig( 10, 1 ), &hugeWorld ) );
    SW_EXPECT_LOG( "IntentRewind.RewindKeyTickBytes" );
    SW_EXPECT_FALSE( IntentRewindSessionTestAccess::captureIfDue( hugeSession ) );
    SW_EXPECT_EQUAL( size_t( 0 ), IntentRewindBufferTestAccess::getCount( hugeSession.getBuffer() ) );
}

/** @brief [IntentRewindTest] 세계가 없거나 설정이 범위 밖이면 시작하지 않는다 */
SW_TEST_CASE( IntentRewindTest, RefusesToStartWithoutWorldOrRange )
{
    CounterRewindWorld  world{ 16 };
    IntentRewindSession session;
    SW_EXPECT_LOG( "IntentRewindSession.IntentRewindSessionRefusedStartNo" );
    SW_EXPECT_FALSE( session.initialize( makeConfig( 10, 64 ), nullptr ) );
    SW_EXPECT_LOG( "ConfigRange.SettingsRefused" );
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

    MemoryLocalStoreBackend  database;
    RewindTestGame           instance{ database };
    ControlSceneRewindTarget world{ GameInstanceTestAccess::getStateHost( instance ), *pManager, 1.0f / 60.0f };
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
    ControlSceneRewindTarget world{ GameInstanceTestAccess::getStateHost( instance ), *pManager, 1.0f / 60.0f };
    ControlSystem&           control = ControlSystem::getOrCreate( *pManager );
    expected<ReplayRecorder> started = ReplayRecorder::start( 1, world, kKeyInterval );
    SW_REQUIRE_TRUE( started.has_value() );
    ReplayRecorder& recorder = *started;
    SW_REQUIRE_TRUE( control.attachReplayRecorder( recorder ) );
    SW_EXPECT_TRUE( recorder.captureKeyIfDue( GameSeconds{ 0.0f } ) );
    pManager->update( GameSeconds{ 0.0f } );
    for ( uint32 tick = 0; tick < kTickCount; ++tick )
    {
        const float32 deltaSeconds = tick % 5 == 0 ? 1.0f / 30.0f : 1.0f / 60.0f;
        SW_EXPECT_TRUE( recorder.captureKeyIfDue( GameSeconds{ deltaSeconds } ) );
        pManager->update( GameSeconds{ deltaSeconds } );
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
    ReplaySubsystem         replay{ GameInstanceTestAccess::getStateHost( instance ), instance.getSubsystem<GameSceneSubsystem>() };
    SW_REQUIRE_TRUE( replay.startRecording( kKeyInterval ).has_value() );
    SW_EXPECT_FALSE( replay.startRecording( kKeyInterval ).has_value() );
    for ( uint32 tick = 0; tick < kTickCount; ++tick )
    {
        if ( tick == kSeedTick )
            replay.getWorldSeedSink().notifyDrawn( kSeed );
        replay.update( GameSeconds{ 1.0f / 60.0f } );
        pManager->update( GameSeconds{ 1.0f / 60.0f } );
    }
    const expected<ReplayFile> finished = replay.finishRecording();
    SW_REQUIRE_TRUE( finished.has_value() );
    SW_EXPECT_FALSE( replay.isRecording() );
    SW_EXPECT_FALSE( replay.finishRecording().has_value() );

    vector<uint8> bytes;
    ReplayFileTestAccess::write( *finished, bytes );
    ReplayFile file;
    SW_REQUIRE_TRUE( file.read( bytes.data(), bytes.size(), *buildID, "test" ) );
    uint32 seedChunkCount = 0;
    for ( const ReplayFile::Chunk& chunk : file.getChunks() )
    {
        if ( chunk._track == ReplayTrack::Seed )
        {
            SW_EXPECT_EQUAL( kSeedTick, chunk._tick );
            ++seedChunkCount;
        }
    }
    SW_EXPECT_EQUAL( 1u, seedChunkCount );

    ControlSceneRewindTarget world{ GameInstanceTestAccess::getStateHost( instance ), *pManager, 1.0f / 60.0f };
    ReplayPlayer             player;
    SW_REQUIRE_TRUE( player.open( file, &world, 16 ) );
    SW_EXPECT_EQUAL( kTickCount, player.getEndTick() );
    player.setTicksPerFrame( kTickCount );
    player.update();
    SW_EXPECT_FALSE( player.hasDiverged() );
    SW_EXPECT_TRUE( player.isFinished() );
}

/**
 * @brief [IntentRewindTest] 개발 구성은 다른 빌드가 기록한 파일을 경고하고 읽는다.
 * @details 결함: 빌드 id 가 링크마다 달라 x64 가 기록한 리플레이를 ARM64 서버가 거절했고, 두 빌드의 결정성을 견줄 길이 없었다. 배포가 넘기는 빌드 id 의 거절은 `TestReplayFile` 이 본다.
 */
SW_TEST_CASE( IntentRewindTest, ReplayFromAnotherBuildIsReadWithAWarning )
{
    const optional<uint64> buildID = ModuleRegistrationHostSubsystem::findThisBuildID();
    SW_REQUIRE_TRUE( buildID.has_value() );
    const AbsolutePath path = test::TestRunner::makeScratchPath( "anotherbuild.swreplay" );
    SW_REQUIRE_TRUE( ReplayFile{ *buildID }.writeFile( path ).has_value() );
    SW_EXPECT_TRUE( ReplaySubsystem::readFile( path ).has_value() );

    SW_REQUIRE_TRUE( ReplayFile{ *buildID + 1 }.writeFile( path ).has_value() );
    SW_EXPECT_LOG( "ReplaySubsystem.OtherBuild" );
    const expected<ReplayFile> other = ReplaySubsystem::readFile( path );
    SW_REQUIRE_TRUE( other.has_value() );
    SW_EXPECT_EQUAL( *buildID + 1, other->getBuildID() );
}

/**
 * @brief [IntentRewindTest] 기록 세션의 재생(`ReplayStartPlayback` · `replay.seek` 의 길)은 트는 동안 게임 시간 정지를 쥐고 프레임마다 기록 틱 하나를 돌며, 탐색한 틱에 선 뒤 끝까지 갈라지지 않고 끝에서 정지를 푼다.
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
    ReplaySubsystem         replay{ GameInstanceTestAccess::getStateHost( instance ), instance.getSubsystem<GameSceneSubsystem>() };
    SW_REQUIRE_TRUE( replay.startRecording( kKeyInterval ).has_value() );
    for ( uint32 tick = 0; tick < kTickCount; ++tick )
    {
        replay.update( GameSeconds{ 1.0f / 60.0f } );
        pManager->update( GameSeconds{ 1.0f / 60.0f } );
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
    replay.update( GameSeconds{ 1.0f / 60.0f } );
    pControl = ControlSystem::find( *pManager );
    SW_REQUIRE_NOT_NULL( pControl );
    SW_EXPECT_EQUAL( 1u, pControl->getTick() );

    SW_REQUIRE_TRUE( replay.seekPlayback( 6 ).has_value() );
    for ( uint32 frame = 0; frame < kTickCount && replay.isPlaying() && replay.findPlayer()->isSeeking(); ++frame )
    {
        replay.update( GameSeconds{ 1.0f / 60.0f } );
    }
    pControl = ControlSystem::find( *pManager );
    SW_REQUIRE_NOT_NULL( pControl );
    SW_EXPECT_EQUAL( 6u, pControl->getTick() );

    for ( uint32 frame = 0; frame < kTickCount && replay.isPlaying(); ++frame )
    {
        replay.update( GameSeconds{ 1.0f / 60.0f } );
    }
    SW_EXPECT_FALSE( replay.isPlaying() );
    SW_EXPECT_FALSE( timeScale.isPaused() );
    pControl = ControlSystem::find( *pManager );
    SW_REQUIRE_NOT_NULL( pControl );
    SW_EXPECT_EQUAL( kTickCount, pControl->getTick() );
}

/**
 * @brief [IntentRewindTest] 기록 세션이 트는 동안에는 틱 밖 호스트 프레임에도 폰 없이 액션을 읽는 쪽(`wasLiveActionTriggered`)이 실제 입력을 받지 못한다
 */
SW_TEST_CASE( IntentRewindTest, LiveActionIsNotReadWhileAReplayPlays )
{
    GameTimeScaleSubsystem timeScale;
    InputSubsystem         input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    const hashed_string action{ "OpenOrders" };
    input.getInputMap().editDef()->bind( action, Key::E, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );
    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    SW_REQUIRE_TRUE( scope.registerBorrowed( &timeScale ) );
    SW_REQUIRE_TRUE( scope.registerBorrowed( &input ) );
    const game::ScopedGameScope scoped{ scope };
    GameObjectManager* const    pManager = openRewindScene( sceneManager, 8 );
    SW_REQUIRE_NOT_NULL( pManager );

    MemoryLocalStoreBackend database;
    RewindTestGame          instance{ database };
    ReplaySubsystem         replay{ GameInstanceTestAccess::getStateHost( instance ), instance.getSubsystem<GameSceneSubsystem>() };
    SW_REQUIRE_TRUE( scope.registerBorrowed( &replay ) );
    SW_REQUIRE_TRUE( replay.startRecording( 4 ).has_value() );
    replay.update( GameSeconds{ 1.0f / 60.0f } );
    pManager->update( GameSeconds{ 1.0f / 60.0f } );
    expected<ReplayFile> finished = replay.finishRecording();
    SW_REQUIRE_TRUE( finished.has_value() );

    SW_REQUIRE_TRUE( input.postRawEvent( RawInputEvent::makeKeyDown( Key::E ) ) );
    input.beginFrame( RealSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_TRUE( ControlSystem::wasLiveActionTriggered( *pManager, action ) );
    SW_REQUIRE_TRUE( replay.startPlayback( *finished ).has_value() );
    SW_EXPECT_FALSE( ControlSystem::wasLiveActionTriggered( *pManager, action ) );
    replay.stopPlayback();
    SW_EXPECT_TRUE( ControlSystem::wasLiveActionTriggered( *pManager, action ) );

    input.endFrame();
    scope.unregisterBorrowed<ReplaySubsystem>(); // 컬렉션이 먼저 선언돼 객체보다 오래 산다
    InputSubsystemTestAccess::shutdown( input );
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
    ReplaySubsystem         replay{ GameInstanceTestAccess::getStateHost( instance ), instance.getSubsystem<GameSceneSubsystem>() };
    SW_EXPECT_FALSE( replay.startKillcam( Duration::fromSeconds( 0.05 ) ).has_value() ); // 기록 중이 아니다
    SW_REQUIRE_TRUE( replay.startRecording( kKeyInterval ).has_value() );
    for ( uint32 tick = 0; tick < kDeathTick; ++tick )
    {
        replay.update( GameSeconds{ 1.0f / 60.0f } );
        pManager->update( GameSeconds{ 1.0f / 60.0f } );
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
        replay.update( GameSeconds{ 0.0f } );
        pManager->update( GameSeconds{ 0.0f } );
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
        replay.update( GameSeconds{ 1.0f / 60.0f } );
        pManager->update( GameSeconds{ 1.0f / 60.0f } );
    }
    expected<ReplayFile> finished = replay.finishRecording();
    SW_REQUIRE_TRUE( finished.has_value() );
    uint32 restoreCount = 0;
    for ( const ReplayFile::Chunk& chunk : finished->getChunks() )
    {
        if ( chunk._track == ReplayTrack::Restore )
        {
            SW_EXPECT_EQUAL( kDeathTick, chunk._tick );
            ++restoreCount;
        }
    }
    SW_EXPECT_EQUAL( 1u, restoreCount );

    ControlSceneRewindTarget world{ GameInstanceTestAccess::getStateHost( instance ), *pManager, 1.0f / 60.0f };
    ReplayPlayer             player;
    SW_REQUIRE_TRUE( player.open( *finished, &world, 16 ) );
    SW_EXPECT_EQUAL( kDeathTick + kAfterTicks, player.getEndTick() );
    player.setTicksPerFrame( kDeathTick + kAfterTicks );
    player.update();
    SW_EXPECT_FALSE( player.hasDiverged() );
    SW_EXPECT_TRUE( player.isFinished() );
}

/**
 * @brief [IntentRewindTest] 무너지는 상자 더미를 300 틱 기록하고 재생기로 열면(씬을 비우고 첫 키로 되돌린다) 틱마다 상태 해시가 기록과 같다. 재생은 물리 워커 설정을 바꿔 두 번 돈다.
 * @details 물리 스텝을 나누는 스레드 수가 결과를 바꾸면 기록한 기계와 재생하는 기계의 코어 수만으로 갈린다. 시간은 고정 틱으로만 간다.
 *          키가 접촉 상태(웜스타트)를 싣는 백엔드는 가운데 키(틱 200)로 탐색해 접촉 중인 더미를 되돌린 뒤 끝까지 이어 돌아도 같다.
 *          Box2D 는 상태를 뜨는 API 가 없어 키에 접촉이 없다(`PhysicsDimension2D::kSupportsSimulationState`). 그런 키로 되돌리면 첫 스텝의 충격량이 달라 갈리므로 그 몫은 건너뛴다.
 */
SW_TEST_CASE_EACH( IntentRewindTest, PhysicsSceneReplaysWithTheSameHashes, kArrPhysicsReplayCase )
{
    constexpr uint32             kTickCount   = 300;
    constexpr uint32             kKeyInterval = 100;
    constexpr uint32             kSeekTick    = 250;
    constexpr float32            kFrame       = 1.0f / 60.0f;
    const bool                   b2D          = param._b2D != SW_FALSE;
    PhysicsSubsystem&            physics      = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>();
    const PhysicsSettings savedSettings = physics.getSettings(); // 엔진의 설정은 뒤 테스트와 함께 쓴다
    const ScopeExit restoreSettings{ [&physics, &savedSettings]() { (void)physics.setSettings( savedSettings ); } };
    SubsystemCollection          scope;
    SceneSubsystem&              sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const game::ScopedGameScope scoped{ scope };
    GameObjectManager* const    pManager = openRewindScene( sceneManager, 0 );
    SW_REQUIRE_NOT_NULL( pManager );
    SW_REQUIRE_TRUE( createCratePile( *pManager, b2D ) );
    if ( pManager->hasBegunPlay() == false )
        pManager->beginPlay();

    MemoryLocalStoreBackend  database;
    RewindTestGame           instance{ database };
    ControlSceneRewindTarget world{ GameInstanceTestAccess::getStateHost( instance ), *pManager, kFrame };
    ControlSystem&           control   = ControlSystem::getOrCreate( *pManager );
    const uint64             startHash = ControlSystem::computeStateHash( *pManager );
    expected<ReplayRecorder> started   = ReplayRecorder::start( 1, world, kKeyInterval );
    SW_REQUIRE_TRUE( started.has_value() );
    ReplayRecorder& recorder = *started;
    SW_REQUIRE_TRUE( control.attachReplayRecorder( recorder ) );
    // 기록도 재생과 같은 길(`ControlSceneRewindTarget::stepTick` → 활성 씬 `update`)로 돈다.
    for ( uint32 tick = 0; tick < kTickCount; ++tick )
    {
        SW_EXPECT_TRUE( recorder.captureKeyIfDue( GameSeconds{ kFrame } ) );
        world.stepTick();
    }
    control.detachReplayRecorder();
    SW_REQUIRE_EQUAL( kTickCount, world.getTick() );
    SW_EXPECT_TRUE( ControlSystem::computeStateHash( *pManager ) != startHash ); // 더미가 움직였다. 해시가 늘 같으면 맞대는 의미가 없다

    const bool bKeyCarriesContacts = b2D ? IPhysicsScene2D::supportsSimulationState() : IPhysicsScene3D::supportsSimulationState();
    for ( const uint32 workerSetting : param._arrReplayWorker )
    {
        // 키 복원이 물리 씬을 비우고 새로 지으므로 바꾼 설정이 재생 씬에 든다.
        PhysicsSettings settings = savedSettings;
        if ( b2D )
            settings._workerCount2D = workerSetting;
        else
            settings._serialStepMaxActiveBodies = workerSetting;
        SW_REQUIRE_TRUE( physics.setSettings( settings ) );

        ReplayPlayer player;
        SW_REQUIRE_TRUE( player.open( recorder.getFile(), &world, kTickCount ) );
        SW_EXPECT_EQUAL( 0u, world.getTick() );
        player.setTicksPerFrame( kTickCount );
        player.update();
        SW_EXPECT_FALSE( player.hasDiverged() );
        SW_EXPECT_TRUE( player.isFinished() );
        if ( bKeyCarriesContacts == false )
            continue;

        SW_REQUIRE_TRUE( player.seek( kSeekTick ) );
        SW_EXPECT_EQUAL( 2 * kKeyInterval, world.getTick() );
        player.update(); // 탐색 상한이 기록 길이라 한 프레임에 목표에 닿는다
        SW_EXPECT_EQUAL( kSeekTick, world.getTick() );
        player.update();
        SW_EXPECT_FALSE( player.hasDiverged() );
        SW_EXPECT_TRUE( player.isFinished() );
    }
    pManager->endPlay();
}

/**
 * @brief [IntentRewindTest] 프레임이 물리 고정 스텝보다 짧아(240 Hz) 스텝이 없는 프레임이 끼는 기록을, 움직이는 강체 · 캐릭터가 든 가운데 키로 되돌려도 끝까지 틱마다 해시가 기록과 같다.
 * @details 결함: 트랜스폼에는 두 스텝 사이를 그린 자세만 있는데, 되돌린 강체 · 캐릭터가 보간의 두 끝(앞 · 마지막 스텝 자세)을 그 값에서 다시 잡았다. 스텝이 둘 이상인 프레임은
 *          스텝이 두 끝을 새로 쓰지만, 스텝이 없는 프레임은 프레임 끝이 잘못 잡은 두 끝으로 자세를 써 기록과 갈렸다(60 fps 를 넘는 플레이의 `Replay.Diverged`, 키 다음 틱).
 *          캐릭터의 마지막 걸음 속도(상태 해시가 읽는다)도 첫 스텝까지 0 이었다. 되돌리는 키(틱 49)는 240 Hz 프레임 49 번 = 스텝 12 번 + 1/4 스텝이라 그 뒤 두 프레임에 스텝이 없다.
 */
SW_TEST_CASE( IntentRewindTest, PhysicsReplaysFromAKeyBetweenFixedSteps )
{
    constexpr uint32    kTickCount   = 160;
    constexpr uint32    kKeyInterval = 49;
    constexpr uint32    kSeekTick    = 60;
    constexpr float32   kFrame       = 1.0f / 240.0f;
    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const game::ScopedGameScope scoped{ scope };
    GameObjectManager* const    pManager = openRewindScene( sceneManager, 0 );
    SW_REQUIRE_NOT_NULL( pManager );
    // 닿아 있는 더미에 더해, 기록 내내 떨어지는 상자 · 캐릭터(자세가 스텝마다 바뀐다)와 바닥에 선 캐릭터(같은 두 자세의 보간도 알파에 따라 반올림이 갈린다)를 둔다.
    SW_REQUIRE_TRUE( createCratePile( *pManager, false ) );
    GameObject* const pDropped = pManager->createGameObject( hashed_string( "Dropped" ) );
    SW_REQUIRE_NOT_NULL( pDropped );
    SW_REQUIRE_TRUE( addBoxBody( *pDropped, false, PhysicsBodyType::Dynamic, float3{ -12.0f, 9.0f, 0.0f }, float3{ 0.5f, 0.5f, 0.5f } ) );
    SW_REQUIRE_TRUE( addCharacter( *pManager, "Faller", float3{ -9.0f, 12.0f, -3.0f } ) );
    SW_REQUIRE_TRUE( addCharacter( *pManager, "Stander", float3{ -6.3f, 0.0f, 3.7f } ) );
    if ( pManager->hasBegunPlay() == false )
        pManager->beginPlay();

    MemoryLocalStoreBackend      database;
    RewindTestGame               instance{ database };
    ControlSceneRewindTarget     world{ GameInstanceTestAccess::getStateHost( instance ), *pManager, kFrame };
    ControlSystem&               control      = ControlSystem::getOrCreate( *pManager );
    const ScenePhysicsSubsystem& physicsScene = pManager->getSubsystem<ScenePhysicsSubsystem>();
    expected<ReplayRecorder>     started      = ReplayRecorder::start( 1, world, kKeyInterval );
    SW_REQUIRE_TRUE( started.has_value() );
    ReplayRecorder& recorder = *started;
    SW_REQUIRE_TRUE( control.attachReplayRecorder( recorder ) );
    uint64 stepsAtKey      = 0;
    uint64 stepsAfterFrame = 0;
    for ( uint32 tick = 0; tick < kTickCount; ++tick )
    {
        SW_EXPECT_TRUE( recorder.captureKeyIfDue( GameSeconds{ kFrame } ) );
        if ( tick == kKeyInterval )
            stepsAtKey = physicsScene.getStepClock().getStepCount();
        world.stepTick();
        if ( tick == kKeyInterval )
            stepsAfterFrame = physicsScene.getStepClock().getStepCount();
    }
    control.detachReplayRecorder();
    SW_REQUIRE_EQUAL( kTickCount, world.getTick() );
    // 전제: 되돌릴 키 앞에 스텝이 돌았고(자세가 움직였다) 키 다음 프레임에는 스텝이 없다. 고정 스텝 설정이 바뀌어 어긋나면 이 케이스는 결함 자리를 보지 못한다.
    SW_REQUIRE_TRUE( stepsAtKey > 0 );
    SW_REQUIRE_EQUAL( stepsAtKey, stepsAfterFrame );

    ReplayPlayer player;
    SW_REQUIRE_TRUE( player.open( recorder.getFile(), &world, kTickCount ) );
    player.setTicksPerFrame( kTickCount );
    player.update();
    SW_EXPECT_FALSE( player.hasDiverged() );
    SW_EXPECT_TRUE( player.isFinished() );

    SW_REQUIRE_TRUE( player.seek( kSeekTick ) );
    SW_EXPECT_EQUAL( kKeyInterval, world.getTick() );
    player.update(); // 탐색 상한이 기록 길이라 한 프레임에 목표에 닿는다
    SW_EXPECT_EQUAL( kSeekTick, world.getTick() );
    player.update();
    SW_EXPECT_FALSE( player.hasDiverged() );
    SW_EXPECT_TRUE( player.isFinished() );
    pManager->endPlay();
}

/**
 * @brief [IntentRewindTest] 결함: 캐릭터 입력 칸이 키에 없어, 아직 어느 스텝도 꺼내지 않은 요청(점프 · 루트 모션 · 이동 속도)이 되돌리면 사라졌다 — 같은 키에서 다시 돌면 틱마다 해시가 같다
 * @details 입력 칸은 컴포넌트와 함께 새로 선다. 스텝이 없는 프레임이 끼면(높은 프레임률) 그 프레임들의 요청이 모두 키를 넘는다. 여기서는 키 직전에 요청을 걸어 같은 상태를 만든다.
 */
SW_TEST_CASE( IntentRewindTest, PendingCharacterInputSurvivesAKeyRestore )
{
    constexpr uint32    kIdleTicks = 30;
    constexpr uint32    kAfterTicks  = 20;
    constexpr float32   kFrame       = 1.0f / 60.0f;
    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const game::ScopedGameScope scoped{ scope };
    GameObjectManager* const    pManager = openRewindScene( sceneManager, 0 );
    SW_REQUIRE_NOT_NULL( pManager );
    GameObject* const pFloor = pManager->createGameObject( hashed_string( "Floor" ) );
    SW_REQUIRE_NOT_NULL( pFloor );
    SW_REQUIRE_TRUE( addBoxBody( *pFloor, false, PhysicsBodyType::Static, float3{ 0.0f, -0.5f, 0.0f }, float3{ 20.0f, 0.5f, 20.0f } ) );
    SW_REQUIRE_TRUE( addCharacter( *pManager, "Walker", float3{ 1.3f, 0.0f, -2.1f } ) );
    if ( pManager->hasBegunPlay() == false )
        pManager->beginPlay();

    MemoryLocalStoreBackend  database;
    RewindTestGame           instance{ database };
    ControlSceneRewindTarget world{ GameInstanceTestAccess::getStateHost( instance ), *pManager, kFrame };
    for ( uint32 tick = 0; tick < kIdleTicks; ++tick )
    {
        world.stepTick();
    }
    CharacterControllerComponent* const pWalker = findCharacter( *pManager, "Walker" );
    SW_REQUIRE_NOT_NULL( pWalker );
    SW_REQUIRE_TRUE( pWalker->isGrounded() );
    const float3 start = pWalker->getSimulatedPosition();
    pWalker->setMoveVelocity( float3{ 1.5f, 0.0f, 0.0f } );
    pWalker->jump( 4.0f );
    pWalker->addRootMotionDisplacement( float3{ 0.0f, 0.0f, 0.2f } );

    vector<uint8> key;
    const uint32  keyTick = world.getTick();
    SW_REQUIRE_TRUE( world.captureKey( key ) );
    vector<uint64> listRecorded;
    for ( uint32 tick = 0; tick < kAfterTicks; ++tick )
    {
        world.stepTick();
        listRecorded.push_back( ControlSystem::computeStateHash( *pManager ) );
    }
    // 요청이 실제로 들었다(뛰었고 걸었다). 아니면 맞대는 의미가 없다.
    SW_REQUIRE_TRUE( pWalker->getSimulatedPosition()._x > start._x + 0.2f );
    SW_REQUIRE_TRUE( pWalker->getSimulatedPosition()._y > start._y + 0.2f );

    SW_REQUIRE_TRUE( world.restoreKey( keyTick, key ) );
    for ( uint32 tick = 0; tick < kAfterTicks; ++tick )
    {
        world.stepTick();
        SW_EXPECT_EQUAL( listRecorded[tick], ControlSystem::computeStateHash( *pManager ) );
    }
    pManager->endPlay();
}

/**
 * @brief [IntentRewindTest] 결함: 키로 되돌린 캐릭터가 줄인 캡슐 키 · 지난 물리 프레임의 필드 · 트랜스폼에 얹은 중력 좌표를 잃었다 — 되돌린 뒤에도 같은 키 · 필드 · 기울기다
 * @details 줄인 키 요청은 바뀔 때만 다시 온다(`SinkOffsetComponent`). 필드는 이동기가 다음 물리 프레임 앞에 읽는다. 얹은 중력 좌표를 잃으면 트랜스폼 회전에서 벗기지 못해
 *          프레임 끝에 두 번 얹힌다(위가 +X 인 필드에서 몸의 위가 -Y 로 넘어갔다). 회전은 행렬을 풀어 다시 읽으므로 비트가 아니라 방향으로 견준다.
 */
SW_TEST_CASE( IntentRewindTest, CharacterKeyRestoreKeepsHeightFieldAndGravityFrame )
{
    constexpr uint32    kTurnTicks       = 40;
    constexpr float32   kFrame           = 1.0f / 60.0f;
    constexpr float32   kHeightReduction = 0.3f;
    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const game::ScopedGameScope scoped{ scope };
    GameObjectManager* const    pManager = openRewindScene( sceneManager, 0 );
    SW_REQUIRE_NOT_NULL( pManager );
    SW_REQUIRE_TRUE( addCharacter( *pManager, "Tilted", float3{ 0.0f, 30.0f, 0.0f } ) );
    if ( pManager->hasBegunPlay() == false )
        pManager->beginPlay();

    MemoryLocalStoreBackend  database;
    RewindTestGame           instance{ database };
    ControlSceneRewindTarget world{ GameInstanceTestAccess::getStateHost( instance ), *pManager, kFrame };
    PhysicsFieldSample       field;
    field._gravityUp    = float3{ 1.0f, 0.0f, 0.0f };
    field._fluidDensity = 1.0f;
    field._immersion    = 0.7f;
    CharacterControllerComponent* const pTilted = findCharacter( *pManager, "Tilted" );
    SW_REQUIRE_NOT_NULL( pTilted );
    const float32 fullHeight = pTilted->getScaledCapsuleHeight();
    pTilted->setHeightOffset( CharacterHeightSource::Sink, -2.0f * kHeightReduction ); // 늪과 굽을 함께 — 까닭마다 되돌아와야 합이 맞는다
    pTilted->setHeightOffset( CharacterHeightSource::FootLift, kHeightReduction );
    for ( uint32 tick = 0; tick < kTurnTicks; ++tick )
    {
        pTilted->applyPhysicsField( field );
        world.stepTick();
    }
    float3     position{};
    quaternion rotation{};
    float3     scale{};
    SW_REQUIRE_TRUE( PhysicsComponent::readWorldPose( *pTilted, position, rotation, scale ) );
    const float3 upBefore = float3::transform( float3{ 0.0f, 1.0f, 0.0f }, rotation );
    SW_REQUIRE_TRUE( upBefore._x > 0.9f ); // 몸이 필드의 위(+X)로 다 돌았다
    SW_EXPECT_NEAR( fullHeight - kHeightReduction, pTilted->getScaledCapsuleHeight(), 1.0e-4f );

    vector<uint8> key;
    const uint32  keyTick = world.getTick();
    SW_REQUIRE_TRUE( world.captureKey( key ) );
    SW_REQUIRE_TRUE( world.restoreKey( keyTick, key ) );
    CharacterControllerComponent* const pRestored = findCharacter( *pManager, "Tilted" );
    SW_REQUIRE_NOT_NULL( pRestored );
    SW_EXPECT_NEAR( field._immersion, pRestored->getPhysicsField()._immersion, 1.0e-6f ); // 첫 물리 프레임 앞에도 지난 프레임의 필드다
    pRestored->applyPhysicsField( field );
    world.stepTick();
    SW_EXPECT_NEAR( fullHeight - kHeightReduction, pRestored->getScaledCapsuleHeight(), 1.0e-4f );
    pRestored->setHeightOffset( CharacterHeightSource::Sink, 0.0f );
    pRestored->applyPhysicsField( field ); // 필드는 물리 프레임마다 건다 — 빠뜨린 프레임은 몸이 월드의 위로 돌아가기 시작한다
    world.stepTick();
    SW_EXPECT_NEAR( fullHeight + kHeightReduction, pRestored->getScaledCapsuleHeight(), 1.0e-4f );
    SW_REQUIRE_TRUE( PhysicsComponent::readWorldPose( *pRestored, position, rotation, scale ) );
    const float3 upAfter = float3::transform( float3{ 0.0f, 1.0f, 0.0f }, rotation );
    SW_EXPECT_NEAR( upBefore._x, upAfter._x, 0.05f );
    SW_EXPECT_NEAR( upBefore._y, upAfter._y, 0.05f );
    pManager->endPlay();
}

/**
 * @brief [IntentRewindTest] 실제 장면 키 하나의 바이트 수와 찍기 · 복원 시간(ms)입니다. 오브젝트 수마다 로그로만 남긴다.
 * @details 재는 법: Release `App --test --test-run-disabled --test-filter=IntentRewindTest.SceneKeyCost` 5 번, 줄마다 중앙값. 판정은 두지 않는다(리플레이 측정).
 */
SW_TEST_CASE( IntentRewindTest, SceneKeyCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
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

        MemoryLocalStoreBackend  database;
        RewindTestGame           instance{ database };
        ControlSceneRewindTarget world{ GameInstanceTestAccess::getStateHost( instance ), *pManager, 1.0f / 60.0f };
        ControlSystem::getOrCreate( *pManager ).setTick( 0 );

        // 측정은 실제 경과라 실제 시계를 이름으로 고른다(게임 층은 OS 시계 헤더를 볼 수 없다).
        vector<uint8>               key;
        const MonotonicNanoseconds  captureStart = ClockReference::realTime().now();
        for ( uint32 round = 0; round < kRounds; ++round )
        {
            SW_REQUIRE_TRUE( world.captureKey( key ) );
        }
        const Duration captureTime = ClockReference::realTime().now() - captureStart;

        const MonotonicNanoseconds restoreStart = ClockReference::realTime().now();
        for ( uint32 round = 0; round < kRounds; ++round )
        {
            SW_REQUIRE_TRUE( world.restoreKey( 0, key ) );
        }
        const Duration restoreTime = ClockReference::realTime().now() - restoreStart;

        SW_LOG_INFO_ID( "IntentRewindTest.SceneKeyCost", "%# objects: key %# bytes, capture %# ms, restore %# ms (mean of %#)", objectCount, static_cast<uint64>( key.size() ),
                        ( captureTime / kRounds ).toKeyUnit( constant::time::kNanosecondsPerMillisecond ), ( restoreTime / kRounds ).toKeyUnit( constant::time::kNanosecondsPerMillisecond ), kRounds );
    }
}

SW_TEST_FILE_END()
