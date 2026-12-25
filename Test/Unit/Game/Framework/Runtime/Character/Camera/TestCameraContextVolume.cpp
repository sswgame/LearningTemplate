#include "pch.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처가 엔진 서비스(`AssetPaths`)를 직접 쓴다

#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Trigger/TriggerComponent.h"
#include "Game/Framework/Runtime/Character/Camera/CameraContextVolumeComponent.h"
#include "Game/Framework/Runtime/Character/Camera/CameraDirectorComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Data/Serialization/Serializer/PropertyTestUtil.h"

SW_TEST_FILE_BEGIN( TestCameraContextVolume )

// CameraContextVolumeTest — 카메라가 따라가는 오브젝트가 볼륨에 드나들 때 디렉터의 상황이 켜지고 꺼지는지(nogpu, 물리 없음 — 겹침 사건은 손으로 낸다).

using namespace sw;

namespace
{
    /** @brief 화면을 모는 디렉터(상황 `Indoor` 가 있는 카탈로그) 하나와 그 대상이 있는 씬입니다. */
    struct CameraVolumeScene
    {
        test::ScopedScratchDomain _domain;
        GameObjectManager         _manager;
        GameObject*               _pTarget{ nullptr };
        CameraDirectorComponent*  _pDirector{ nullptr };

        CameraVolumeScene()
        {
            SW_REQUIRE_TRUE( FileUtil::writeFile( _domain.makeDiskPath( "indoor.cameras.xml" ), R"(<CameraPresetCatalog>
    <DefaultBlend curve="SmoothStep" duration="0.5"/>
    <Context name="Indoor" priority="10"><Map from="orbit" to="orbit_indoor"/></Context>
    <Preset id="orbit"><View mode="Orbit" pitch="24.999867" yaw="0" distance="12" offset="0,1.5,0"/></Preset>
    <Preset id="orbit_indoor"><View mode="Orbit" pitch="10.000004" yaw="0" distance="4" offset="0,1.5,0"/></Preset>
</CameraPresetCatalog>)" )
                                 .has_value() );
            _pTarget = _manager.createGameObject( hashed_string( "Player" ) );
            (void)_pTarget->addComponent<SceneComponent>();
            GameObject* const pCameraObject = _manager.createGameObject( hashed_string( "GameCamera" ) );
            pCameraObject->addComponent<CameraComponent>()->setRole( CameraRole::Game );
            _pDirector = pCameraObject->addComponent<CameraDirectorComponent>();
            StringBuilder<constant::buffer::kMax512> text;
            text.appendFormat( "<CameraDirectorComponent _catalogPath=\"%#\" _initialPreset=\"orbit\"/>", test::ScopedScratchDomain::makeID( "indoor.cameras.xml" ).str() );
            SW_REQUIRE_TRUE( XMLSerializer::deserialize( _pDirector, *CameraDirectorComponent::StaticType(), text.view() ).isRead() );
            _pDirector->setTarget( _pTarget->getHandle() );
        }

        CameraContextVolumeComponent* addVolume( const utf8* pName )
        {
            GameObject* const pObject = _manager.createGameObject( hashed_string( pName ) );
            (void)pObject->addComponent<SceneComponent>();
            CameraContextVolumeComponent* const pVolume = pObject->addComponent<CameraContextVolumeComponent>();
            pVolume->setContext( hashed_string( "Indoor" ) );
            return pVolume;
        }

        void tick() { _manager.update( GameSeconds{ 1.0f / 60.0f } ); }

        /** @brief @p other 가 @p volume 에 들어오거나(@p bBegin) 나간 겹침을 내고 한 프레임을 흘립니다. */
        void overlap( CameraContextVolumeComponent& volume, bool bBegin, GameObject& other )
        {
            OverlapInfo info;
            info._pOther = &other;
            GameObjectEvents::broadcastOverlap( volume.getOwner(), bBegin, info );
            tick();
        }

        bool isIndoor() const { return _pDirector->isContextActive( hashed_string( "Indoor" ) ); }
    };
} // namespace

/** @brief [CameraContextVolumeTest] 따라가는 오브젝트가 안에 있는 동안만 상황이 켜지고 그 상황의 프리셋이 보인다. 따라가지 않는 몸은 켜지 않는다 */
SW_TEST_CASE( CameraContextVolumeTest, FollowedObjectTurnsTheContextOn )
{
    CameraVolumeScene                   scene;
    CameraContextVolumeComponent* const pVolume   = scene.addVolume( "Cave" );
    GameObject* const                   pStranger = scene._manager.createGameObject( hashed_string( "Stranger" ) );
    scene._manager.beginPlay();

    scene.overlap( *pVolume, true, *pStranger );
    SW_EXPECT_FALSE( scene.isIndoor() );
    scene.overlap( *pVolume, true, *scene._pTarget );
    SW_EXPECT_TRUE( scene.isIndoor() );
    SW_EXPECT_TRUE( scene._pDirector->getActivePresetID() == hashed_string( "orbit_indoor" ) );
    scene.overlap( *pVolume, false, *scene._pTarget );
    SW_EXPECT_FALSE( scene.isIndoor() );
    SW_EXPECT_TRUE( scene._pDirector->getActivePresetID() == hashed_string( "orbit" ) );

    scene._pDirector->setTarget( pStranger->getHandle() ); // 안에 선 다른 몸으로 카메라가 옮겨 갔다
    scene.tick();
    SW_EXPECT_TRUE( scene.isIndoor() );
    scene._manager.endPlay();
}

/** @brief [CameraContextVolumeTest] 같은 상황의 볼륨이 겹치면 마지막 볼륨을 나갈 때 꺼진다 */
SW_TEST_CASE( CameraContextVolumeTest, OverlappingVolumesReleaseWithTheLast )
{
    CameraVolumeScene                   scene;
    CameraContextVolumeComponent* const pHall = scene.addVolume( "Hall" );
    CameraContextVolumeComponent* const pRoom = scene.addVolume( "Room" );
    scene._manager.beginPlay();

    scene.overlap( *pHall, true, *scene._pTarget );
    scene.overlap( *pRoom, true, *scene._pTarget );
    scene.overlap( *pHall, false, *scene._pTarget );
    SW_EXPECT_TRUE( scene.isIndoor() );
    scene.overlap( *pRoom, false, *scene._pTarget );
    SW_EXPECT_FALSE( scene.isIndoor() );
    scene._manager.endPlay();
}

/** @brief [CameraContextVolumeTest] 안에 선 채 볼륨이 꺼지거나 사라지면 켠 상황을 두고 가지 않는다 */
SW_TEST_CASE( CameraContextVolumeTest, DisabledOrDestroyedVolumeReleasesTheContext )
{
    CameraVolumeScene                   scene;
    CameraContextVolumeComponent* const pFirst  = scene.addVolume( "First" );
    CameraContextVolumeComponent* const pSecond = scene.addVolume( "Second" );
    scene._manager.beginPlay();

    scene.overlap( *pFirst, true, *scene._pTarget );
    SW_REQUIRE_TRUE( scene.isIndoor() );
    pFirst->getOwner().setActive( false );
    scene.tick();
    SW_EXPECT_FALSE( scene.isIndoor() );

    scene.overlap( *pSecond, true, *scene._pTarget );
    SW_REQUIRE_TRUE( scene.isIndoor() );
    scene._manager.destroyGameObject( &pSecond->getOwner() );
    scene.tick();
    SW_EXPECT_FALSE( scene.isIndoor() );
    scene._manager.endPlay();
}

/** @brief [CameraContextVolumeTest] 물리 몸이 없는 활성자는 거리로 재어 같은 규칙으로 켜고 끈다 */
SW_TEST_CASE( CameraContextVolumeTest, MeasuredActivatorTurnsTheContextOn )
{
    CameraVolumeScene                   scene;
    CameraContextVolumeComponent* const pVolume = scene.addVolume( "Cave" );
    SW_REQUIRE_TRUE( PropertyTestUtil::write( *pVolume, "_activator", scene._pTarget->getHandle() ) );
    SW_REQUIRE_TRUE( PropertyTestUtil::writeAndNotify( *pVolume, "_radius", 2.0f ) );
    SceneComponent* const pRoot = scene._pTarget->getPrimarySceneComponent();
    pRoot->setWorldPosition( float3{ 10.0f, 0.0f, 0.0f } );
    scene._manager.beginPlay();
    scene.tick();
    SW_EXPECT_FALSE( scene.isIndoor() );

    pRoot->setWorldPosition( float3{ 1.0f, 0.0f, 0.0f } );
    scene.tick();
    scene.tick(); // 거리 판정이 읽는 자리는 옮긴 다음 프레임에 확정될 수 있다
    SW_EXPECT_TRUE( scene.isIndoor() );
    pRoot->setWorldPosition( float3{ 10.0f, 0.0f, 0.0f } );
    scene.tick();
    scene.tick();
    SW_EXPECT_FALSE( scene.isIndoor() );
    scene._manager.endPlay();
}

/** @brief [CameraContextVolumeTest] `camera.context` 동작은 대상을 따라가는 화면 카메라의 상황만 켜고 끈다. 따라가지 않는 대상이면 실패다 */
SW_TEST_CASE( CameraContextVolumeTest, ContextActionDrivesTheCameraThatFollowsTheTarget )
{
    CameraVolumeScene       scene;
    TriggerComponent* const pSwitch   = scene._manager.createGameObject( hashed_string( "Switch" ) )->addComponent<TriggerComponent>();
    GameObject* const       pStranger = scene._manager.createGameObject( hashed_string( "Stranger" ) );
    pSwitch->setOnce( false );
    scene._manager.beginPlay();

    SW_REQUIRE_TRUE( pSwitch->setEnterActions( "camera.context(Indoor)" ) );
    SW_EXPECT_FALSE( pSwitch->activate( pStranger ) );
    SW_EXPECT_FALSE( scene.isIndoor() );
    SW_EXPECT_TRUE( pSwitch->activate( scene._pTarget ) );
    SW_EXPECT_TRUE( scene.isIndoor() );
    SW_REQUIRE_TRUE( pSwitch->setEnterActions( "camera.context(Indoor, false)" ) );
    SW_EXPECT_TRUE( pSwitch->activate( scene._pTarget ) );
    SW_EXPECT_FALSE( scene.isIndoor() );
    scene._manager.endPlay();
}

SW_TEST_FILE_END()
