#include "pch.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처가 엔진 서비스(`AssetPaths`)를 직접 쓴다

#include "Core/File/FileUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/Platform/Input/Device/KeyboardDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"

#include "Game/Framework/Runtime/Character/Camera/CameraDirectorComponent.h"
#include "Game/Framework/Runtime/Character/Camera/CameraManagerComponent.h"
#include "Game/Framework/Runtime/Character/Camera/CameraPose.h"
#include "Game/Framework/Runtime/Character/Camera/CameraSystem.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Platform/Input/InputSubsystemTestAccess.h"
#include "Unit/Engine/Platform/Input/InputTestUtil.h"
#include "Unit/Engine/World/Object/GameObject/GameObjectTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Character/Camera/CameraDirectorComponentTestAccess.h"
#include "Unit/Game/Framework/Runtime/Character/Camera/CameraManagerComponentTestAccess.h"
#include "Unit/Game/Framework/Runtime/Character/Control/ControlSystemTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestCameraSystem )

using namespace sw;

namespace
{
    /** @struct CameraSystemTestAccess @brief `CameraSystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CameraSystemTestAccess
    {
        static constexpr const utf8* kRunFramePass = "runFramePass";

        static void runFramePass( CameraSystem& self, GameObjectManager& manager ) { test::ReflectedMethod<void( GameObjectManager& )>::call( self, kRunFramePass, manager ); }
    };

    // getter 가 없는 칸은 반사로 읽는다. 칸 이름은 여기 한 곳에만 적는다(이름이 바뀌면 `requireCodeProperty` 가 치명 오류로 멈춘다).
    constexpr const utf8* kResolvePendingField = "_bResolvePending";
} // namespace

// CameraSystemTest — 디렉터 · 매니저의 미룬 포즈 계산이 시스템 한 곳에서 풀리는지, 매니저가 레지스트리에 오르는지(nogpu, 물리 없음).

SW_TEST_CASE( CameraSystemTest, SystemRunsRegisteredCameraComponents )
{
    GameObjectManager manager;
    SW_EXPECT_TRUE( CameraSystem::find( manager ) == nullptr );

    GameObject* pRig = manager.createGameObject( hashed_string( "Rig" ) );
    SW_REQUIRE_NOT_NULL( pRig );
    (void)pRig->addComponent<CameraComponent>();
    CameraDirectorComponent* pDirector = pRig->addComponent<CameraDirectorComponent>();
    SW_REQUIRE_NOT_NULL( pDirector );
    SW_REQUIRE_TRUE( CameraSystem::find( manager ) != nullptr ); // 첫 카메라 컴포넌트가 등록될 때 붙는다

    GameObject* pPlayer = manager.createGameObject( hashed_string( "Player" ) );
    SW_REQUIRE_NOT_NULL( pPlayer );
    (void)pPlayer->addComponent<CameraComponent>();
    CameraManagerComponent* pCameraManager = pPlayer->addComponent<CameraManagerComponent>();
    SW_REQUIRE_NOT_NULL( pCameraManager );
    // 매니저는 컴포넌트 레지스트리에 오른다 — 예전에는 오르지 않아 `isViewTarget` 이 늘 false 였다.
    CameraManagerComponentTestAccess::setViewTarget( *pCameraManager, pRig->getHandle() );
    SW_EXPECT_TRUE( CameraManagerComponent::isViewTarget( manager, pRig->getHandle() ) );

    // 틱 밖의 갱신은 바로 푼다 — 시스템에 남길 것이 없다.
    CameraDirectorComponentTestAccess::updateCamera( *pDirector, 0.0f );
    CameraManagerComponentTestAccess::updateCamera( *pCameraManager, 0.0f );
    SW_EXPECT_FALSE( test::ReflectedFieldRead::read<bool>( *pDirector, kResolvePendingField ) );
    SW_EXPECT_FALSE( test::ReflectedFieldRead::read<bool>( *pCameraManager, kResolvePendingField ) );
    CameraSystemTestAccess::runFramePass( *CameraSystem::find( manager ), manager ); // 미룬 것이 없으면 아무것도 하지 않고 지난다
    SW_EXPECT_FALSE( test::ReflectedFieldRead::read<bool>( *pCameraManager, kResolvePendingField ) );
}

/** @brief [CameraSystemTest] 화면 시점을 모는 디렉터(게임 시점 카메라 또는 뷰 타깃)는 씬에 하나다 — 캡처 카메라의 디렉터는 세지 않고, 화면을 모는 것이 둘이면 오류와 nullptr 이다 */
SW_TEST_CASE( CameraSystemTest, ViewDirectorIsUnique )
{
    SW_EXPECT_LOG( "ComponentRegistry.DuplicateUnique" );
    GameObjectManager manager;
    SW_EXPECT_NULL( CameraDirectorComponent::findViewDirector( manager ) );

    GameObject* pGameRig = manager.createGameObject( hashed_string( "GameRig" ) );
    SW_REQUIRE_NOT_NULL( pGameRig );
    pGameRig->addComponent<CameraComponent>()->setRole( CameraRole::Game );
    CameraDirectorComponent* pGameDirector = pGameRig->addComponent<CameraDirectorComponent>();
    SW_REQUIRE_NOT_NULL( pGameDirector );

    GameObject* pCaptureRig = manager.createGameObject( hashed_string( "CaptureRig" ) );
    SW_REQUIRE_NOT_NULL( pCaptureRig );
    pCaptureRig->addComponent<CameraComponent>()->setRole( CameraRole::Capture );
    SW_REQUIRE_NOT_NULL( pCaptureRig->addComponent<CameraDirectorComponent>() );
    SW_EXPECT_TRUE( CameraDirectorComponent::findViewDirector( manager ) == pGameDirector ); // 캡처 카메라는 화면을 몰지 않는다

    GameObject* pSecondRig = manager.createGameObject( hashed_string( "SecondGameRig" ) );
    SW_REQUIRE_NOT_NULL( pSecondRig );
    pSecondRig->addComponent<CameraComponent>()->setRole( CameraRole::Game );
    SW_REQUIRE_NOT_NULL( pSecondRig->addComponent<CameraDirectorComponent>() );
    SW_EXPECT_NULL( CameraDirectorComponent::findViewDirector( manager ) );

    // 분할 화면: 플레이어의 카메라 매니저가 뷰 타깃으로 삼은 디렉터를 고른다 — 디렉터가 여럿이어도 중복이 아니다. 매니저가 없는 플레이어는 없다.
    GameObject* pPlayer = manager.createGameObject( hashed_string( "Player" ) );
    SW_REQUIRE_NOT_NULL( pPlayer );
    pPlayer->addComponent<CameraComponent>()->setRole( CameraRole::Game );
    CameraManagerComponent* pCameraManager = pPlayer->addComponent<CameraManagerComponent>();
    SW_REQUIRE_NOT_NULL( pCameraManager );
    CameraManagerComponentTestAccess::setViewTarget( *pCameraManager, pSecondRig->getHandle() );
    SW_EXPECT_TRUE( CameraDirectorComponent::findViewDirector( manager ) == pSecondRig->getComponent<CameraDirectorComponent>() );
    SW_EXPECT_NULL( CameraDirectorComponent::findViewDirector( manager, 1 ) );
}

/** @brief [CameraSystemTest] 카메라 매니저 없이 디렉터만 있는 씬도 흔들림 채널을 듣는다. 그 카메라를 보는 매니저가 생기면 매니저만 더하고, 플레이가 끝나면 듣지 않는다 */
SW_TEST_CASE( CameraSystemTest, DirectorAloneHearsTheShakeChannel )
{
    GameObjectManager manager;
    GameObject*       pRig    = manager.createGameObject( hashed_string( "Rig" ) );
    CameraComponent*  pCamera = pRig->addComponent<CameraComponent>();
    pCamera->setRole( CameraRole::Game );
    CameraDirectorComponent* pDirector = pRig->addComponent<CameraDirectorComponent>();
    SW_REQUIRE_NOT_NULL( pDirector );
    manager.beginPlay();
    pDirector->viewOverride().request( CameraViewOverride{
        float3{ 0.0f, 2.0f, 0.0f },
        float3{},
        1.0f, 100.0f
    } ); // 켠 시점이 있어야 디렉터가 푼다 — 틱 없이 부르는 동안 요청이 이어진다
    CameraDirectorComponentTestAccess::updateCamera( *pDirector, 0.0f );
    const float3 restPosition = CameraPose::makePoseFromCamera( *pCamera )._position;

    CameraShakeRequest request;
    request._origin    = restPosition;
    request._amplitude = 1.0f;
    request._duration  = Duration::fromSeconds( 1 );
    request._frequency = 30.0f;
    manager.getCameraRegistry().getShakeChannel().broadcast( request );
    CameraDirectorComponentTestAccess::updateCamera( *pDirector, 0.05f );
    SW_EXPECT_TRUE( ( CameraPose::makePoseFromCamera( *pCamera )._position - restPosition ).getLength() > 0.1f );

    GameObject* pPlayer = manager.createGameObject( hashed_string( "Player" ) );
    (void)pPlayer->addComponent<CameraComponent>();
    CameraManagerComponent* pCameraManager = pPlayer->addComponent<CameraManagerComponent>();
    SW_REQUIRE_NOT_NULL( pCameraManager );
    CameraManagerComponentTestAccess::setViewTarget( *pCameraManager, pRig->getHandle() );
    CameraDirectorComponentTestAccess::updateCamera( *pDirector, 0.0f );
    SW_EXPECT_NEAR( 0.0f, ( CameraPose::makePoseFromCamera( *pCamera )._position - restPosition ).getLength(), 1.0e-4f ); // 매니저가 자기 몫으로 더한다

    CameraManagerComponentTestAccess::setViewTarget( *pCameraManager, GameObjectHandle{} );
    GameObjectTestAccess::endPlay( *pRig );
    manager.getCameraRegistry().getShakeChannel().broadcast( request );
    CameraDirectorComponentTestAccess::updateCamera( *pDirector, 0.05f );
    SW_EXPECT_NEAR( 0.0f, ( CameraPose::makePoseFromCamera( *pCamera )._position - restPosition ).getLength(), 1.0e-4f );
}

/** @brief [CameraSystemTest] 상황(조준) 중에 뜬 카메라를 되살려도 고른 프리셋과 켜진 상황이 남는다 — 상황을 끄면 고른 프리셋으로 돌아온다(예전에는 조준 프리셋이 고른 것이 되어 남았다) */
SW_TEST_CASE( CameraSystemTest, SelectedPresetSurvivesRestoreInsideAContext )
{
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "aim.cameras.xml" ), R"(<CameraPresetCatalog>
    <DefaultBlend curve="SmoothStep" duration="0.5"/>
    <Context name="Aim" priority="10" action="Aim"><Map from="orbit" to="orbit_aim"/></Context>
    <Preset id="orbit"><View mode="Orbit" pitch="24.999867" yaw="0" distance="12" offset="0,1.5,0"/></Preset>
    <Preset id="orbit_aim"><View mode="Orbit" pitch="10.000004" yaw="0" distance="4" offset="0,1.5,0"/></Preset>
</CameraPresetCatalog>)" )
                         .has_value() );
    StringBuilder<constant::buffer::kMax512> text;
    text.appendFormat( "<CameraDirectorComponent _catalogPath=\"%#\" _initialPreset=\"orbit\"/>", test::ScopedScratchDomain::makeID( "aim.cameras.xml" ).str() );
    const auto addDirector = [&text]( GameObjectManager& manager )
    {
        GameObject* pRig = manager.createGameObject( hashed_string( "Rig" ) );
        (void)pRig->addComponent<CameraComponent>();
        CameraDirectorComponent* pDirector = pRig->addComponent<CameraDirectorComponent>();
        SW_EXPECT_TRUE( XMLSerializer::deserialize( pDirector, *CameraDirectorComponent::StaticType(), text.view() ).isRead() );
        return pDirector;
    };
    GameObjectManager        manager;
    CameraDirectorComponent* pDirector = addDirector( manager );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pDirector->setContext( hashed_string( "Aim" ), true ) );
    SW_REQUIRE_TRUE( pDirector->getActivePresetID() == hashed_string( "orbit_aim" ) );
    Archive archive;
    StateIO::writeObject( *pDirector, archive );
    vector<uint8> bytes;
    archive.writeData( bytes );

    GameObjectManager        restoredManager;
    CameraDirectorComponent* pRestored = addDirector( restoredManager );
    sw::ComponentStateCodec::restoreComponent( *pRestored, std::move( bytes ) );
    restoredManager.beginPlay();
    SW_EXPECT_TRUE( pRestored->getActivePresetID() == hashed_string( "orbit_aim" ) );
    SW_EXPECT_TRUE( pRestored->getSelectedPresetID() == hashed_string( "orbit" ) );
    SW_EXPECT_TRUE( pRestored->isContextActive( hashed_string( "Aim" ) ) );
    SW_REQUIRE_TRUE( pRestored->setContext( hashed_string( "Aim" ), false ) );
    SW_EXPECT_TRUE( pRestored->getActivePresetID() == hashed_string( "orbit" ) );
    manager.endPlay();
    restoredManager.endPlay();
}

/**
 * @brief [CameraSystemTest] 재생 중에는 카메라 리그가 실제 입력을 읽지 않는다. 조준 키를 누른 채여도 프리셋이 그대로고 상태 해시도 키를 누르지 않은 때와 같다
 * @details 실제 플레이에서는 같은 키가 조준 프리셋을 켠다. 재생 화면은 기록(키가 되살린 카메라)이 정하고, 보는 사람의 조작은 재생 자유 시점이 받는다.
 */
SW_TEST_CASE( CameraSystemTest, PlaybackIgnoresLiveInput )
{
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "aim.cameras.xml" ), R"(<CameraPresetCatalog>
    <DefaultBlend curve="SmoothStep" duration="0.5"/>
    <Context name="Aim" priority="10" action="Aim"><Map from="orbit" to="orbit_aim"/></Context>
    <Preset id="orbit"><View mode="Orbit" pitch="24.999867" yaw="0" distance="12" offset="0,1.5,0"/></Preset>
    <Preset id="orbit_aim"><View mode="Orbit" pitch="10.000004" yaw="0" distance="4" offset="0,1.5,0"/></Preset>
</CameraPresetCatalog>)" )
                         .has_value() );
    StringBuilder<constant::buffer::kMax512> text;
    text.appendFormat( "<CameraDirectorComponent _catalogPath=\"%#\" _initialPreset=\"orbit\"/>", test::ScopedScratchDomain::makeID( "aim.cameras.xml" ).str() );
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    input.getInputMap().editDef()->bind( hashed_string( "Aim" ), Key::F, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );

    GameObjectManager manager;
    GameObject*       pRig = manager.createGameObject( hashed_string( "Rig" ) );
    (void)pRig->addComponent<CameraComponent>();
    CameraDirectorComponent* pDirector = pRig->addComponent<CameraDirectorComponent>();
    SW_REQUIRE_TRUE( XMLSerializer::deserialize( pDirector, *CameraDirectorComponent::StaticType(), text.view() ).isRead() );
    ControlSystem& control = ControlSystem::getOrCreate( manager );
    ControlSystemTestAccess::setInputSubsystem( control, &input );
    manager.beginPlay();
    const auto runFrame = [&]( bool bAimHeld )
    {
        input.getKeyboard()->setKeyDown( Key::F, bAimHeld );
        input.beginFrame( RealSeconds{ 1.0f / 60.0f } );
        CameraDirectorComponentTestAccess::updateCamera( *pDirector, 1.0f / 60.0f );
        input.endFrame();
    };

    const ControlIntentHistory recorded;
    control.setPlaybackHistory( &recorded );
    runFrame( false );
    const uint64 idleHash = ControlSystem::computeStateHash( manager );
    runFrame( true );
    SW_EXPECT_TRUE( pDirector->getActivePresetID() == hashed_string( "orbit" ) );
    SW_EXPECT_EQUAL( idleHash, ControlSystem::computeStateHash( manager ) );

    control.setPlaybackHistory( nullptr ); // 실제 플레이에서는 같은 키가 조준을 켠다
    runFrame( true );
    SW_EXPECT_TRUE( pDirector->getActivePresetID() == hashed_string( "orbit_aim" ) );

    manager.endPlay();
    ControlSystemTestAccess::setInputSubsystem( control, nullptr );
    InputSubsystemTestAccess::shutdown( input );
}

SW_TEST_FILE_END()
