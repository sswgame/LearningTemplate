// ScenePersistentObjectsTest — 씬 전환을 넘는 오브젝트(`SceneSubsystem::markPersistent`): PROPERTY 밖 상태와 절대 자리를 옮기고 파생 자식은 옮기지 않으며,
// 스트리밍 셀이 내려가도 남고, 데이터에 적은 것은 시작할 때 표시되며, 게임이 끝나면 다음 게임으로 옮기지 않는다.
#include "pch.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDocument.h"
#include "Engine/World/Scene/Streaming/SceneStreamingSubsystem.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/PropertyTestUtil.h"
#include "Unit/Engine/World/Object/Component/ScopedSceneStateRegistration.h"
#include "Unit/Engine/World/Object/GameObject/ObjectDestructionTestAccess.h"
#include "Unit/Engine/World/Scene/SceneTestNode.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestScenePersistentObjects )

using namespace sw;

namespace
{
    /** @struct SceneSubsystemTestAccess @brief `SceneSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SceneSubsystemTestAccess
    {
        static constexpr const utf8* kIsPersistent = "isPersistent";

        static bool isPersistent( const SceneSubsystem& self, const GameObject* pObject ) { return test::ReflectedMethod<bool( const GameObject* )>::call( self, kIsPersistent, pObject ); }
    };

    struct ScenePersistentObjectsTestUtil
    {
        /** @brief 셀 (0,0) 에 씬 오브젝트 하나(파일 id 1, 자리 2,0,5)인 스트리밍 문서입니다. 셀 한 변 10 m, 로딩 반경 6 m. */
        static SceneDocument makeStreamedDocument()
        {
            SceneDocument doc{};
            doc._name                                        = "Streamed";
            doc._sceneSettings._bStreaming                   = true;
            doc._sceneSettings._cellGrid._cellSize           = 10.0f;
            doc._sceneSettings._cellGrid._loadingRadius      = 6.0f;
            doc._sceneSettings._unloadMargin                 = 0.0f;
            doc._sceneSettings._maxCellLoadsPerFrame         = 4;
            doc._sceneSettings._addToWorldBudgetMicroseconds = 1'000'000'000u;
            doc._bValid                                      = true;
            SceneDocument::StreamingCell cell{};
            cell._cell = StreamingCellCoord{ 0, 0 };
            cell._listGameObjectNode.push_back( test::SceneTestNode::make( 1, "Music", "2,0,5" ) );
            doc._listStreamingCell.push_back( std::move( cell ) );
            return doc;
        }

        static void streamAround( Scene& scene, const float3& position )
        {
            SceneStreamingSubsystem& streaming = scene.getObjectManager()->getSubsystem<SceneStreamingSubsystem>();
            const StreamingSource    source{ position, streaming.getHostGrid().getLoadingRadius(), Priority::Normal };
            SW_EXPECT_TRUE( streaming.setExternalSources( span<const StreamingSource>( &source, 1 ) ) );
            streaming.update( GameSeconds{ 0.0f } );
            scene.getObjectManager()->mergePendingAdds();
            scene.getObjectManager()->processDeferredDestruction( ObjectDestructionTestAccess::getKey() );
        }
    };
    using Util = ScenePersistentObjectsTestUtil;
} // namespace

/** @brief [ScenePersistentObjectsTest] 옮겨 심은 오브젝트는 같은 id · 같은 절대 자리로 서고 PROPERTY 밖 상태를 돌려받으며, 파생 자식은 옮기지 않는다 */
SW_TEST_CASE( ScenePersistentObjectsTest, CarryKeepsStateAndAbsolutePlace )
{
    const test::ScopedSceneStateRegistration codec;
    SceneSubsystem                           sceneManager;
    Scene* const                             pFrom = sceneManager.createEmptyActiveScene( "From" );
    SW_REQUIRE_TRUE( pFrom != nullptr );
    GameObject* const     pRoot      = pFrom->getObjectManager()->createGameObject( hashed_string( "Keeper" ) );
    SceneComponent* const pRootScene = pRoot->addComponent<SceneComponent>();
    GameObject* const     pPart      = pFrom->getObjectManager()->createGameObject( hashed_string( "KeeperPart" ) );
    SceneComponent* const pPartScene = pPart->addComponent<SceneComponent>();
    SW_REQUIRE_TRUE( pPartScene->attachToComponent( pRootScene ) );
    pPart->setTransient( true );
    pRootScene->setLocalPosition( float3{ 10.0f, 0.0f, 3.0f } );
    pFrom->getObjectManager()->mergePendingAdds();
    pFrom->getObjectManager()->flushSceneTransforms();
    SW_REQUIRE_TRUE( pFrom->shiftWorldOrigin( double3{ 1000.0, 0.0, 0.0 } ) );
    SW_EXPECT_NEAR( -990.0f, pRootScene->getLocalPosition()._x, 0.01f );

    sceneManager.setScenePlaying( true );
    sceneManager.markPersistent( pRoot );
    const uint64 rootID = pRoot->getObjectID();
    const uint64 partID = pPart->getObjectID();
    Scene* const pTo    = sceneManager.createEmptyActiveScene( "To" );
    SW_REQUIRE_TRUE( pTo != nullptr );

    const GameObject* const pCarried = pTo->getObjectManager()->findGameObjectByID( rootID );
    SW_REQUIRE_TRUE( pCarried != nullptr );
    SW_EXPECT_NEAR( 10.0f, pCarried->getPrimarySceneComponent()->getLocalPosition()._x, 0.01f );                                                 // 들어온 씬의 원점은 0 이다
    SW_EXPECT_TRUE( ( test::ScopedSceneStateRegistration::s_listRestored == vector<uint8>{ test::ScopedSceneStateRegistration::kStateByte } ) ); // 한 번, 뜬 값 그대로 되돌렸다
    SW_EXPECT_TRUE( pTo->getObjectManager()->findGameObjectByID( partID ) == nullptr );
    sceneManager.setScenePlaying( false );
}

/** @brief [ScenePersistentObjectsTest] 셀에 든 오브젝트를 표시하면 셀이 내려가도 같은 오브젝트로 남는다 */
SW_TEST_CASE( ScenePersistentObjectsTest, MarkedObjectStaysWhenItsCellUnloads )
{
    SceneSubsystem sceneManager;
    Scene* const   pScene = sceneManager.createEmptyActiveScene( "Streamed" );
    SW_REQUIRE_TRUE( pScene != nullptr && pScene->instantiate( Util::makeStreamedDocument() ) );
    Util::streamAround( *pScene, float3{ 2.0f, 0.0f, 5.0f } );
    GameObject* const pMusic = pScene->getObjectManager()->findGameObjectByName( hashed_string( "Music" ) );
    SW_REQUIRE_TRUE( pMusic != nullptr );
    const uint64 musicID = pMusic->getObjectID();

    sceneManager.setScenePlaying( true );
    sceneManager.markPersistent( pMusic );
    Util::streamAround( *pScene, float3{ 500.0f, 0.0f, 5.0f } );
    SW_EXPECT_EQUAL( 0u, pScene->getObjectManager()->getSubsystem<SceneStreamingSubsystem>().getHostGrid().getLoadedCellCount() );
    const GameObject* pLeft = pScene->getObjectManager()->findGameObjectByID( musicID );
    SW_EXPECT_TRUE( pLeft != nullptr && pLeft->isPendingDestroy() == false );

    // 다시 오른 셀이 같은 씬 오브젝트를 또 세우지 않는다.
    Util::streamAround( *pScene, float3{ 2.0f, 0.0f, 5.0f } );
    vector<GameObject*> listMusic;
    pScene->getObjectManager()->collectGameObjectsByBaseName( "Music", listMusic );
    SW_EXPECT_EQUAL( size_t{ 1 }, listMusic.size() );
    sceneManager.setScenePlaying( false );
}

/** @brief [ScenePersistentObjectsTest] 데이터에 적은 오브젝트(`_bPersistAcrossScenes`)는 플레이가 시작할 때 · 플레이 중에 세워 시작할 때 저절로 표시되고, 적지 않은 것은 함께 옮기지 않는다 */
SW_TEST_CASE( ScenePersistentObjectsTest, AuthoredObjectIsMarkedWhenItStarts )
{
    SceneSubsystem sceneManager;
    Scene* const   pFrom = sceneManager.createEmptyActiveScene( "From" );
    SW_REQUIRE_TRUE( pFrom != nullptr );
    const auto spawn = [pFrom]( const utf8* pName, bool bPersist )
    {
        GameObject* const pObject = pFrom->getObjectManager()->createGameObject( hashed_string( pName ) );
        SW_EXPECT_TRUE( PropertyTestUtil::applyText( *pObject, "_bPersistAcrossScenes", bPersist ? "true" : "false" ) );
        (void)pObject->addComponent<SceneComponent>();
        return pObject;
    };
    GameObject* const pKeeper = spawn( "Keeper", true );
    GameObject* const pPlain  = spawn( "Plain", false );
    SW_EXPECT_FALSE( SceneSubsystemTestAccess::isPersistent( sceneManager, pKeeper ) );
    sceneManager.setScenePlaying( true );
    SW_EXPECT_TRUE( SceneSubsystemTestAccess::isPersistent( sceneManager, pKeeper ) );
    SW_EXPECT_FALSE( SceneSubsystemTestAccess::isPersistent( sceneManager, pPlain ) );

    GameObject* const pLate = spawn( "Late", true );
    pFrom->getObjectManager()->update( GameSeconds{ 1.0f / 60.0f } ); // 플레이 중에 세운 것은 다음 틱 단계에서 시작한다
    SW_EXPECT_TRUE( SceneSubsystemTestAccess::isPersistent( sceneManager, pLate ) );

    const uint64 keeperID = pKeeper->getObjectID();
    const uint64 plainID  = pPlain->getObjectID();
    Scene* const pTo      = sceneManager.createEmptyActiveScene( "To" );
    SW_REQUIRE_TRUE( pTo != nullptr );
    const GameObject* const pCarried = pTo->getObjectManager()->findGameObjectByID( keeperID );
    SW_REQUIRE_TRUE( pCarried != nullptr );
    SW_EXPECT_TRUE( pCarried->isPersistentAcrossScenes() ); // 다음 전환도 넘는다
    SW_EXPECT_TRUE( pTo->getObjectManager()->findGameObjectByID( plainID ) == nullptr );
    sceneManager.setScenePlaying( false );
}

/** @brief [ScenePersistentObjectsTest] 하던 게임이 끝나면(타이틀로) 표시를 잊는다 — 다음 씬으로 옮기지 않는다 */
SW_TEST_CASE( ScenePersistentObjectsTest, EndedGameInstanceForgetsTheMarks )
{
    SceneSubsystem sceneManager;
    Scene* const   pFrom = sceneManager.createEmptyActiveScene( "From" );
    SW_REQUIRE_TRUE( pFrom != nullptr );
    GameObject* const pRoot = pFrom->getObjectManager()->createGameObject( hashed_string( "Keeper" ) );
    sceneManager.setScenePlaying( true );
    sceneManager.markPersistent( pRoot );
    SW_EXPECT_TRUE( SceneSubsystemTestAccess::isPersistent( sceneManager, pRoot ) );
    const uint64 rootID = pRoot->getObjectID();

    sceneManager.resetGameInstanceState( GameInstanceBoundary::Ended );
    Scene* const pTo = sceneManager.createEmptyActiveScene( "To" );
    SW_REQUIRE_TRUE( pTo != nullptr );
    SW_EXPECT_TRUE( pTo->getObjectManager()->findGameObjectByID( rootID ) == nullptr );
    sceneManager.setScenePlaying( false );
}

SW_TEST_FILE_END()
