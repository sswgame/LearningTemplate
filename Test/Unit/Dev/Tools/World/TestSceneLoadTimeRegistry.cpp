// SceneLoadTimeRegistryTest — 씬 로드 · 하위 레벨 읽기 시간의 개발 구현이 런타임의 표(`DevCallTable::_sceneLoad`)에 걸려 있고, 실제 로드가 그것을 부르는지(nogpu).
#include "pch.h"

#include "Dev/Tools/World/SceneLoadTimeRegistry.h"

#include "Engine/Base/DevCallTable.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/ISceneLoadListener.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDocument.h"
#include "Engine/World/Scene/SceneSubLevelSubsystem.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/World/Scene/SceneTestNode.h"

SW_TEST_FILE_BEGIN( TestSceneLoadTimeRegistry )

using namespace sw;

/**
 * @brief [SceneLoadTimeRegistryTest] 비동기로 읽어 활성이 된 씬만 걸린 시간이 있고, 바로 만든 씬은 없다(앞 씬의 주소를 다시 써도). 검사가 꺼진 구성에서는 구현이 걸리지 않는다
 * @details 변이: 등록 줄이나 `SceneSubsystem.cpp` · `Scene.cpp` 의 `SW_DEV_CALL` 을 빼면 진다.
 */
SW_TEST_CASE( SceneLoadTimeRegistryTest, AsyncLoadedSceneHasADuration )
{
    SW_EXPECT_EQUAL( build::kDoChecks, DevCallTable::s_table._sceneLoad.get() != nullptr );
    const test::ScopedScratchDomain          domain;
    const test::ScopedDeterministicRunPolicy oneCall{ true }; // 전환을 시간으로 나누지 않는다
    SceneSubsystem                           sceneManager;
    const Scene* const                       pEdit = sceneManager.createEmptyActiveScene( "Edit" );
    SW_REQUIRE_NOT_NULL( pEdit );
    SW_EXPECT_FALSE( SceneLoadTimeRegistry::findSceneLoadDuration( *pEdit ).has_value() );
    SW_REQUIRE_TRUE( sceneManager.saveActiveSceneCopy( domain.makeDiskPath( "next.scene.xml" ) ) );

    const TaskFuture<SceneHandle> travel = sceneManager.loadSceneAsync( test::ScopedScratchDomain::makeID( "next.scene.xml" ).str(), SceneLoadType::Travel );
    SW_REQUIRE_TRUE( travel.isValid() );
    sceneManager.waitForPendingLoad();
    sceneManager.updateTransitions();
    SW_REQUIRE_TRUE( travel.isReady() );
    const Scene* const pLoaded = sceneManager.getActiveScene();
    SW_REQUIRE_NOT_NULL( pLoaded );
    SW_REQUIRE_TRUE( sceneManager.resolveScene( travel.get() ) == pLoaded );
    SW_EXPECT_EQUAL( build::kDoChecks, SceneLoadTimeRegistry::findSceneLoadDuration( *pLoaded ).has_value() );

    const Scene* const pBlank = sceneManager.createEmptyActiveScene( "Blank" );
    SW_REQUIRE_NOT_NULL( pBlank );
    SW_EXPECT_FALSE( SceneLoadTimeRegistry::findSceneLoadDuration( *pBlank ).has_value() );
}

/** @brief [SceneLoadTimeRegistryTest] 시작을 받지 못한 활성은 재지 않는다(로드가 도는 사이에 구현이 걸린 경우) */
SW_TEST_CASE( SceneLoadTimeRegistryTest, ActivationWithoutStartIsIgnored )
{
    const Scene scene{ "Hub" };
    SW_DEV_CALL( _sceneLoad, onSceneActivated( scene ) );
    SW_EXPECT_FALSE( SceneLoadTimeRegistry::findSceneLoadDuration( scene ).has_value() );
}

/** @brief [SceneLoadTimeRegistryTest] 다 지은 하위 레벨만 걸린 시간이 있고, 모두 버리면 사라진다 */
SW_TEST_CASE( SceneLoadTimeRegistryTest, BuiltSubLevelHasADuration )
{
    const test::ScopedScratchDomain          domain;
    const test::ScopedDeterministicRunPolicy finishJobs{ true };
    SceneDocument host{};
    host._name   = "Hub";
    host._bValid = true;
    host._listGameObjectNode.push_back( test::SceneTestNode::make( 1, "Ground", "0,0,0" ) );
    SW_REQUIRE_TRUE( host.save( domain.makeDiskPath( "shop.scene.bin" ), SerializeFormat::Binary ) ); // 같은 내용을 하위 레벨로도 쓴다
    Scene scene{ "Hub" };
    SW_REQUIRE_TRUE( scene.instantiate( host ) );
    SceneSubLevelSubsystem& subLevels = scene.getObjectManager()->getSubsystem<SceneSubLevelSubsystem>();
    SW_REQUIRE_TRUE( subLevels.addSubLevel( scene, "Shop", test::ScopedScratchDomain::makeID( "shop.scene.bin" ).str(), SceneSubLevelSubsystem::Placement{} ) );
    SW_EXPECT_FALSE( SceneLoadTimeRegistry::findSubLevelLoadDuration( subLevels, "Shop" ).has_value() ); // 읽는 중이다

    subLevels.update( GameSeconds{ 0.0f } );
    SW_REQUIRE_EQUAL( 1u, subLevels.getLoadedSubLevelCount() );
    SW_EXPECT_EQUAL( build::kDoChecks, SceneLoadTimeRegistry::findSubLevelLoadDuration( subLevels, "Shop" ).has_value() );
    SW_EXPECT_FALSE( SceneLoadTimeRegistry::findSubLevelLoadDuration( subLevels, "Other" ).has_value() );
    subLevels.endScene();
    SW_EXPECT_FALSE( SceneLoadTimeRegistry::findSubLevelLoadDuration( subLevels, "Shop" ).has_value() );
}

SW_TEST_FILE_END()
