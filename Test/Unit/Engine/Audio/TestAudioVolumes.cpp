#include "pch.h"

#include "Engine/Audio/Mix/AudioMixerDef.h"
#include "Engine/Audio/Component/AudioAmbientEmitterComponent.h"
#include "Engine/Audio/Component/AudioListenerComponent.h"
#include "Engine/Audio/Component/AudioReverbZoneComponent.h"
#include "Engine/Audio/Scene/SceneAudioSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Audio/OfflineAudioEngine.h"
#include "Unit/Engine/Audio/Scene/SceneAudioSubsystemTestAccess.h"
#include "Unit/Engine/World/Object/Component/BlendVolumeComponentTestAccess.h"

SW_TEST_FILE_BEGIN( TestAudioVolumes )

using namespace sw;

/** @brief [AudioVolumesTest] 상자 앰비언트는 안에 선 리스너의 자리에서, 밖의 리스너에게는 가장자리에서, 구는 표면에서, 점은 제 자리에서 소리가 난다 */
SW_TEST_CASE( AudioVolumesTest, AmbientEmitterSoundsFromTheClosestPoint )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Ambience" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    AudioAmbientEmitterComponent* pAmbient = pObject->addComponent<AudioAmbientEmitterComponent>();
    SW_REQUIRE_NOT_NULL( pAmbient );
    pAmbient->setLocalPosition( float3{ 10.0f, 0.0f, 0.0f } );
    pAmbient->setVolume( VolumeShape::makeBox( float3{ 2.0f, 2.0f, 2.0f } ) );

    const float3 inside = pAmbient->computeAudioPosition( float3{ 11.0f, 1.0f, -1.0f } );
    SW_EXPECT_NEAR( 11.0f, inside._x, 1.0e-5f );
    SW_EXPECT_NEAR( 1.0f, inside._y, 1.0e-5f );
    SW_EXPECT_NEAR( -1.0f, inside._z, 1.0e-5f );

    const float3 outside = pAmbient->computeAudioPosition( float3{ 0.0f, 0.0f, 0.0f } );
    SW_EXPECT_NEAR( 8.0f, outside._x, 1.0e-5f );
    SW_EXPECT_NEAR( 0.0f, outside._y, 1.0e-5f );

    pAmbient->setVolume( VolumeShape::makeSphere( 3.0f ) );
    const float3 surface = pAmbient->computeAudioPosition( float3{ 0.0f, 0.0f, 0.0f } );
    SW_EXPECT_NEAR( 7.0f, surface._x, 1.0e-5f );

    pAmbient->setVolume( VolumeShape::makeSphere( 0.0f ) );
    const float3 point = pAmbient->computeAudioPosition( float3{ 0.0f, 0.0f, 0.0f } );
    SW_EXPECT_NEAR( 10.0f, point._x, 1.0e-5f );
}

/** @brief [AudioVolumesTest] 리버브 존 무게는 모양 안(경계 포함) 1, 밖으로 블렌드 반경만큼 1 → 0, 그 밖 0 이다(후처리 볼륨과 같은 규칙). 씬 오디오는 갱신 전에 세기가 없다 */
SW_TEST_CASE( AudioVolumesTest, ReverbZoneWeightFallsOffOutsideItsBoundary )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Zone" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    AudioReverbZoneComponent* pZone = pObject->addComponent<AudioReverbZoneComponent>();
    SW_REQUIRE_NOT_NULL( pZone );
    pZone->setSnapshot( hashed_string( "Cave" ) );
    pZone->setVolume( VolumeShape::makeBox( float3{ 5.0f, 5.0f, 5.0f } ), 2.0f, 1.0f, 0.0f );

    SW_EXPECT_NEAR( 1.0f, BlendVolumeComponentTestAccess::computeWeight( *pZone, float3{ 0.0f, 0.0f, 0.0f } ), 1.0e-5f );
    SW_EXPECT_NEAR( 1.0f, BlendVolumeComponentTestAccess::computeWeight( *pZone, float3{ 5.0f, 0.0f, 0.0f } ), 1.0e-5f ); // 면 위
    SW_EXPECT_NEAR( 0.5f, BlendVolumeComponentTestAccess::computeWeight( *pZone, float3{ 6.0f, 0.0f, 0.0f } ), 1.0e-5f ); // 면에서 1 m 밖
    SW_EXPECT_NEAR( 0.0f, BlendVolumeComponentTestAccess::computeWeight( *pZone, float3{ 7.0f, 0.0f, 0.0f } ), 1.0e-5f ); // 반경 끝
    SW_EXPECT_NEAR( 0.0f, manager.getSubsystem<SceneAudioSubsystem>().getZoneIntensity( hashed_string( "Cave" ) ), 0.0f );
}

/**
 * @brief [AudioVolumesTest] 겹친 존 셋은 우선순위가 낮은 것부터 섞인다 — 존 하나가 세기 목록을 자기 스냅샷 쪽으로 무게만큼 옮겨, 높은 존이 낮은 존의 리버브를 그만큼 덮는다
 * @details 변이: 섞는 차례를 우선순위로 정렬하지 않거나, 스냅샷마다 가장 큰 세기를 쓰던 옛 규칙이면 세기 합이 1 이 아니고 단언이 진다.
 */
SW_TEST_CASE( AudioVolumesTest, OverlappingReverbZonesBlendByPriority )
{
    test::OfflineAudioEngine offline;
    AudioMixerDef            mixer = sw::test::OfflineAudioEngine::makeDefaultMixer();
    for ( const char* pName : { "Hall", "Cave", "Tunnel" } )
    {
        AudioSnapshotDef snapshot{};
        snapshot._name = hashed_string( pName );
        mixer._listSnapshot.push_back( snapshot );
    }
    SW_REQUIRE_TRUE( offline.getEngine().loadMixer( mixer ) );

    GameObjectManager    manager;
    SceneAudioSubsystem& sceneAudio = manager.getSubsystem<SceneAudioSubsystem>();
    SceneAudioSubsystemTestAccess::setAudioEngine( sceneAudio, &offline.getEngine() );
    GameObject* const pListener = manager.createGameObject( hashed_string( "Listener" ) );
    SW_REQUIRE_NOT_NULL( pListener );
    SW_REQUIRE_NOT_NULL( pListener->addComponent<AudioListenerComponent>() );
    const auto addZone = [&manager]( const char* pSnapshot, const float3& position ) -> AudioReverbZoneComponent*
    {
        GameObject* const               pObject = manager.createGameObject( hashed_string( pSnapshot ) );
        AudioReverbZoneComponent* const pZone   = pObject != nullptr ? pObject->addComponent<AudioReverbZoneComponent>() : nullptr;
        if ( pZone == nullptr )
            return nullptr;
        pZone->setSnapshot( hashed_string( pSnapshot ) );
        pZone->setLocalPosition( position );
        return pZone;
    };
    AudioReverbZoneComponent* const pHall   = addZone( "Hall", float3{} );
    AudioReverbZoneComponent* const pCave   = addZone( "Cave", float3{ 2.0f, 0.0f, 0.0f } );
    AudioReverbZoneComponent* const pTunnel = addZone( "Tunnel", float3{} );
    SW_REQUIRE_NOT_NULL( pHall );
    SW_REQUIRE_NOT_NULL( pCave );
    SW_REQUIRE_NOT_NULL( pTunnel );
    pHall->setVolume( VolumeShape::makeUnbound(), 0.0f, 1.0f, 0.0f );
    pCave->setVolume( VolumeShape::makeBox( float3{ 1.0f, 1.0f, 1.0f } ), 2.0f, 1.0f, 5.0f ); // 면(x 1)에서 1 m 밖 — 무게 0.5
    pTunnel->setVolume( VolumeShape::makeSphere( 1.0f ), 0.0f, 0.5f, 10.0f );                 // 안 — 블렌드 무게 0.5
    manager.mergePendingAdds();
    manager.beginPlay();
    manager.flushSceneTransforms(); // `update` 를 직접 부르면 프레임의 펼치기가 없다

    // 홀 1 → 동굴 반 무게(홀 0.5 · 동굴 0.5) → 굴 반 무게(홀 0.25 · 동굴 0.25 · 굴 0.5).
    SceneAudioSubsystemTestAccess::update( sceneAudio, 0.016f, nullptr, nullptr );
    SW_EXPECT_NEAR( 0.25f, sceneAudio.getZoneIntensity( hashed_string( "Hall" ) ), 1.0e-5f );
    SW_EXPECT_NEAR( 0.25f, sceneAudio.getZoneIntensity( hashed_string( "Cave" ) ), 1.0e-5f );
    SW_EXPECT_NEAR( 0.5f, sceneAudio.getZoneIntensity( hashed_string( "Tunnel" ) ), 1.0e-5f );

    // 굴을 가장 낮게 — 굴 0.5 를 홀(무게 1)이 다 덮고 동굴이 반을 가져간다.
    pTunnel->setVolume( VolumeShape::makeSphere( 1.0f ), 0.0f, 0.5f, -1.0f );
    SceneAudioSubsystemTestAccess::update( sceneAudio, 0.016f, nullptr, nullptr );
    SW_EXPECT_NEAR( 0.5f, sceneAudio.getZoneIntensity( hashed_string( "Hall" ) ), 1.0e-5f );
    SW_EXPECT_NEAR( 0.5f, sceneAudio.getZoneIntensity( hashed_string( "Cave" ) ), 1.0e-5f );
    SW_EXPECT_NEAR( 0.0f, sceneAudio.getZoneIntensity( hashed_string( "Tunnel" ) ), 1.0e-5f );
    SceneAudioSubsystemTestAccess::setAudioEngine( sceneAudio, nullptr );
}

SW_TEST_FILE_END()
