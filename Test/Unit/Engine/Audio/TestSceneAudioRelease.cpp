/**
 * @file TestSceneAudioRelease.cpp
 * @brief 씬 오디오가 프로세스에 하나인 오디오 엔진에 걸어 둔 것이 씬과 함께 내려가는가 · 월드 원점 이동이 엔진이 든 자리에 닿는가 · 에미터 자리가 그 프레임에 드는가입니다
 *        (오프라인 엔진).
 */
#include "pch.h"

#include "Core/Container/string.h"
#include "Core/Math/Math.h"

#include "Engine/Audio/Mix/AudioMixerDef.h"
#include "Engine/Audio/Mix/AudioSnapshotMixer.h"
#include "Engine/Audio/Component/AudioEmitterComponent.h"
#include "Engine/Audio/Component/AudioListenerComponent.h"
#include "Engine/Audio/Component/AudioReverbZoneComponent.h"
#include "Engine/Audio/Scene/SceneAudioSubsystem.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/SceneViewSet.h"
#include "Engine/World/Object/GameObject/Subsystem/ScenePreviewPolicy.h"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Audio/Mix/AudioSnapshotMixerTestAccess.h"
#include "Unit/Engine/Audio/OfflineAudioEngine.h"
#include "Unit/Engine/Audio/Scene/SceneAudioSubsystemTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestSceneAudioRelease )

using namespace sw;

namespace
{
    /** @brief 오디오 엔진의 칸을 `PROPERTY( NoSave )` 개발 구성 칸으로 읽습니다. */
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
        static float32 getEmitterRate( const AudioEngine& audioEngine, AudioEmitterID emitterID )
        {
            const auto& mapEmitter = test::ReflectedFieldRead::readReference<unordered_map<AudioEmitterID, AudioEngine::EmitterRecord>>( audioEngine, kEmitterMapField );
            const auto  it         = mapEmitter.find( emitterID );
            return it != mapEmitter.end() ? it->second._state._playbackRate : 0.0f;
        }
        static float32 getSnapshotIntensity( const AudioEngine& audioEngine, const hashed_string& snapshot )
        {
            return AudioSnapshotMixerTestAccess::getSnapshotIntensity( test::ReflectedFieldRead::readReference<AudioSnapshotMixer>( audioEngine, kSnapshotMixerField ), snapshot );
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
    SceneAudioSubsystemTestAccess::setAudioEngine( sceneAudio, &offline.getEngine() );
    GameObject* const pObject = manager.createGameObject( hashed_string( "Cave" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    AudioReverbZoneComponent* const pZone = pObject->addComponent<AudioReverbZoneComponent>();
    SW_REQUIRE_NOT_NULL( pZone );
    SW_REQUIRE_NOT_NULL( pObject->addComponent<AudioListenerComponent>() );
    pZone->setSnapshot( snapshot );
    manager.mergePendingAdds();
    manager.beginPlay();
    manager.flushSceneTransforms(); // `update` 를 직접 부르면 프레임의 펼치기가 없다

    SceneAudioSubsystemTestAccess::update( sceneAudio, 0.016f, nullptr, nullptr );
    offline.renderBlocks( 1 );
    SW_REQUIRE_TRUE( AudioEngineTestAccess::getSnapshotIntensity( offline.getEngine(), snapshot ) > 0.0f );

    sceneAudio.onSceneCleared();
    offline.renderBlocks( 1 );
    SW_EXPECT_EQUAL( 0.0f, AudioEngineTestAccess::getSnapshotIntensity( offline.getEngine(), snapshot ) );
    SceneAudioSubsystemTestAccess::setAudioEngine( sceneAudio, nullptr );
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
    SceneAudioSubsystemTestAccess::setAudioEngine( sceneAudio, &offline.getEngine() );
    constexpr AudioEmitterID kEmitter{ 7 };
    offline.getEngine().setEmitter( kEmitter, float3{ 1.0f, 2.0f, 3.0f }, float3{} );
    AudioListenerState listener{};
    listener._bActive = SW_TRUE;
    offline.getEngine().setListener( 0, listener );

    sceneAudio.onWorldOriginShifted( float3{ -1000.0f, 0.0f, 500.0f } );
    offline.renderBlocks( 1 );
    SW_EXPECT_TRUE( ( AudioEngineTestAccess::getEmitterPosition( offline.getEngine(), kEmitter ) == float3{ -999.0f, 2.0f, 503.0f } ) );
    SW_EXPECT_TRUE( ( AudioEngineTestAccess::getListenerPosition( offline.getEngine(), 0 ) == float3{ -1000.0f, 0.0f, 500.0f } ) );
    SceneAudioSubsystemTestAccess::setAudioEngine( sceneAudio, nullptr );
}

/**
 * @brief [SceneAudioReleaseTest] 에미터 자리는 그 프레임의 `update` 가 엔진에 넣고, 바로 파괴한 에미터는 다음 `update` 가 되살리지 않는다
 * @details 변이: 에미터 반영을 다음 프레임으로 미루면 첫 단언이, `AudioEmitterComponent::onUnregister` 가 엔진의 에미터를 지우지 않으면 마지막 단언이 진다.
 */
SW_TEST_CASE( SceneAudioReleaseTest, EmitterReachesTheEngineInTheSameUpdate )
{
    test::OfflineAudioEngine offline;
    GameObjectManager        manager;
    SceneAudioSubsystem&     sceneAudio = manager.getSubsystem<SceneAudioSubsystem>();
    SceneAudioSubsystemTestAccess::setAudioEngine( sceneAudio, &offline.getEngine() );
    GameObject* const pObject = manager.createGameObject( hashed_string( "Emitter" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    AudioEmitterComponent* const pEmitter = pObject->addComponent<AudioEmitterComponent>();
    SW_REQUIRE_NOT_NULL( pEmitter );
    pEmitter->setWorldPosition( float3{ 1.0f, 2.0f, 3.0f } );
    manager.mergePendingAdds();
    manager.beginPlay();
    manager.flushSceneTransforms();
    const AudioEmitterID emitterID = pEmitter->getEmitterID();

    SceneAudioSubsystemTestAccess::update( sceneAudio, 0.016f, nullptr, nullptr );
    offline.renderBlocks( 1 );
    SW_EXPECT_TRUE( ( AudioEngineTestAccess::getEmitterPosition( offline.getEngine(), emitterID ) == float3{ 1.0f, 2.0f, 3.0f } ) );

    SW_REQUIRE_TRUE( pObject->removeComponent( pEmitter ) );
    SceneAudioSubsystemTestAccess::update( sceneAudio, 0.016f, nullptr, nullptr );
    offline.renderBlocks( 1 );
    SW_EXPECT_TRUE( ( AudioEngineTestAccess::getEmitterPosition( offline.getEngine(), emitterID ) == float3{} ) );
    SceneAudioSubsystemTestAccess::setAudioEngine( sceneAudio, nullptr );
}

/**
 * @brief [SceneAudioReleaseTest] 미리보기 정책이 오디오를 끄면 걸어 둔 리버브 스냅샷이 내려간다
 * @details 변이: `applyPreviewPolicy` 가 `releaseEngineState` 를 부르지 않으면 세기가 남는다.
 */
SW_TEST_CASE( SceneAudioReleaseTest, DisablingAudioLowersTheReverbSnapshot )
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
    SceneAudioSubsystemTestAccess::setAudioEngine( sceneAudio, &offline.getEngine() );
    GameObject* const pObject = manager.createGameObject( hashed_string( "Cave" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    AudioReverbZoneComponent* const pZone = pObject->addComponent<AudioReverbZoneComponent>();
    SW_REQUIRE_NOT_NULL( pZone );
    SW_REQUIRE_NOT_NULL( pObject->addComponent<AudioListenerComponent>() );
    pZone->setSnapshot( snapshot );
    manager.mergePendingAdds();
    manager.beginPlay();
    manager.flushSceneTransforms();

    SceneAudioSubsystemTestAccess::update( sceneAudio, 0.016f, nullptr, nullptr );
    ScenePreviewPolicy policy{};
    policy._bAudio = false;
    sceneAudio.applyPreviewPolicy( policy );
    offline.renderBlocks( 1 );
    SW_EXPECT_EQUAL( 0.0f, AudioEngineTestAccess::getSnapshotIntensity( offline.getEngine(), snapshot ) );
    SceneAudioSubsystemTestAccess::setAudioEngine( sceneAudio, nullptr );
}

/**
 * @brief [SceneAudioReleaseTest] 리스너 컴포넌트가 없으면 화면 뷰마다 리스너가 서고, 뷰가 빠지면 그 칸을 끈다
 * @details 변이: `updateListeners` 가 카메라 하나만 읽으면 둘째 자리 단언이, 남은 칸을 끄지 않으면 마지막 단언이 진다.
 */
SW_TEST_CASE( SceneAudioReleaseTest, ListenersFollowTheFrameViews )
{
    test::OfflineAudioEngine offline;
    GameObjectManager        manager;
    SceneAudioSubsystem&     sceneAudio = manager.getSubsystem<SceneAudioSubsystem>();
    SceneAudioSubsystemTestAccess::setAudioEngine( sceneAudio, &offline.getEngine() );
    CameraComponent* arrCamera[2] = {};
    for ( uint32 index = 0; index < 2; ++index )
    {
        GameObject* const pObject = manager.createGameObject( hashed_string( index == 0 ? "Left" : "Right" ) );
        SW_REQUIRE_NOT_NULL( pObject );
        arrCamera[index] = pObject->addComponent<CameraComponent>();
        SW_REQUIRE_NOT_NULL( arrCamera[index] );
        arrCamera[index]->setWorldPosition( float3{ static_cast<float32>( index ) * 10.0f, 1.0f, 0.0f } );
    }
    manager.mergePendingAdds();
    CameraRenderOutput screenRect{};
    screenRect._target = CameraOutputTarget::ScreenRect;
    arrCamera[1]->setRenderOutput( screenRect );
    manager.flushSceneTransforms();
    manager.getViews().collect( arrCamera[0] );

    SceneAudioSubsystemTestAccess::update( sceneAudio, 0.016f, arrCamera[0], nullptr, nullptr );
    offline.renderBlocks( 1 );
    SW_EXPECT_TRUE( ( AudioEngineTestAccess::getListenerPosition( offline.getEngine(), 0 ) == float3{ 0.0f, 1.0f, 0.0f } ) );
    SW_EXPECT_TRUE( ( AudioEngineTestAccess::getListenerPosition( offline.getEngine(), 1 ) == float3{ 10.0f, 1.0f, 0.0f } ) );

    screenRect._target = CameraOutputTarget::MainView;
    arrCamera[1]->setRenderOutput( screenRect );
    manager.getViews().collect( arrCamera[0] );
    SceneAudioSubsystemTestAccess::update( sceneAudio, 0.016f, arrCamera[0], nullptr, nullptr );
    offline.renderBlocks( 1 );
    SW_EXPECT_TRUE( ( AudioEngineTestAccess::getListenerPosition( offline.getEngine(), 1 ) == float3{} ) );
    SceneAudioSubsystemTestAccess::setAudioEngine( sceneAudio, nullptr );
}

/**
 * @brief [SceneAudioReleaseTest] 리스너 컴포넌트는 붙이면 씬 오디오가 찾고, 빼면 더 넣지 않고 켜 둔 칸을 끈다
 * @details 변이: 뺀 컴포넌트가 씬 오디오의 목록에 남으면 둘째 수 단언이 진다(죽은 포인터를 읽는다).
 */
SW_TEST_CASE( SceneAudioReleaseTest, ListenerComponentIsFoundUntilRemoved )
{
    test::OfflineAudioEngine offline;
    GameObjectManager        manager;
    SceneAudioSubsystem&     sceneAudio = manager.getSubsystem<SceneAudioSubsystem>();
    SceneAudioSubsystemTestAccess::setAudioEngine( sceneAudio, &offline.getEngine() );
    GameObject* const pObject = manager.createGameObject( hashed_string( "Ear" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    AudioListenerComponent* const pListener = pObject->addComponent<AudioListenerComponent>();
    SW_REQUIRE_NOT_NULL( pListener );
    pListener->setWorldPosition( float3{ 3.0f, 0.0f, 0.0f } );
    manager.mergePendingAdds();
    manager.beginPlay();
    manager.flushSceneTransforms();

    SceneAudioSubsystemTestAccess::update( sceneAudio, 0.016f, nullptr, nullptr );
    offline.renderBlocks( 1 );
    SW_EXPECT_EQUAL( 1u, sceneAudio.getActiveListenerCount() );
    SW_EXPECT_TRUE( ( AudioEngineTestAccess::getListenerPosition( offline.getEngine(), 0 ) == float3{ 3.0f, 0.0f, 0.0f } ) );

    SW_REQUIRE_TRUE( pObject->removeComponent( pListener ) );
    SceneAudioSubsystemTestAccess::update( sceneAudio, 0.016f, nullptr, nullptr );
    offline.renderBlocks( 1 );
    SW_EXPECT_EQUAL( 0u, sceneAudio.getActiveListenerCount() );
    SceneAudioSubsystemTestAccess::setAudioEngine( sceneAudio, nullptr );
}

/**
 * @brief [SceneAudioReleaseTest] 맡긴 원샷 에미터는 낸 뒤에 바뀐 원본 시계의 배속(되감기 음수)을 따른다
 * @details 변이: 낸 순간의 배속으로 두거나 음수를 0 으로 자르면 진다.
 */
SW_TEST_CASE( SceneAudioReleaseTest, FollowedOneShotTakesTheSourceClock )
{
    test::OfflineAudioEngine offline;
    GameObjectManager        manager;
    SceneAudioSubsystem&     sceneAudio = manager.getSubsystem<SceneAudioSubsystem>();
    SceneAudioSubsystemTestAccess::setAudioEngine( sceneAudio, &offline.getEngine() );
    GameObject* const pObject = manager.createGameObject( hashed_string( "Walker" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    const uint16 clock = manager.getTimeClocks().addClock( pObject->getTimeClock() );
    pObject->setTimeClock( clock );
    manager.mergePendingAdds();
    manager.beginPlay();

    constexpr AudioEmitterID kEmitter{ 9 };
    offline.getEngine().setEmitter( kEmitter, float3{}, float3{} );
    // 렌더하지 않은 동안 재생 번호는 "재생 중" 이다.
    const SoundPlayingID playingID = offline.getEngine().playClip( hashed_string( test::OfflineAudioEngine::kClipPath ), hashed_string{}, AudioEngine::ClipPlayParams{} );
    sceneAudio.followObjectClock( playingID, kEmitter, float3{}, *pObject );

    SW_EXPECT_TRUE( manager.getTimeClocks().setScale( clock, -1.0f ) );
    manager.update( GameSeconds{ 0.016f } );
    SceneAudioSubsystemTestAccess::update( sceneAudio, 0.016f, nullptr, nullptr );
    offline.renderBlocks( 1 );
    SW_EXPECT_EQUAL( -1.0f, AudioEngineTestAccess::getEmitterRate( offline.getEngine(), kEmitter ) );
    SceneAudioSubsystemTestAccess::setAudioEngine( sceneAudio, nullptr );
}

SW_TEST_FILE_END()
