/**
 * @file TestSceneAudioRelease.cpp
 * @brief 씬 오디오가 프로세스에 하나인 오디오 엔진에 걸어 둔 것이 씬과 함께 내려가는가 · 월드 원점 이동이 엔진이 든 자리에 닿는가 · 워커에 넘긴 에미터 계산의 합류와
 *        파괴 · 종료 길입니다(오프라인 엔진).
 */
#include "pch.h"

#include "Core/Container/string.h"
#include "Core/Math/Math.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Audio/AudioMixerDef.h"
#include "Engine/Audio/AudioSnapshotMixer.h"
#include "Engine/Audio/Component/AudioEmitterComponent.h"
#include "Engine/Audio/Component/AudioListenerComponent.h"
#include "Engine/Audio/Component/AudioReverbZoneComponent.h"
#include "Engine/Audio/Scene/SceneAudioSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/ScenePreviewPolicy.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Audio/OfflineAudioEngine.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestSceneAudioRelease )

using namespace sw;

namespace
{
    /** @brief 오디오 엔진의 칸을 `PROPERTY( Transient )` 개발 구성 칸으로 읽습니다. */
    struct AudioEngineTestAccess
    {
        static constexpr const utf8* kEmitterMapField    = "_mapEmitter";
        static constexpr const utf8* kListenerField      = "_arrListener";
        static constexpr const utf8* kSnapshotMixerField = "_snapshotMixer";

        static float3 getEmitterPosition( const AudioEngine& audioEngine, AudioEmitterID emitterID )
        {
            const auto& mapEmitter = test::ReflectedFieldRead::readReference<unordered_map<AudioEmitterID, AudioEngine::EmitterRecord>>( audioEngine, kEmitterMapField );
            const auto  it         = mapEmitter.find( emitterID );
            return it != mapEmitter.end() ? it->second._state._position : float3{};
        }
        static float3 getListenerPosition( const AudioEngine& audioEngine, uint32 listenerIndex )
        {
            return test::ReflectedFieldRead::readReference<array<AudioListenerState, AudioEngine::kMaxListenerCount>>( audioEngine, kListenerField )[listenerIndex]._position;
        }
        static float32 getSnapshotIntensity( const AudioEngine& audioEngine, const hashed_string& snapshot )
        {
            return test::ReflectedFieldRead::readReference<AudioSnapshotMixer>( audioEngine, kSnapshotMixerField ).getSnapshotIntensity( snapshot );
        }
    };
} // namespace

/**
 * @brief [SceneAudioReleaseTest] 리버브 존 안에서 씬이 비면 그 스냅샷의 세기가 0 으로 내려간다 — 다음 씬에 동굴 리버브가 남지 않는다
 * @details 변이: `SceneAudioSubsystem::onSceneCleared` 가 걸어 둔 스냅샷을 내리지 않으면 마지막 단언이 진다.
 */
SW_TEST_CASE( SceneAudioReleaseTest, ReverbSnapshotLeavesWithTheScene )
{
    test::OfflineAudioEngine offline;
    const hashed_string      snapshot{ "TestCave" };
    AudioMixerDef            mixer = sw::test::OfflineAudioEngine::makeDefaultMixer();
    AudioSnapshotDef         cave{};
    cave._name = snapshot;
    mixer._listSnapshot.push_back( cave );
    SW_REQUIRE_TRUE( offline.getEngine().loadMixer( mixer ) );
    offline.renderBlocks( 1 );

    GameObjectManager    manager;
    SceneAudioSubsystem& sceneAudio = manager.getSubsystem<SceneAudioSubsystem>();
    sceneAudio.setAudioEngine( &offline.getEngine() );
    GameObject* const pObject = manager.createGameObject( hashed_string( "Cave" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    AudioReverbZoneComponent* const pZone = pObject->addComponent<AudioReverbZoneComponent>();
    SW_REQUIRE_NOT_NULL( pZone );
    SW_REQUIRE_NOT_NULL( pObject->addComponent<AudioListenerComponent>() );
    pZone->setSnapshot( snapshot );
    manager.mergePendingAdds();
    manager.beginPlay();
    manager.flushSceneTransforms(); // `update` 를 직접 부르면 프레임의 펼치기가 없다

    sceneAudio.update( 0.016f, nullptr, nullptr );
    sceneAudio.completeFrameJob();
    offline.renderBlocks( 1 );
    SW_REQUIRE_TRUE( AudioEngineTestAccess::getSnapshotIntensity( offline.getEngine(), snapshot ) > 0.0f );

    sceneAudio.onSceneCleared();
    offline.renderBlocks( 1 );
    SW_EXPECT_EQUAL( 0.0f, AudioEngineTestAccess::getSnapshotIntensity( offline.getEngine(), snapshot ) );
    sceneAudio.setAudioEngine( nullptr );
}

/**
 * @brief [SceneAudioReleaseTest] 월드 원점이 옮겨지면 엔진이 든 자리(리스너 · 씬이 다시 넣지 않는 한 번짜리 에미터)도 같은 만큼 옮겨진다
 * @details 변이: `onWorldOriginShifted` 가 엔진에 알리지 않으면 둘 다 옛 자리라 진다.
 */
SW_TEST_CASE( SceneAudioReleaseTest, OriginShiftMovesPositionsHeldByTheEngine )
{
    test::OfflineAudioEngine offline;
    GameObjectManager        manager;
    SceneAudioSubsystem&     sceneAudio = manager.getSubsystem<SceneAudioSubsystem>();
    sceneAudio.setAudioEngine( &offline.getEngine() );
    constexpr AudioEmitterID kEmitter{ 7 };
    offline.getEngine().setEmitter( kEmitter, float3{ 1.0f, 2.0f, 3.0f }, float3{} );
    AudioListenerState listener{};
    listener._bActive = SW_TRUE;
    offline.getEngine().setListener( 0, listener );

    sceneAudio.onWorldOriginShifted( float3{ -1000.0f, 0.0f, 500.0f } );
    offline.renderBlocks( 1 );
    SW_EXPECT_TRUE( ( AudioEngineTestAccess::getEmitterPosition( offline.getEngine(), kEmitter ) == float3{ -999.0f, 2.0f, 503.0f } ) );
    SW_EXPECT_TRUE( ( AudioEngineTestAccess::getListenerPosition( offline.getEngine(), 0 ) == float3{ -1000.0f, 0.0f, 500.0f } ) );
    sceneAudio.setAudioEngine( nullptr );
}

/**
 * @brief [SceneAudioFrameJobTest] 프레임 일을 띄우는 서비스는 같은 단계(`FlushEnd`)의 다른 서비스보다 먼저 돈다 — 띄운 일이 뒤 서비스의 직렬 일과 겹친다
 * @details 변이: `GameObjectManager` 가 의존을 더하지 않으면 이름순이라 `FractureLeafShapeTableSubsystem` 이 앞에 선다.
 */
SW_TEST_CASE( SceneAudioFrameJobTest, JobServicesRunBeforePlainServicesOfTheStep )
{
    const GameObjectManager    manager;
    const SubsystemCollection& scope = manager.getSceneScope();
    const vector<uint32>&      order = scope.getInitializeOrder();
    size_t                     lastJobAt{ 0 };
    size_t                     firstPlainAt{ order.size() };
    uint32                     jobCount{ 0 };
    for ( size_t position = 0; position < order.size(); ++position )
    {
        const string_view name{ scope.getSubsystem( order[position] ).getSubsystemName() };
        const bool        bJob   = name == "SceneAudioSubsystem" || name == "MeshLODSubsystem" || name == "TextureStreamingSubsystem";
        const bool        bPlain = name == "FractureLeafShapeTableSubsystem" || name == "NetObjectTableSubsystem" || name == "SurfaceDeformSubsystem";
        if ( bJob )
        {
            lastJobAt = position;
            ++jobCount;
        }
        if ( bPlain && position < firstPlainAt )
            firstPlainAt = position;
    }
    SW_REQUIRE_EQUAL( 3u, jobCount );
    SW_REQUIRE_TRUE( firstPlainAt < order.size() );
    SW_EXPECT_TRUE( lastJobAt < firstPlainAt );
}

/**
 * @brief [SceneAudioFrameJobTest] 에미터 자리는 `update` 가 아니라 합류(`completeFrameJob`)에서 엔진에 들고, 프레임 진행 한 번이면 그 프레임의 자리가 든다
 * @details 변이: 등록 줄의 마치는 단계가 없으면 `manager.update` 뒤 단언이, `update` 가 그 자리에서 넣으면 첫 단언이 진다.
 */
SW_TEST_CASE( SceneAudioFrameJobTest, EmitterReachesTheEngineAtTheJoinInTheSameFrame )
{
    test::OfflineAudioEngine offline;
    GameObjectManager        manager;
    SceneAudioSubsystem&     sceneAudio = manager.getSubsystem<SceneAudioSubsystem>();
    sceneAudio.setAudioEngine( &offline.getEngine() );
    GameObject* const pObject = manager.createGameObject( hashed_string( "Emitter" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    AudioEmitterComponent* const pEmitter = pObject->addComponent<AudioEmitterComponent>();
    SW_REQUIRE_NOT_NULL( pEmitter );
    pEmitter->setWorldPosition( float3{ 1.0f, 2.0f, 3.0f } );
    manager.mergePendingAdds();
    manager.beginPlay();
    manager.flushSceneTransforms();

    sceneAudio.update( 0.016f, nullptr, nullptr );
    offline.renderBlocks( 1 );
    SW_EXPECT_TRUE( ( AudioEngineTestAccess::getEmitterPosition( offline.getEngine(), pEmitter->getEmitterID() ) == float3{} ) );
    sceneAudio.completeFrameJob();
    offline.renderBlocks( 1 );
    SW_EXPECT_TRUE( ( AudioEngineTestAccess::getEmitterPosition( offline.getEngine(), pEmitter->getEmitterID() ) == float3{ 1.0f, 2.0f, 3.0f } ) );

    pEmitter->setWorldPosition( float3{ 4.0f, 5.0f, 6.0f } );
    manager.update( GameSeconds{ 0.016f } );
    offline.renderBlocks( 1 );
    SW_EXPECT_TRUE( ( AudioEngineTestAccess::getEmitterPosition( offline.getEngine(), pEmitter->getEmitterID() ) == float3{ 4.0f, 5.0f, 6.0f } ) );
    sceneAudio.setAudioEngine( nullptr );
}

/**
 * @brief [SceneAudioFrameJobTest] 합류 전에 에미터가 바로 파괴돼도 합류는 지운 에미터를 읽지도 되살리지도 않고 남은 에미터만 넣는다
 * @details 변이: `releaseEmitter` 가 사본의 칸을 비우지 않으면 해제한 컴포넌트를 읽거나 지운 에미터의 기록이 다시 생긴다.
 */
SW_TEST_CASE( SceneAudioFrameJobTest, EmitterRemovedBeforeTheJoinStaysRemoved )
{
    test::OfflineAudioEngine offline;
    GameObjectManager        manager;
    SceneAudioSubsystem&     sceneAudio = manager.getSubsystem<SceneAudioSubsystem>();
    sceneAudio.setAudioEngine( &offline.getEngine() );
    GameObject* const pFirst  = manager.createGameObject( hashed_string( "First" ) );
    GameObject* const pSecond = manager.createGameObject( hashed_string( "Second" ) );
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_REQUIRE_NOT_NULL( pSecond );
    AudioEmitterComponent* const pRemoved = pFirst->addComponent<AudioEmitterComponent>();
    AudioEmitterComponent* const pKept    = pSecond->addComponent<AudioEmitterComponent>();
    SW_REQUIRE_NOT_NULL( pRemoved );
    SW_REQUIRE_NOT_NULL( pKept );
    pRemoved->setWorldPosition( float3{ 1.0f, 0.0f, 0.0f } );
    pKept->setWorldPosition( float3{ 2.0f, 0.0f, 0.0f } );
    manager.mergePendingAdds();
    manager.beginPlay();
    const AudioEmitterID removedID = pRemoved->getEmitterID();
    manager.flushSceneTransforms();

    sceneAudio.update( 0.016f, nullptr, nullptr );
    SW_REQUIRE_TRUE( pFirst->removeComponent( pRemoved ) );
    sceneAudio.completeFrameJob();
    offline.renderBlocks( 1 );
    SW_EXPECT_TRUE( ( AudioEngineTestAccess::getEmitterPosition( offline.getEngine(), removedID ) == float3{} ) );
    SW_EXPECT_TRUE( ( AudioEngineTestAccess::getEmitterPosition( offline.getEngine(), pKept->getEmitterID() ) == float3{ 2.0f, 0.0f, 0.0f } ) );
    sceneAudio.setAudioEngine( nullptr );
}

/**
 * @brief [SceneAudioFrameJobTest] 합류하지 않은 채 씬을 비우거나 매니저를 내려도 넘긴 일을 기다리고 버린다
 * @details 씬 비우기는 저장소(에미터 해제)가 `onSceneCleared` 보다 먼저다. 변이: 버린 프레임을 합류가 다시 넣으면 첫 단언이 진다.
 */
SW_TEST_CASE( SceneAudioFrameJobTest, ClearAndShutdownDropThePendingFrame )
{
    test::OfflineAudioEngine offline;
    {
        GameObjectManager    manager;
        SceneAudioSubsystem& sceneAudio = manager.getSubsystem<SceneAudioSubsystem>();
        sceneAudio.setAudioEngine( &offline.getEngine() );
        GameObject* pObject = manager.createGameObject( hashed_string( "Emitter" ) );
        SW_REQUIRE_NOT_NULL( pObject );
        AudioEmitterComponent* pEmitter = pObject->addComponent<AudioEmitterComponent>();
        SW_REQUIRE_NOT_NULL( pEmitter );
        pEmitter->setWorldPosition( float3{ 1.0f, 0.0f, 0.0f } );
        manager.mergePendingAdds();
        manager.beginPlay();
        const AudioEmitterID clearedID = pEmitter->getEmitterID();
        manager.flushSceneTransforms();

        sceneAudio.update( 0.016f, nullptr, nullptr );
        manager.clear();
        sceneAudio.completeFrameJob();
        offline.renderBlocks( 1 );
        SW_EXPECT_TRUE( ( AudioEngineTestAccess::getEmitterPosition( offline.getEngine(), clearedID ) == float3{} ) );

        pObject = manager.createGameObject( hashed_string( "Next" ) );
        SW_REQUIRE_NOT_NULL( pObject );
        SW_REQUIRE_NOT_NULL( pObject->addComponent<AudioEmitterComponent>() );
        manager.mergePendingAdds();
        manager.beginPlay();
        manager.flushSceneTransforms();
        sceneAudio.update( 0.016f, nullptr, nullptr ); // 합류하지 않고 매니저를 내린다
    }
}

/**
 * @brief [SceneAudioFrameJobTest] 합류 전에 미리보기 정책이 오디오를 끄면 내린 리버브 스냅샷이 합류에서 되살아나지 않는다
 * @details 변이: `releaseEngineState` 가 마칠 프레임을 버리지 않으면 세기가 다시 오른다.
 */
SW_TEST_CASE( SceneAudioFrameJobTest, DisablingAudioDropsThePendingFrame )
{
    test::OfflineAudioEngine offline;
    const hashed_string      snapshot{ "TestCave" };
    AudioMixerDef            mixer = sw::test::OfflineAudioEngine::makeDefaultMixer();
    AudioSnapshotDef         cave{};
    cave._name = snapshot;
    mixer._listSnapshot.push_back( cave );
    SW_REQUIRE_TRUE( offline.getEngine().loadMixer( mixer ) );

    GameObjectManager    manager;
    SceneAudioSubsystem& sceneAudio = manager.getSubsystem<SceneAudioSubsystem>();
    sceneAudio.setAudioEngine( &offline.getEngine() );
    GameObject* const pObject = manager.createGameObject( hashed_string( "Cave" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    AudioReverbZoneComponent* const pZone = pObject->addComponent<AudioReverbZoneComponent>();
    SW_REQUIRE_NOT_NULL( pZone );
    SW_REQUIRE_NOT_NULL( pObject->addComponent<AudioListenerComponent>() );
    pZone->setSnapshot( snapshot );
    manager.mergePendingAdds();
    manager.beginPlay();
    manager.flushSceneTransforms();

    sceneAudio.update( 0.016f, nullptr, nullptr );
    ScenePreviewPolicy policy{};
    policy._bAudio = false;
    sceneAudio.applyPreviewPolicy( policy );
    sceneAudio.completeFrameJob();
    offline.renderBlocks( 1 );
    SW_EXPECT_EQUAL( 0.0f, AudioEngineTestAccess::getSnapshotIntensity( offline.getEngine(), snapshot ) );
    sceneAudio.setAudioEngine( nullptr );
}

SW_TEST_FILE_END()
