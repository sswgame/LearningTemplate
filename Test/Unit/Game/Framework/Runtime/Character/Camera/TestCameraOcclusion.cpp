#include "pch.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처가 엔진 서비스(`AssetPaths`)를 직접 쓴다

#include "Core/File/FileUtil.h"
#include "Core/Math/Ray.h"
#include "Core/String/StringBuilder.h"

#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/SceneViewSet.h"

#include "Game/Framework/Runtime/Character/Camera/CameraDirectorComponent.h"
#include "Game/Framework/Runtime/Character/Camera/CameraManagerComponent.h"
#include "Game/Framework/Runtime/Character/Camera/CameraOcclusionFader.h"
#include "Game/Framework/Runtime/Character/Camera/CameraPose.h"
#include "Game/Framework/Runtime/Character/Camera/CameraPresetCatalog.h"
#include "Game/Framework/Runtime/Character/Camera/ICameraCollisionProbe.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Game/Framework/Runtime/Character/Camera/CameraDirectorComponentTestAccess.h"
#include "Unit/Game/Framework/Runtime/Character/Camera/CameraManagerComponentTestAccess.h"

SW_TEST_FILE_BEGIN( TestCameraOcclusion )

using namespace sw;

// CameraOcclusionTest — 카메라 가림(`<Occlusion>`)의 프리셋 읽기, 페이드 상태, 디렉터가 메시 · 카메라에 쓰는 값(nogpu, 물리 없음 — 가린 물체는 가짜 질의가 준다).

namespace CameraOcclusionTestUtil
{
    /** @brief 가린 물체 하나를 늘 돌려주는 질의입니다. 암은 막지 않는다. */
    class FixedOccluderProbe final : public ICameraCollisionProbe
    {
    public:
        uint64 _objectID{ 0 };

        bool sweepSphere( const float3&, const float3&, float32, const vector<hashed_string>&, float32& ) const override { return false; }
        void collectOccluders( const float3&, const float3&, float32, const vector<hashed_string>&, vector<uint64>& inoutListObjectID ) const override
        {
            if ( _objectID != 0 )
                inoutListObjectID.push_back( _objectID );
        }
    };

    CameraOcclusionDef makeFadeDef( CameraOcclusionMode mode )
    {
        CameraOcclusionDef def;
        def._mode    = mode;
        def._opacity = 0.25f;
        def._fade    = Duration::fromSeconds( 0.5 );
        return def;
    }
} // namespace CameraOcclusionTestUtil

/** @brief [CameraOcclusionTest] `<Occlusion>` 은 mode 를 적지 않으면 Fade 이고, 레이어(layers)가 없으면 오류이고 카탈로그를 파일째 거절한다(스프링 암과 같은 규칙) */
SW_TEST_CASE( CameraOcclusionTest, PresetReadsModeAndNeedsLayers )
{
    SW_EXPECT_LOG( "CameraPreset.OcclusionNeedsLayers" );
    SW_EXPECT_LOG( "CameraPreset.PresetInvalidFieldsSkipped" );
    CameraPresetCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<CameraPresetCatalog>
    <Preset id="bare">
        <View mode="ThirdPerson" distance="4" offset="0.5,1.6,0"/>
        <Occlusion/>
    </Preset>
</CameraPresetCatalog>)",
                                                   "test.cameras.xml" ) );
    SW_EXPECT_TRUE( catalog.isEmpty() );

    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<CameraPresetCatalog>
    <Preset id="fade">
        <View mode="ThirdPerson" distance="4" offset="0.5,1.6,0"/>
        <Occlusion layers="Static" opacity="0.3" fade="0.2"/>
    </Preset>
    <Preset id="hole">
        <View mode="ThirdPerson" distance="4" offset="0.5,1.6,0"/>
        <Occlusion mode="Hole" layers="Static,Default" holeRadius="0.25" holeSoftness="0.05"/>
    </Preset>
    <Preset id="plain">
        <View mode="ThirdPerson" distance="4" offset="0.5,1.6,0"/>
    </Preset>
</CameraPresetCatalog>)",
                                                   "test.cameras.xml" ) );
    const CameraPresetDef* pHole = catalog.find( hashed_string( "hole" ) );
    SW_REQUIRE_NOT_NULL( pHole );
    SW_EXPECT_TRUE( pHole->_occlusion._mode == CameraOcclusionMode::Hole );
    SW_EXPECT_EQUAL( size_t( 2 ), pHole->_occlusion._listLayer.size() );
    SW_EXPECT_NEAR( 0.25f, pHole->_occlusion._holeRadius, 1.0e-6f );
    const CameraPresetDef* pFade = catalog.find( hashed_string( "fade" ) );
    SW_REQUIRE_NOT_NULL( pFade );
    SW_EXPECT_TRUE( pFade->_occlusion._mode == CameraOcclusionMode::Fade );
    SW_EXPECT_NEAR( 0.2f, pFade->_occlusion._fade.toSecondsFloat32(), 1.0e-6f );
    // id 는 "none" 으로 쓰지 않는다 — 이름 형식에서 None 은 빈 이름이라 필수 id 가 빠진 것으로 읽힌다.
    const CameraPresetDef* pPlain = catalog.find( hashed_string( "plain" ) );
    SW_REQUIRE_NOT_NULL( pPlain );
    SW_EXPECT_TRUE( pPlain->_occlusion._mode == CameraOcclusionMode::None );
}

/** @brief [CameraOcclusionTest] 근접 디더는 적은 거리에서 시작해 절반 거리에서 다 지우고, 0 이면 끈다 */
SW_TEST_CASE( CameraOcclusionTest, NearFadeRampsFromFullToHalfDistance )
{
    CameraOcclusionDef def;
    SW_EXPECT_NEAR( 1.0f, def.computeNearOpacity( 0.01f ), 1.0e-6f ); // 기본은 끔
    def._nearFadeDistance = 2.0f;
    SW_EXPECT_NEAR( 1.0f, def.computeNearOpacity( 2.5f ), 1.0e-6f );
    SW_EXPECT_NEAR( 0.5f, def.computeNearOpacity( 1.5f ), 1.0e-6f );
    SW_EXPECT_NEAR( 0.0f, def.computeNearOpacity( 0.5f ), 1.0e-6f );
}

/** @brief [CameraOcclusionTest] 가리면 fade 동안 opacity 까지 곧게 내려가고, 비키면 같은 시간에 1 로 돌아온 뒤 한 걸음 더 남았다가 빠진다 */
SW_TEST_CASE( CameraOcclusionTest, FaderFadesInAndOutOverItsDuration )
{
    const CameraOcclusionDef def = CameraOcclusionTestUtil::makeFadeDef( CameraOcclusionMode::Fade );
    const vector<uint64>     listWall{ 7u };
    const vector<uint64>     listClear{};
    CameraOcclusionFader     fader;
    fader.step( def, listWall, 0.25f ); // 0.75 의 절반을 내려갔다
    SW_EXPECT_NEAR( 0.625f, fader.findOpacity( 7u ), 1.0e-5f );
    SW_EXPECT_TRUE( fader.makeFade( fader.getOccluders()[0] )._mode == CameraOcclusionMode::Fade );
    const uint32 enteredVersion = fader.getSetVersion();
    SW_EXPECT_NOT_EQUAL( uint32( 0 ), enteredVersion ); // 들어온 물체가 집합 번호를 올린다
    fader.step( def, listWall, 1.0f );
    SW_EXPECT_NEAR( 0.25f, fader.findOpacity( 7u ), 1.0e-5f ); // 바닥에서 멈춘다
    SW_EXPECT_EQUAL( enteredVersion, fader.getSetVersion() );  // 집합이 그대로면 번호도 그대로다(디렉터가 계층을 다시 걷지 않는다)

    fader.step( def, listClear, 0.25f );
    SW_EXPECT_NEAR( 0.625f, fader.findOpacity( 7u ), 1.0e-5f );
    fader.step( def, listClear, 1.0f );
    SW_REQUIRE_EQUAL( size_t( 1 ), fader.getOccluders().size() ); // 1 로 돌아온 걸음에는 남아 부르는 쪽이 1 을 쓴다
    SW_EXPECT_TRUE( fader.makeFade( fader.getOccluders()[0] )._mode == CameraOcclusionMode::None );
    fader.step( def, listClear, 0.0f );
    SW_EXPECT_TRUE( fader.getOccluders().empty() );
    SW_EXPECT_NOT_EQUAL( enteredVersion, fader.getSetVersion() );
}

/** @brief [CameraOcclusionTest] 방식이 None 인 프리셋으로 바뀌면 새로 가린 물체는 받지 않고, 흐린 물체는 지난 방식(Hole)으로 돌아온다. 시간이 0 이면 바로 끝 값이다 */
SW_TEST_CASE( CameraOcclusionTest, FaderDrainsWhenThePresetTurnsOff )
{
    CameraOcclusionDef hole = CameraOcclusionTestUtil::makeFadeDef( CameraOcclusionMode::Hole );
    hole._fade              = Duration::zero();
    CameraOcclusionFader fader;
    fader.step( hole, vector<uint64>{ 3u, 3u, 4u }, 0.0f ); // 같은 id 는 한 번
    SW_EXPECT_EQUAL( size_t( 2 ), fader.getOccluders().size() );
    SW_EXPECT_NEAR( 0.25f, fader.findOpacity( 3u ), 1.0e-6f );

    CameraOcclusionDef none = CameraOcclusionTestUtil::makeFadeDef( CameraOcclusionMode::None );
    fader.step( none, vector<uint64>{ 5u }, 0.25f );
    SW_EXPECT_NEAR( 1.0f, fader.findOpacity( 5u ), 1.0e-6f ); // 받지 않았다
    SW_EXPECT_NEAR( 0.625f, fader.findOpacity( 3u ), 1.0e-5f );
    SW_EXPECT_TRUE( fader.getMode() == CameraOcclusionMode::Hole );
}

/** @brief [CameraOcclusionTest] 화면 점은 화면 광선의 역이다 — 광선 위의 점은 같은 화면 점으로 돌아오고, 원근 카메라 뒤의 점은 false 다 */
SW_TEST_CASE( CameraOcclusionTest, ScreenPointInvertsTheScreenRay )
{
    CameraPose pose;
    pose._position     = float3{ 1.0f, 2.0f, -3.0f };
    pose._rotation     = quaternion::makeFromYawPitchRoll( 0.4f, 0.2f, 0.0f );
    pose._fieldOfViewY = 1.0f;
    const float2 mouse{ 0.3f, 0.7f };
    const Ray    ray = CameraPose::computeScreenRay( pose, 16.0f / 9.0f, mouse );
    float2       screen{};
    SW_REQUIRE_TRUE( CameraPose::tryComputeScreenPoint( pose, 16.0f / 9.0f, ray.getPoint( 5.0f ), screen ) );
    SW_EXPECT_NEAR( mouse._x, screen._x, 1.0e-4f );
    SW_EXPECT_NEAR( mouse._y, screen._y, 1.0e-4f );
    SW_EXPECT_FALSE( CameraPose::tryComputeScreenPoint( pose, 16.0f / 9.0f, pose._position - ray._direction, screen ) );

    pose._bOrthographic = SW_TRUE;
    pose._orthoHeight   = 6.0f;
    const Ray orthoRay  = CameraPose::computeScreenRay( pose, 2.0f, mouse );
    SW_REQUIRE_TRUE( CameraPose::tryComputeScreenPoint( pose, 2.0f, orthoRay.getPoint( 3.0f ), screen ) );
    SW_EXPECT_NEAR( mouse._x, screen._x, 1.0e-4f );
    SW_EXPECT_NEAR( mouse._y, screen._y, 1.0e-4f );
}

/**
 * @brief [CameraOcclusionTest] 디렉터는 가린 물체의 메시에 페이드 값을 프레임마다 쓰고, 구멍 방식이면 카메라에 대상 둘레 원을 건다. 비키면 되돌리고 원을 뗀다.
 * @details 가린 물체는 가짜 질의가 준다(물리는 시나리오가 본다). 시간은 updateCamera 의 경과로만 흐른다 — 벽시계를 기다리지 않는다.
 */
SW_TEST_CASE( CameraOcclusionTest, DirectorFadesOccludingMeshesAndSetsTheHole )
{
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "occlusion.cameras.xml" ), R"(<CameraPresetCatalog>
    <Preset id="shoulder">
        <View mode="ThirdPerson" distance="4" offset="0.5,1.6,0"/>
        <Occlusion mode="Hole" layers="Static" opacity="0" fade="0.5" holeRadius="0.2" holeSoftness="0.05"/>
    </Preset>
</CameraPresetCatalog>)" )
                         .has_value() );
    StringBuilder<constant::buffer::kMax512> text;
    text.appendFormat( "<CameraDirectorComponent _catalogPath=\"%#\" _initialPreset=\"shoulder\"/>", test::ScopedScratchDomain::makeID( "occlusion.cameras.xml" ).str() );

    GameObjectManager manager;
    GameObject*       pPlayer = manager.createGameObject( hashed_string( "Player" ) );
    GameObject*       pWall   = manager.createGameObject( hashed_string( "Wall" ) );
    GameObject*       pRig    = manager.createGameObject( hashed_string( "Rig" ) );
    SW_REQUIRE_NOT_NULL( pPlayer );
    SW_REQUIRE_NOT_NULL( pWall );
    SW_REQUIRE_NOT_NULL( pRig );
    GameObject* pTrim = manager.createGameObject( hashed_string( "WallTrim" ) ); // 벽의 자식(장식) — 질의는 벽만 준다
    SW_REQUIRE_NOT_NULL( pTrim );
    MeshComponent*   pWallMesh = pWall->addComponent<MeshComponent>();
    MeshComponent*   pTrimMesh = pTrim->addComponent<MeshComponent>();
    CameraComponent* pCamera   = pRig->addComponent<CameraComponent>();
    SW_REQUIRE_NOT_NULL( pWallMesh );
    SW_REQUIRE_NOT_NULL( pTrimMesh );
    SW_REQUIRE_NOT_NULL( pCamera );
    SW_REQUIRE_TRUE( pTrim->attachToParent( pWall ) );
    CameraDirectorComponent* pDirector = pRig->addComponent<CameraDirectorComponent>();
    SW_REQUIRE_NOT_NULL( pDirector );
    SW_REQUIRE_TRUE( XMLSerializer::deserialize( pDirector, *CameraDirectorComponent::StaticType(), text.view() ).isRead() );
    pDirector->setTarget( pPlayer->getHandle() );
    pDirector->setInputEnabled( false );
    CameraOcclusionTestUtil::FixedOccluderProbe probe;
    pDirector->setCollisionProbe( &probe );
    // 화면은 디렉터 카메라를 뷰 타깃으로 따라가는 카메라 매니저의 카메라가 그린다(사격장 장면의 PlayerCamera → ViewCamera).
    GameObject* pScreen = manager.createGameObject( hashed_string( "Screen" ) );
    SW_REQUIRE_NOT_NULL( pScreen );
    CameraComponent*        pScreenCamera  = pScreen->addComponent<CameraComponent>();
    CameraManagerComponent* pCameraManager = pScreen->addComponent<CameraManagerComponent>();
    SW_REQUIRE_NOT_NULL( pScreenCamera );
    SW_REQUIRE_NOT_NULL( pCameraManager );
    CameraManagerComponentTestAccess::setViewTarget( *pCameraManager, pRig->getHandle() );
    manager.beginPlay();

    probe._objectID = pWall->getObjectID();
    CameraDirectorComponentTestAccess::updateCamera( *pDirector, 0.25f );
    CameraManagerComponentTestAccess::updateCamera( *pCameraManager, 0.0f );
    SW_EXPECT_NEAR( 0.5f, pWallMesh->getCameraFade()._opacity, 1.0e-4f );
    SW_EXPECT_TRUE( pWallMesh->getCameraFade()._mode == CameraOcclusionMode::Hole );
    SW_EXPECT_TRUE( pTrimMesh->getCameraFade() == pWallMesh->getCameraFade() ); // 자식 계층도 같은 값이다
    SW_EXPECT_NEAR( 0.2f, pCamera->getOcclusionHole()._z, 1.0e-6f );
    SW_EXPECT_TRUE( pCamera->getOcclusionHole()._x > 0.0f && pCamera->getOcclusionHole()._x < 1.0f ); // 대상은 화면 안이다
    SW_EXPECT_NEAR( 0.2f, pScreenCamera->getOcclusionHole()._z, 1.0e-6f );                            // 그리는 카메라에도 같은 원이 간다
    SW_EXPECT_NEAR( pCamera->getOcclusionHole()._x, pScreenCamera->getOcclusionHole()._x, 1.0e-6f );
    CameraDirectorComponentTestAccess::updateCamera( *pDirector, 0.5f );
    SW_EXPECT_NEAR( 0.0f, pDirector->occlusion().getFader().findOpacity( pWall->getObjectID() ), 1.0e-4f );

    probe._objectID = 0;
    CameraDirectorComponentTestAccess::updateCamera( *pDirector, 0.5f );
    SW_EXPECT_FALSE( pWallMesh->getCameraFade().isActive() );
    SW_EXPECT_FALSE( pTrimMesh->getCameraFade().isActive() );
    CameraDirectorComponentTestAccess::updateCamera( *pDirector, 0.0f );
    CameraManagerComponentTestAccess::updateCamera( *pCameraManager, 0.0f );
    SW_EXPECT_TRUE( pDirector->occlusion().getFader().getOccluders().empty() );
    SW_EXPECT_NEAR( 0.0f, pCamera->getOcclusionHole()._z, 1.0e-6f ); // 흐린 물체가 없으면 원을 뗀다
    SW_EXPECT_NEAR( 0.0f, pScreenCamera->getOcclusionHole()._z, 1.0e-6f );
    manager.endPlay();
}

/** @brief [CameraOcclusionTest] 디렉터는 카메라가 가까우면 대상과 자식의 메시를 디더로 흐리고, 끝나면 되돌린다 */
SW_TEST_CASE( CameraOcclusionTest, DirectorDithersTheTargetWhenTheCameraIsNear )
{
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "near.cameras.xml" ), R"(<CameraPresetCatalog>
    <Preset id="close">
        <View mode="ThirdPerson" distance="1"/>
        <Occlusion mode="None" layers="Static" nearFadeDistance="100"/>
    </Preset>
</CameraPresetCatalog>)" )
                         .has_value() );
    StringBuilder<constant::buffer::kMax512> text;
    text.appendFormat( "<CameraDirectorComponent _catalogPath=\"%#\" _initialPreset=\"close\"/>", test::ScopedScratchDomain::makeID( "near.cameras.xml" ).str() );

    GameObjectManager manager;
    GameObject*       pHero = manager.createGameObject( hashed_string( "Hero" ) );
    GameObject*       pPart = manager.createGameObject( hashed_string( "Part" ) );
    GameObject*       pRig  = manager.createGameObject( hashed_string( "Rig" ) );
    SW_REQUIRE_NOT_NULL( pHero );
    SW_REQUIRE_NOT_NULL( pPart );
    SW_REQUIRE_NOT_NULL( pRig );
    MeshComponent* pHeroMesh = pHero->addComponent<MeshComponent>();
    MeshComponent* pPartMesh = pPart->addComponent<MeshComponent>();
    SW_REQUIRE_NOT_NULL( pHeroMesh );
    SW_REQUIRE_NOT_NULL( pPartMesh );
    SW_REQUIRE_TRUE( pPart->attachToParent( pHero ) );
    SW_REQUIRE_NOT_NULL( pRig->addComponent<CameraComponent>() );
    CameraDirectorComponent* pDirector = pRig->addComponent<CameraDirectorComponent>();
    SW_REQUIRE_NOT_NULL( pDirector );
    SW_REQUIRE_TRUE( XMLSerializer::deserialize( pDirector, *CameraDirectorComponent::StaticType(), text.view() ).isRead() );
    pDirector->setTarget( pHero->getHandle() );
    pDirector->setInputEnabled( false );
    manager.beginPlay();

    CameraDirectorComponentTestAccess::updateCamera( *pDirector, 0.1f );
    SW_EXPECT_NEAR( 0.0f, pHeroMesh->getCameraFade()._opacity, 1.0e-4f );
    SW_EXPECT_TRUE( pPartMesh->getCameraFade() == pHeroMesh->getCameraFade() );
    manager.endPlay();
    SW_EXPECT_FALSE( pHeroMesh->getCameraFade().isActive() );
    SW_EXPECT_FALSE( pPartMesh->getCameraFade().isActive() );
}

/**
 * @brief [CameraHeadHiddenTest] 1인칭 · 머리를 감추는 프리셋의 디렉터는 대상의 메시에 알리고, 시점 · 대상이 바뀌거나 끝나면 되돌린다. 화면이 아닌 카메라는 알리지 않는다
 * @details 변이: 프리셋 표시를 보지 않으면 face 단언이, 앞 대상을 되돌리지 않으면 대상 바꾸기 단언이, 화면 여부를 보지 않으면 다른 화면 카메라 단언이, 끝에서 되돌리지 않으면 마지막 단언이 진다.
 */
SW_TEST_CASE( CameraHeadHiddenTest, DirectorTellsItsTargetAndRevertsIt )
{
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "head.cameras.xml" ), R"(<CameraPresetCatalog>
    <Preset id="eye"><View mode="FirstPerson"/></Preset>
    <Preset id="shoulder"><View mode="ThirdPerson" distance="3"/></Preset>
    <Preset id="face"><View mode="ThirdPerson" distance="1" hideTargetHead="true"/></Preset>
</CameraPresetCatalog>)" )
                         .has_value() );
    StringBuilder<constant::buffer::kMax512> text;
    text.appendFormat( "<CameraDirectorComponent _catalogPath=\"%#\" _initialPreset=\"shoulder\"/>", test::ScopedScratchDomain::makeID( "head.cameras.xml" ).str() );

    GameObjectManager manager;
    GameObject*       pHero  = manager.createGameObject( hashed_string( "Hero" ) );
    GameObject*       pOther = manager.createGameObject( hashed_string( "Other" ) );
    GameObject*       pRig   = manager.createGameObject( hashed_string( "Rig" ) );
    SW_REQUIRE_NOT_NULL( pHero );
    SW_REQUIRE_NOT_NULL( pOther );
    SW_REQUIRE_NOT_NULL( pRig );
    MeshComponent* pHeroMesh  = pHero->addComponent<MeshComponent>();
    MeshComponent* pOtherMesh = pOther->addComponent<MeshComponent>();
    SW_REQUIRE_NOT_NULL( pHeroMesh );
    SW_REQUIRE_NOT_NULL( pOtherMesh );
    SW_REQUIRE_NOT_NULL( pRig->addComponent<CameraComponent>() );
    CameraDirectorComponent* pDirector = pRig->addComponent<CameraDirectorComponent>();
    SW_REQUIRE_NOT_NULL( pDirector );
    SW_REQUIRE_TRUE( XMLSerializer::deserialize( pDirector, *CameraDirectorComponent::StaticType(), text.view() ).isRead() );
    pDirector->setTarget( pHero->getHandle() );
    pDirector->setInputEnabled( false );
    manager.beginPlay();
    SW_EXPECT_FALSE( pHeroMesh->isFirstPersonView() );

    SW_REQUIRE_TRUE( pDirector->activatePreset( hashed_string( "eye" ) ) );
    CameraDirectorComponentTestAccess::updateCamera( *pDirector, 0.0f );
    SW_EXPECT_TRUE( pHeroMesh->isFirstPersonView() );
    pDirector->setTarget( pOther->getHandle() );
    CameraDirectorComponentTestAccess::updateCamera( *pDirector, 0.0f );
    SW_EXPECT_FALSE( pHeroMesh->isFirstPersonView() );
    SW_EXPECT_TRUE( pOtherMesh->isFirstPersonView() );
    SW_REQUIRE_TRUE( pDirector->activatePreset( hashed_string( "shoulder" ) ) );
    CameraDirectorComponentTestAccess::updateCamera( *pDirector, 0.0f );
    SW_EXPECT_FALSE( pOtherMesh->isFirstPersonView() );
    SW_REQUIRE_TRUE( pDirector->activatePreset( hashed_string( "face" ) ) );
    CameraDirectorComponentTestAccess::updateCamera( *pDirector, 0.0f );
    SW_EXPECT_TRUE( pOtherMesh->isFirstPersonView() );

    // 다른 카메라가 화면이면(CCTV 처럼) 대상의 머리는 남는다.
    GameObject* pScreen = manager.createGameObject( hashed_string( "Screen" ) );
    SW_REQUIRE_NOT_NULL( pScreen );
    CameraComponent* pScreenCamera = pScreen->addComponent<CameraComponent>();
    SW_REQUIRE_NOT_NULL( pScreenCamera );
    manager.mergePendingAdds();
    manager.getViews().collect( pScreenCamera );
    CameraDirectorComponentTestAccess::updateCamera( *pDirector, 0.0f );
    SW_EXPECT_FALSE( pOtherMesh->isFirstPersonView() );
    // 매니저가 이 카메라를 따라가도 화면이 다른 카메라(시퀀서 컷)면 남는다. 그 매니저의 카메라가 화면이면 감춘다.
    GameObject* pPlayerScreen = manager.createGameObject( hashed_string( "PlayerScreen" ) );
    SW_REQUIRE_NOT_NULL( pPlayerScreen );
    CameraComponent*        pPlayerCamera  = pPlayerScreen->addComponent<CameraComponent>();
    CameraManagerComponent* pCameraManager = pPlayerScreen->addComponent<CameraManagerComponent>();
    SW_REQUIRE_NOT_NULL( pPlayerCamera );
    SW_REQUIRE_NOT_NULL( pCameraManager );
    manager.mergePendingAdds();
    CameraManagerComponentTestAccess::setViewTarget( *pCameraManager, pRig->getHandle() );
    CameraDirectorComponentTestAccess::updateCamera( *pDirector, 0.0f );
    SW_EXPECT_FALSE( pOtherMesh->isFirstPersonView() );
    manager.getViews().collect( pPlayerCamera );
    CameraDirectorComponentTestAccess::updateCamera( *pDirector, 0.0f );
    SW_EXPECT_TRUE( pOtherMesh->isFirstPersonView() );
    manager.getViews().collect( pDirector->getOwner().getComponent<CameraComponent>() );
    CameraDirectorComponentTestAccess::updateCamera( *pDirector, 0.0f );
    SW_EXPECT_TRUE( pOtherMesh->isFirstPersonView() );
    manager.endPlay();
    SW_EXPECT_FALSE( pOtherMesh->isFirstPersonView() );
}

SW_TEST_FILE_END()
