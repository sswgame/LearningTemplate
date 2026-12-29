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
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Game/Framework/Runtime/Base/Trigger/TriggerComponent.h"
#include "Game/Framework/Runtime/Character/Camera/CameraContextVolumeComponent.h"
#include "Game/Framework/Runtime/Character/Camera/CameraDirectorComponent.h"
#include "Game/Framework/Runtime/Character/Camera/CameraManagerComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Data/Serialization/Serializer/PropertyTestUtil.h"
#include "Unit/Engine/World/Physics/Component/PhysicsTestBodies.h"
#include "Unit/Game/Framework/Runtime/Base/Trigger/TriggerComponentTestAccess.h"
#include "Unit/Game/Framework/Runtime/Character/Camera/CameraManagerComponentTestAccess.h"

SW_TEST_FILE_BEGIN( TestCameraContextVolume )

// CameraContextVolumeTest — 카메라가 따라가는 오브젝트가 볼륨에 드나들 때 디렉터의 상황이 켜지고 꺼지는지(nogpu. 껐다 켜기 하나만 실제 물리로 보고, 나머지는 겹침 사건을 손으로 낸다).

using namespace sw;

namespace
{
    /** @brief 화면을 모는 디렉터(상황 `Indoor` · `Boss` 가 있는 카탈로그) 하나와 그 대상이 있는 씬입니다. */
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
    <Context name="Boss" priority="20"><Map from="orbit" to="orbit_indoor"/></Context>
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

        /** @brief 대상과의 거리를 재는 볼륨(반지름 2 m)을 더합니다. 대상은 밖(10 m)에 둡니다. */
        CameraContextVolumeComponent* addMeasuredVolume( const utf8* pName )
        {
            CameraContextVolumeComponent* const pVolume = addVolume( pName );
            SW_EXPECT_TRUE( PropertyTestUtil::write( *pVolume, "_activator", _pTarget->getHandle() ) );
            SW_EXPECT_TRUE( PropertyTestUtil::writeAndNotify( *pVolume, "_radius", 2.0f ) );
            _pTarget->getPrimarySceneComponent()->setWorldPosition( float3{ 10.0f, 0.0f, 0.0f } );
            return pVolume;
        }

        /** @brief 대상을 @p x 로 옮기고 두 프레임을 흘립니다(거리 판정이 읽는 자리는 옮긴 다음 프레임에 확정될 수 있다). */
        void moveTargetAndTick( float32 x )
        {
            _pTarget->getPrimarySceneComponent()->setWorldPosition( float3{ x, 0.0f, 0.0f } );
            tick();
            tick();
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
    scene.tick(); // 볼륨은 틱 뒤에 붙들고, 디렉터는 다음 틱에 보일 프리셋을 바꾼다
    SW_EXPECT_TRUE( scene._pDirector->getActivePresetID() == hashed_string( "orbit_indoor" ) );
    scene.overlap( *pVolume, false, *scene._pTarget );
    SW_EXPECT_FALSE( scene.isIndoor() );
    scene.tick();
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
    CameraVolumeScene scene;
    (void)scene.addMeasuredVolume( "Cave" );
    scene._manager.beginPlay();
    scene.tick();
    SW_EXPECT_FALSE( scene.isIndoor() );

    scene.moveTargetAndTick( 1.0f );
    SW_EXPECT_TRUE( scene.isIndoor() );
    scene.moveTargetAndTick( 10.0f );
    SW_EXPECT_FALSE( scene.isIndoor() );
    scene._manager.endPlay();
}

/** @brief [CameraContextVolumeTest] 거리로 재는 활성자가 함께 담는 그룹의 하나여도 겹친 몸처럼 켠다 */
SW_TEST_CASE( CameraContextVolumeTest, MeasuredActivatorInTheGroupTurnsTheContextOn )
{
    CameraVolumeScene scene;
    (void)scene.addMeasuredVolume( "Cave" );
    GameObject* const pPartner = scene._manager.createGameObject( hashed_string( "Partner" ) );
    (void)pPartner->addComponent<SceneComponent>();
    scene._pDirector->setTarget( GameObjectHandle{} );
    scene._pDirector->setGroupTargets( vector<GameObjectHandle>{ pPartner->getHandle(), scene._pTarget->getHandle() } );
    scene._manager.beginPlay();

    scene.moveTargetAndTick( 1.0f );
    SW_EXPECT_TRUE( scene.isIndoor() );
    scene.moveTargetAndTick( 10.0f );
    SW_EXPECT_FALSE( scene.isIndoor() );
    scene._manager.endPlay();
}

/** @brief [CameraContextVolumeTest] 거리로 재는 활성자도 활성자 태그를 지녀야 켠다 */
SW_TEST_CASE( CameraContextVolumeTest, MeasuredActivatorNeedsTheActivatorTag )
{
    CameraVolumeScene                   scene;
    CameraContextVolumeComponent* const pVolume = scene.addMeasuredVolume( "Cave" );
    const TagID activatorTag = "Test.Activator"_tag;
    SW_REQUIRE_TRUE( PropertyTestUtil::write( *pVolume, "_activatorTag", activatorTag ) );
    scene._manager.beginPlay();

    scene.moveTargetAndTick( 1.0f );
    SW_EXPECT_FALSE( scene.isIndoor() );
    scene._pTarget->addTag( activatorTag ); // 안에 선 채 태그가 붙었다
    scene.tick();
    SW_EXPECT_TRUE( scene.isIndoor() );
    scene._manager.endPlay();
}

/** @brief [CameraContextVolumeTest] 진입 동작을 한 번만 하는 볼륨도 거리로 드나들 때마다 상황을 켜고 끈다 */
SW_TEST_CASE( CameraContextVolumeTest, OnceVolumeStillReleasesTheMeasuredActivator )
{
    CameraVolumeScene                   scene;
    CameraContextVolumeComponent* const pVolume = scene.addMeasuredVolume( "Cave" );
    TriggerComponentTestAccess::setOnce( *pVolume, true );
    scene._manager.beginPlay();

    for ( uint32 visit = 0; visit < 2; ++visit )
    {
        scene.moveTargetAndTick( 1.0f );
        SW_EXPECT_TRUE( scene.isIndoor() );
        scene.moveTargetAndTick( 10.0f );
        SW_EXPECT_FALSE( scene.isIndoor() );
    }
    SW_EXPECT_EQUAL( 1, pVolume->getFireCount() );
    scene._manager.endPlay();
}

/** @brief [CameraContextVolumeTest] 같은 상황의 볼륨 둘 안에서 뷰 타깃이 다른 카메라로 옮겨 가면 꺼지고, 그 뒤 대상이 나가도 꺼진 채다 */
SW_TEST_CASE( CameraContextVolumeTest, MovedViewTargetReleasesOverlappingVolumes )
{
    CameraVolumeScene                   scene;
    CameraContextVolumeComponent* const pHall = scene.addVolume( "Hall" );
    CameraContextVolumeComponent* const pRoom = scene.addVolume( "Room" );
    scene._pDirector->getOwner().getComponent<CameraComponent>()->setRole( CameraRole::Custom ); // 뷰 타깃이라서만 화면을 모는 카메라다
    GameObject* const pPlayerView = scene._manager.createGameObject( hashed_string( "PlayerView" ) );
    (void)pPlayerView->addComponent<CameraComponent>();
    CameraManagerComponent* const pCameraManager = pPlayerView->addComponent<CameraManagerComponent>();
    GameObject* const             pOtherCamera   = scene._manager.createGameObject( hashed_string( "OtherCamera" ) );
    (void)pOtherCamera->addComponent<CameraComponent>();
    CameraManagerComponentTestAccess::setViewTarget( *pCameraManager, scene._pDirector->getOwner().getHandle() );
    scene._manager.beginPlay();

    scene.overlap( *pHall, true, *scene._pTarget );
    scene.overlap( *pRoom, true, *scene._pTarget );
    SW_REQUIRE_TRUE( scene.isIndoor() );
    CameraManagerComponentTestAccess::setViewTarget( *pCameraManager, pOtherCamera->getHandle() );
    scene.tick();
    SW_EXPECT_FALSE( scene.isIndoor() );
    scene.overlap( *pHall, false, *scene._pTarget );
    scene.overlap( *pRoom, false, *scene._pTarget );
    SW_EXPECT_FALSE( scene.isIndoor() );
    scene._manager.endPlay();
}

/** @brief [CameraContextVolumeTest] 게임 코드 · 동작이 켠 상황은 같은 이름의 볼륨을 드나들어도 꺼지지 않는다 */
SW_TEST_CASE( CameraContextVolumeTest, LeavingAVolumeKeepsTheContextTurnedOnByCode )
{
    CameraVolumeScene                   scene;
    CameraContextVolumeComponent* const pVolume = scene.addVolume( "Cave" );
    scene._manager.beginPlay();

    SW_REQUIRE_TRUE( scene._pDirector->setContext( hashed_string( "Indoor" ), true ) );
    scene.overlap( *pVolume, true, *scene._pTarget );
    scene.overlap( *pVolume, false, *scene._pTarget );
    SW_EXPECT_TRUE( scene.isIndoor() );
    SW_REQUIRE_TRUE( scene._pDirector->setContext( hashed_string( "Indoor" ), false ) );
    SW_EXPECT_FALSE( scene.isIndoor() );
    scene._manager.endPlay();
}

/** @brief [CameraContextVolumeTest] 붙든 동안 볼륨의 상황 이름이 바뀌면 옛 상황을 놓고 새 상황을 붙든다 */
SW_TEST_CASE( CameraContextVolumeTest, RenamedContextDoesNotLeaveTheOldOneOn )
{
    CameraVolumeScene                   scene;
    CameraContextVolumeComponent* const pVolume = scene.addVolume( "Cave" );
    scene._manager.beginPlay();

    scene.overlap( *pVolume, true, *scene._pTarget );
    SW_REQUIRE_TRUE( scene.isIndoor() );
    pVolume->setContext( hashed_string( "Boss" ) );
    scene.tick();
    SW_EXPECT_FALSE( scene.isIndoor() );
    SW_EXPECT_TRUE( scene._pDirector->isContextActive( hashed_string( "Boss" ) ) );
    scene.overlap( *pVolume, false, *scene._pTarget );
    SW_EXPECT_FALSE( scene._pDirector->isContextActive( hashed_string( "Boss" ) ) );
    scene._manager.endPlay();
}

/** @brief [CameraContextVolumeTest] 안에서 나타난 대상은 `_bIgnoreSpawnInside` 볼륨의 진입 동작만 건너뛰고 상황은 켠다 */
SW_TEST_CASE( CameraContextVolumeTest, IgnoredSpawnInsideStillCountsAsInside )
{
    CameraVolumeScene                   scene;
    CameraContextVolumeComponent* const pVolume = scene.addVolume( "Cave" );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *pVolume, "_bIgnoreSpawnInside", "true" ) );
    scene._manager.beginPlay();
    scene.tick();

    OverlapInfo spawnedInside;
    spawnedInside._pOther              = scene._pTarget;
    spawnedInside._bOtherSpawnedInside = SW_TRUE;
    GameObjectEvents::broadcastOverlap( pVolume->getOwner(), true, spawnedInside );
    scene.tick();
    SW_EXPECT_TRUE( scene.isIndoor() );
    SW_EXPECT_EQUAL( 0, pVolume->getFireCount() );
    scene._manager.endPlay();
}

/** @brief [CameraContextVolumeTest] 대상이 안에 선 채 볼륨 컴포넌트만 껐다 켜면 꺼졌다가, 나갔다 들어오지 않아도 다시 켜진다(실제 물리) */
SW_TEST_CASE( CameraContextVolumeTest, ReenabledComponentFindsTheTargetInside )
{
    CameraVolumeScene                   scene;
    CameraContextVolumeComponent* const pVolume     = scene.addVolume( "Cave" );
    RigidBodyComponent* const           pVolumeBody = test::PhysicsTestBodies::addBox( pVolume->getOwner(), float3{}, float3{ 2.0f, 2.0f, 2.0f }, PhysicsBodyType::Static );
    RigidBodyComponent* const           pTargetBody = test::PhysicsTestBodies::addBox( *scene._pTarget, float3{}, float3{ 0.25f, 0.25f, 0.25f }, PhysicsBodyType::Dynamic );
    SW_REQUIRE_NOT_NULL( pVolumeBody );
    SW_REQUIRE_NOT_NULL( pTargetBody );
    pVolumeBody->setTrigger( true );
    pVolumeBody->setLayer( hashed_string( "Trigger" ) );
    pTargetBody->setGravityFactor( 0.0f );
    scene._manager.beginPlay();
    test::PhysicsTestBodies::runFrames( scene._manager, 3 );
    SW_REQUIRE_TRUE( scene.isIndoor() );

    pVolume->setActive( false );
    test::PhysicsTestBodies::runFrames( scene._manager, 3 );
    SW_EXPECT_FALSE( scene.isIndoor() );
    pVolume->setActive( true );
    test::PhysicsTestBodies::runFrames( scene._manager, 3 );
    SW_EXPECT_TRUE( scene.isIndoor() );
    scene._manager.endPlay();
}

/** @brief [CameraContextVolumeTest] `camera.context` 동작은 대상을 따라가는 화면 카메라의 상황만 켜고 끈다. 따라가지 않는 대상이면 실패다 */
SW_TEST_CASE( CameraContextVolumeTest, ContextActionDrivesTheCameraThatFollowsTheTarget )
{
    CameraVolumeScene       scene;
    TriggerComponent* const pSwitch   = scene._manager.createGameObject( hashed_string( "Switch" ) )->addComponent<TriggerComponent>();
    GameObject* const       pStranger = scene._manager.createGameObject( hashed_string( "Stranger" ) );
    TriggerComponentTestAccess::setOnce( *pSwitch, false );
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
