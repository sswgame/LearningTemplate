// SceneLinkSubsystemTest — 링크 너머 세계의 읽기 · 짓기 · 놓기: 원천(SignificanceSource) 거리로 미리 읽고(짓기는 보류) 가까우면 짓고, 이력 거리 밖에서 놓는다.
// 누가 든 세계는 놓지 않는다. 로딩 전환은 넘은 뒤에 건너편을 지어 옮긴다.
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Data/Serialization/Serializer/SerializePurpose.h"
#include "Engine/World/Link/SceneLinkStraddleComponent.h"
#include "Engine/World/Link/SceneLinkSubsystem.h"
#include "Engine/World/Link/SceneLinkViewComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/SceneLinkComponent.h"
#include "Engine/World/Object/Component/SubLevelMemberComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDocument.h"
#include "Engine/World/Scene/SceneSubLevelSubsystem.h"
#include "Engine/World/Significance/Component/SignificanceComponent.h"
#include "Engine/World/Significance/SignificanceSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/World/Scene/SceneSettingsFixture.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestSceneLinkSubsystem )

using namespace sw;

namespace
{
    /** @struct SceneLinkViewComponentTestAccess @brief `SceneLinkViewComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SceneLinkViewComponentTestAccess
    {
        static constexpr const utf8* kComputeView = "computeView";

        static optional<CameraWindowView> computeView( const SceneLinkComponent& link, const float3& viewerEye, SceneLinkViewFace face = SceneLinkViewFace::Front ) { return test::ReflectedMethod<optional<CameraWindowView>( const SceneLinkComponent&, const float3&, SceneLinkViewFace )>::callStatic<SceneLinkViewComponent>( kComputeView, link, viewerEye, face ); }
    };

    /** @struct SubLevelMemberComponentTestAccess @brief `SubLevelMemberComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SubLevelMemberComponentTestAccess
    {
        static constexpr const utf8* kSetWorldName = "setWorldName";

        static void setWorldName( SubLevelMemberComponent& self, string_view worldName ) { test::ReflectedMethod<void( string_view )>::call( self, kSetWorldName, worldName ); }
    };

    /** @struct SceneLinkSubsystemTestAccess @brief `SceneLinkSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SceneLinkSubsystemTestAccess
    {
        static constexpr const utf8* kListHeldField = "_listHeld";
        static constexpr const utf8* kAdvance       = "advance";

        static uint32 getHeldWorldCount( const SceneLinkSubsystem& self ) { return static_cast<uint32>( test::ReflectedFieldRead::readReference<vector<string>>( self, kListHeldField ).size() ); }
        static void   advance( SceneLinkSubsystem& self, Scene& scene ) { test::ReflectedMethod<void( Scene& )>::call( self, kAdvance, scene ); }
    };

    struct SceneLinkSubsystemTestUtil
    {
        static string makeObject( const utf8* pID, const utf8* pName, string_view components, const utf8* pActive = "true" )
        {
            StringBuilder<constant::buffer::kMax1024> builder;
            builder.appendFormat( "<node id=\"%#\" name=\"%#\"><GameObject _schemaVersion=\"0\" _name=\"%#\" _bActive=\"%#\"><_listComponent>%#</_listComponent></GameObject></node>",
                                  pID, pName, pName, pActive, components );
            return builder.toString();
        }

        /** @brief 바탕(문 · 보는 자 · `Home` · 해) → 별관(배속 0.5, 제 해, 더 깊은 문) → 깊은 곳(별관의 `Exit` 로 돌아가는 문). */
        static void writeNestedScenes( const test::ScopedScratchDomain& domain )
        {
            const string                              environment = "<SceneComponent _localID=\"1\" /><SubLevelEnvironmentComponent _localID=\"2\" />";
            StringBuilder<constant::buffer::kMax1024> door;
            door.appendFormat( "<SceneLinkComponent _localID=\"1\" _localPosition=\"0,0,0\" _worldName=\"Annex\" _worldScene=\"%#\" _worldPosition=\"200,0,0\" _exitName=\"Exit\" "
                               "_worldTimeScale=\"0.5\" _preloadDistance=\"10\" _openDistance=\"5\" _releaseDistance=\"15\" />",
                               test::ScopedScratchDomain::makeID( "annex.scene.xml" ).str() );
            StringBuilder<constant::buffer::kMax1024> toDeep;
            toDeep.appendFormat( "<SceneLinkComponent _localID=\"1\" _localPosition=\"0,0,-1\" _worldName=\"Deep\" _worldScene=\"%#\" _worldPosition=\"400,0,0\" _exitName=\"Exit\" "
                                 "_preloadDistance=\"10\" _openDistance=\"5\" _releaseDistance=\"15\" />",
                                 test::ScopedScratchDomain::makeID( "deep.scene.xml" ).str() );
            const string deep = test::SceneXMLTestUtil::makeGameObjectsXML(
                "Deep", { makeObject( "1", "Exit", "<SceneComponent _localID=\"1\" />" ),
                          makeObject( "2", "Back", "<SceneLinkComponent _localID=\"1\" _localPosition=\"0,0,1\" _worldName=\"Annex\" _exitName=\"Exit\" />" ) } );
            const string middle = test::SceneXMLTestUtil::makeGameObjectsXML(
                "Annex", { makeObject( "1", "Exit", "<SceneComponent _localID=\"1\" />" ),
                           makeObject( "2", "Back", "<SceneLinkComponent _localID=\"1\" _localPosition=\"0,0,1\" _exitName=\"Home\" />" ),
                           makeObject( "3", "ToDeep", toDeep.view() ), makeObject( "4", "Sun", environment, "false" ) } );
            const string host = test::SceneXMLTestUtil::makeGameObjectsXML(
                "Host", { makeObject( "1", "Door", door.view() ),
                          makeObject( "2", "Viewer", "<SceneComponent _localID=\"1\" _localPosition=\"100,0,0\" /><SignificanceSourceComponent _localID=\"2\" />" ),
                          makeObject( "3", "Home", "<SceneComponent _localID=\"1\" _localPosition=\"0,0,3\" />" ), makeObject( "4", "Sun", environment ),
                          makeObject( "5", "DoorCamera", "<CameraComponent _localID=\"1\" _role=\"Capture\" /><SceneLinkViewComponent _localID=\"2\" _linkObject=\"1\" _screenObject=\"6\" />", "false" ),
                          makeObject( "6", "DoorScreen", "<SceneComponent _localID=\"1\" />", "false" ) } );
            SW_EXPECT_TRUE( FileUtil::writeFile( domain.makeDiskPath( "deep.scene.xml" ), deep ).has_value() );
            SW_EXPECT_TRUE( FileUtil::writeFile( domain.makeDiskPath( "annex.scene.xml" ), middle ).has_value() );
            SW_EXPECT_TRUE( FileUtil::writeFile( domain.makeDiskPath( "host.scene.xml" ), host ).has_value() );
        }

        /** @brief 문(0,0,0) → 별관의 `Exit`, 보는 자, 돌아올 자리 `Home`. 별관은 (200,0,0)에 놓는다. */
        static void writeScenes( const test::ScopedScratchDomain& domain, const utf8* pTransition, const utf8* pWorldScene = "annex.scene.xml" )
        {
            StringBuilder<constant::buffer::kMax1024> door;
            door.appendFormat( "<SceneLinkComponent _localID=\"1\" _localPosition=\"0,0,0\" _transition=\"%#\" _worldName=\"Annex\" _worldScene=\"%#\" _worldPosition=\"200,0,0\" "
                               "_exitName=\"Exit\" _preloadDistance=\"10\" _openDistance=\"5\" _releaseDistance=\"15\" />",
                               pTransition, test::ScopedScratchDomain::makeID( pWorldScene ).str() );
            const string otherScene = test::SceneXMLTestUtil::makeGameObjectsXML(
                "Annex", { makeObject( "1", "Exit", "<SceneComponent _localID=\"1\" _localPosition=\"0,0,0\" />" ),
                           makeObject( "2", "Back", "<SceneLinkComponent _localID=\"1\" _localPosition=\"0,0,1\" _exitName=\"Home\" />" ),
                           makeObject( "3", "Crate", "<SceneComponent _localID=\"1\" _localPosition=\"0,0,2\" /><SignificanceComponent _localID=\"2\" _tag=\"Crate\" />" ) } );
            const string host = test::SceneXMLTestUtil::makeGameObjectsXML(
                "Host", { makeObject( "1", "Door", door.view() ),
                          makeObject( "2", "Viewer", "<SceneComponent _localID=\"1\" _localPosition=\"100,0,0\" /><SignificanceSourceComponent _localID=\"2\" />" ),
                          makeObject( "3", "Home", "<SceneComponent _localID=\"1\" _localPosition=\"0,0,3\" />" ) } );
            SW_EXPECT_TRUE( FileUtil::writeFile( domain.makeDiskPath( "annex.scene.xml" ), otherScene ).has_value() );
            SW_EXPECT_TRUE( FileUtil::writeFile( domain.makeDiskPath( "host.scene.xml" ), host ).has_value() );
        }

        /** @brief 한 프레임: 링크 판정 → 하위 레벨 읽기 · 짓기 → 새 오브젝트 합치기. */
        static void step( Scene& scene )
        {
            GameObjectManager& objects = *scene.getObjectManager();
            SceneLinkSubsystemTestAccess::advance( objects.getSubsystem<SceneLinkSubsystem>(), scene );
            objects.getSubsystem<SceneSubLevelSubsystem>().update( GameSeconds{ 0.0f } );
            objects.mergePendingAdds();
        }

        static void moveTo( GameObjectManager& objects, const utf8* pName, const float3& position )
        {
            const GameObject* const pObject = objects.findGameObjectByName( hashed_string( pName ) );
            SW_EXPECT_TRUE( pObject != nullptr );
            if ( pObject != nullptr )
                pObject->getPrimarySceneComponent()->setWorldPosition( position );
        }

        static SceneLinkComponent* findLink( GameObjectManager& objects, const utf8* pName )
        {
            const GameObject* const pObject = objects.findGameObjectByName( hashed_string( pName ) );
            return pObject != nullptr ? pObject->getComponent<SceneLinkComponent>() : nullptr;
        }
    };
    using Util = SceneLinkSubsystemTestUtil;
} // namespace

/** @brief [SceneLinkSubsystemTest] 멀면 올리지 않고, 가까우면 미리 읽고 더 가까우면 지어 열며, 누가 든 세계는 멀어도 두고, 비고 멀면 놓는다 */
SW_TEST_CASE( SceneLinkSubsystemTest, WorldFollowsSourceDistanceAndOccupancy )
{
    const test::ScopedScratchDomain          domain;
    const test::ScopedDeterministicRunPolicy finishJobs{ true };
    Util::writeScenes( domain, "Seamless" );
    SceneDocument host{};
    SW_REQUIRE_TRUE( host.load( test::ScopedScratchDomain::makeID( "host.scene.xml" ), SerializeFormat::XML ) );
    Scene scene{ "Host" };
    SW_REQUIRE_TRUE( scene.instantiate( host ) );
    GameObjectManager&      objects   = *scene.getObjectManager();
    SceneLinkSubsystem&     links     = objects.getSubsystem<SceneLinkSubsystem>();
    SceneSubLevelSubsystem& subLevels = objects.getSubsystem<SceneSubLevelSubsystem>();
    SceneLinkComponent*     pDoor     = Util::findLink( objects, "Door" );
    SW_REQUIRE_NOT_NULL( pDoor );

    // 이력 구간(10 ~ 15)은 올리지 않은 세계를 올리지 않는다
    Util::moveTo( objects, "Viewer", float3{ 12.0f, 0.0f, 0.0f } );
    Util::step( scene );
    SW_EXPECT_EQUAL( 0u, SceneLinkSubsystemTestAccess::getHeldWorldCount( links ) );
    SW_EXPECT_TRUE( pDoor->getState() == SceneLinkState::Closed );
    SW_EXPECT_FALSE( pDoor->canCross() );

    // 미리 읽기 거리 안: 읽되 짓지 않는다
    Util::moveTo( objects, "Viewer", float3{ 8.0f, 0.0f, 0.0f } );
    Util::step( scene );
    Util::step( scene );
    SW_EXPECT_EQUAL( 1u, SceneLinkSubsystemTestAccess::getHeldWorldCount( links ) );
    SW_EXPECT_TRUE( subLevels.isBuildHeld( "Annex" ) );
    SW_EXPECT_TRUE( pDoor->getState() == SceneLinkState::Ready );

    // 여는 거리 안: 짓고 연다
    Util::moveTo( objects, "Viewer", float3{ 3.0f, 0.0f, 0.0f } );
    Util::step( scene );
    Util::step( scene );
    SW_REQUIRE_TRUE( pDoor->getState() == SceneLinkState::Open );

    // 넘으면 별관에 든다 — 문에서 200 m 여도 놓지 않는다. 문 가운데에서 넘어 출구 가운데로 나온다
    Util::moveTo( objects, "Viewer", float3{ 0.0f, 0.0f, 0.0f } );
    GameObject* pViewer = objects.findGameObjectByName( hashed_string( "Viewer" ) );
    SW_REQUIRE_TRUE( pViewer != nullptr );
    SW_REQUIRE_TRUE( pDoor->traverse( *pViewer ) );
    objects.mergePendingAdds();
    SW_EXPECT_NEAR( 200.0f, pViewer->getPrimarySceneComponent()->getWorldPosition()._x, 0.01f );
    const SubLevelMemberComponent* pMember = pViewer->getComponent<SubLevelMemberComponent>();
    SW_REQUIRE_NOT_NULL( pMember );
    SW_EXPECT_TRUE( pMember->getWorldName() == "Annex" );
    Util::step( scene );
    Util::step( scene );
    SW_EXPECT_EQUAL( 1u, SceneLinkSubsystemTestAccess::getHeldWorldCount( links ) );
    SW_EXPECT_EQUAL( 1u, subLevels.getLoadedSubLevelCount() );

    // 별관의 돌아오는 문은 바탕 씬의 Home 으로 잇고 늘 열려 있다
    SceneLinkComponent* pBack = Util::findLink( objects, "Annex/Back" );
    SW_REQUIRE_NOT_NULL( pBack );
    SW_EXPECT_TRUE( pBack->getState() == SceneLinkState::Open );
    SW_REQUIRE_TRUE( pBack->traverse( *pViewer ) );
    SW_EXPECT_TRUE( pViewer->getComponent<SubLevelMemberComponent>()->getWorldName().empty() );
    Util::step( scene );
    SW_EXPECT_EQUAL( 1u, SceneLinkSubsystemTestAccess::getHeldWorldCount( links ) ); // 문 곁(4 m)이라 그대로

    // 비고 멀면 놓는다
    Util::moveTo( objects, "Viewer", float3{ 100.0f, 0.0f, 0.0f } );
    Util::step( scene );
    SW_EXPECT_EQUAL( 0u, SceneLinkSubsystemTestAccess::getHeldWorldCount( links ) );
    SW_EXPECT_EQUAL( 0u, subLevels.getSubLevelCount() );
    SW_EXPECT_TRUE( pDoor->getState() == SceneLinkState::Closed );
}

/** @brief [SceneLinkSubsystemTest] 게임 신호를 켠 링크는 원천이 멀어도 읽고(짓지 않고), 끄면 놓는다 */
SW_TEST_CASE( SceneLinkSubsystemTest, PreloadSignalReadsAheadOfDistance )
{
    const test::ScopedScratchDomain          domain;
    const test::ScopedDeterministicRunPolicy finishJobs{ true };
    Util::writeScenes( domain, "Seamless" );
    SceneDocument host{};
    SW_REQUIRE_TRUE( host.load( test::ScopedScratchDomain::makeID( "host.scene.xml" ), SerializeFormat::XML ) );
    Scene scene{ "Host" };
    SW_REQUIRE_TRUE( scene.instantiate( host ) );
    GameObjectManager&      objects   = *scene.getObjectManager();
    SceneLinkSubsystem&     links     = objects.getSubsystem<SceneLinkSubsystem>();
    SceneSubLevelSubsystem& subLevels = objects.getSubsystem<SceneSubLevelSubsystem>();
    SceneLinkComponent*     pDoor     = Util::findLink( objects, "Door" );
    SW_REQUIRE_NOT_NULL( pDoor );

    Util::step( scene ); // 보는 자는 100 m — 원하지 않는다
    SW_EXPECT_EQUAL( 0u, SceneLinkSubsystemTestAccess::getHeldWorldCount( links ) );

    pDoor->setPreloadSignal( true );
    Util::step( scene );
    Util::step( scene );
    SW_EXPECT_EQUAL( 1u, SceneLinkSubsystemTestAccess::getHeldWorldCount( links ) );
    SW_EXPECT_TRUE( subLevels.isBuildHeld( "Annex" ) );
    SW_EXPECT_TRUE( pDoor->getState() == SceneLinkState::Ready );

    pDoor->setPreloadSignal( false );
    Util::step( scene );
    SW_EXPECT_EQUAL( 0u, SceneLinkSubsystemTestAccess::getHeldWorldCount( links ) );
}

/** @brief [SceneLinkSubsystemTest] 열린 링크 너머의 중요도는 문까지 간 거리로 재고, 그 원천은 한 번만 쓴다 */
SW_TEST_CASE( SceneLinkSubsystemTest, SignificanceReachesThroughOpenLink )
{
    const test::ScopedScratchDomain          domain;
    const test::ScopedDeterministicRunPolicy finishJobs{ true };
    Util::writeScenes( domain, "Seamless" );
    SceneDocument host{};
    SW_REQUIRE_TRUE( host.load( test::ScopedScratchDomain::makeID( "host.scene.xml" ), SerializeFormat::XML ) );
    Scene scene{ "Host" };
    SW_REQUIRE_TRUE( scene.instantiate( host ) );
    GameObjectManager&            objects      = *scene.getObjectManager();
    SignificanceSubsystem&        significance = objects.getSubsystem<SignificanceSubsystem>();
    SignificanceSubsystem::Policy policy;
    policy._tag = hashed_string( "Crate" );
    policy._table._listTier.push_back( SignificanceTier{} );
    policy._table._listTier.push_back( SignificanceTier{} );
    policy._table._listTier[0]._maxDistance = 20.0f;
    const Subscription subscription         = significance.registerPolicy( policy );

    Util::moveTo( objects, "Viewer", float3{ 3.0f, 0.0f, 0.0f } );
    for ( uint32 frame = 0; frame < 3; ++frame )
    {
        Util::step( scene );
    }
    const GameObject* pCrate = objects.findGameObjectByName( hashed_string( "Annex/Crate" ) );
    SW_REQUIRE_TRUE( pCrate != nullptr );
    const SignificanceComponent* pSignificance = pCrate->getComponent<SignificanceComponent>();
    SW_REQUIRE_NOT_NULL( pSignificance );

    objects.getTimeClocks().beginFrame( GameSeconds{ 0.1f } );
    significance.update( GameSeconds{ 0.1f } );
    SW_EXPECT_EQUAL( 0u, pSignificance->getTier() ); // 곧장은 200 m, 문 너머로는 5 m 안
    significance.update( GameSeconds{ 0.1f } );
    SW_EXPECT_EQUAL( 1u, pSignificance->getTier() ); // 링크가 다시 넣지 않으면 곧장 잰 거리다
}

/** @brief [SceneLinkSubsystemTest] 링크가 하나도 없어도(영역 선포의 새 세계) 보는 자가 든 세계의 환경을 켠다 */
SW_TEST_CASE( SceneLinkSubsystemTest, EnvironmentFollowsViewerWithoutLinks )
{
    const test::ScopedScratchDomain          domain;
    const test::ScopedDeterministicRunPolicy finishJobs{ true };
    const string                             environment = "<SceneComponent _localID=\"1\" /><SubLevelEnvironmentComponent _localID=\"2\" />";
    const string                             arena       = test::SceneXMLTestUtil::makeGameObjectsXML( "Arena", { Util::makeObject( "1", "Sun", environment, "false" ) } );
    const string                             host        = test::SceneXMLTestUtil::makeGameObjectsXML(
        "Host", { Util::makeObject( "1", "Viewer", "<SceneComponent _localID=\"1\" /><SignificanceSourceComponent _localID=\"2\" />" ), Util::makeObject( "2", "Sun", environment ) } );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "arena.scene.xml" ), arena ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "host.scene.xml" ), host ).has_value() );
    SceneDocument document{};
    SW_REQUIRE_TRUE( document.load( test::ScopedScratchDomain::makeID( "host.scene.xml" ), SerializeFormat::XML ) );
    Scene scene{ "Host" };
    SW_REQUIRE_TRUE( scene.instantiate( document ) );
    GameObjectManager&                      objects   = *scene.getObjectManager();
    SceneSubLevelSubsystem&                 subLevels = objects.getSubsystem<SceneSubLevelSubsystem>();
    const SceneSubLevelSubsystem::Placement placement{
        float3{ 200.0f, 0.0f, 0.0f },
        float3{}
    };
    SW_REQUIRE_TRUE( subLevels.addSubLevel( scene, "Arena", test::ScopedScratchDomain::makeID( "arena.scene.xml" ).str(), placement ) );
    Util::step( scene );
    Util::step( scene );
    const GameObject* pSun      = objects.findGameObjectByName( hashed_string( "Sun" ) );
    const GameObject* pArenaSun = objects.findGameObjectByName( hashed_string( "Arena/Sun" ) );
    GameObject*       pViewer   = objects.findGameObjectByName( hashed_string( "Viewer" ) );
    SW_REQUIRE_TRUE( pSun != nullptr && pArenaSun != nullptr && pViewer != nullptr );
    SW_EXPECT_TRUE( pSun->isActiveSelf() );
    SW_EXPECT_FALSE( pArenaSun->isActiveSelf() );

    SubLevelMemberComponent::assign( *pViewer, "Arena" );
    objects.mergePendingAdds();
    Util::step( scene );
    SW_EXPECT_TRUE( pArenaSun->isActiveSelf() );
    SW_EXPECT_FALSE( pSun->isActiveSelf() );
}

/** @brief [SceneLinkSubsystemTest] 링크 없이 연 세계에 적은 배속은 그 하위 레벨이 서 있는 동안 소속 오브젝트의 시계에 걸린다 */
SW_TEST_CASE( SceneLinkSubsystemTest, DeclaredWorldScaleFollowsTheSubLevel )
{
    const test::ScopedScratchDomain          domain;
    const test::ScopedDeterministicRunPolicy finishJobs{ true };
    Util::writeScenes( domain, "Seamless" );
    SceneDocument host{};
    SW_REQUIRE_TRUE( host.load( test::ScopedScratchDomain::makeID( "host.scene.xml" ), SerializeFormat::XML ) );
    Scene scene{ "Host" };
    SW_REQUIRE_TRUE( scene.instantiate( host ) );
    GameObjectManager&                      objects   = *scene.getObjectManager();
    SceneLinkSubsystem&                     links     = objects.getSubsystem<SceneLinkSubsystem>();
    SceneSubLevelSubsystem&                 subLevels = objects.getSubsystem<SceneSubLevelSubsystem>();
    const SceneSubLevelSubsystem::Placement placement{
        float3{ 0.0f, 0.0f, 500.0f },
        float3{}
    };
    SW_REQUIRE_TRUE( subLevels.addSubLevel( scene, "Domain_1", test::ScopedScratchDomain::makeID( "annex.scene.xml" ).str(), placement ) );
    Util::step( scene );
    Util::step( scene );
    GameObject* pViewer = objects.findGameObjectByName( hashed_string( "Viewer" ) );
    SW_REQUIRE_NOT_NULL( pViewer );
    SubLevelMemberComponent::assign( *pViewer, "Domain_1" );
    objects.mergePendingAdds();

    links.setWorldTimeScale( "Domain_1", 0.5f );
    Util::step( scene );
    objects.getTimeClocks().beginFrame( GameSeconds{ 0.0f } ); // 배속은 프레임을 열 때 셈한다
    SW_EXPECT_NEAR( 0.5f, pViewer->computeTimeScale(), 1.0e-3f );

    SW_REQUIRE_TRUE( subLevels.removeSubLevel( "Domain_1" ) );
    SubLevelMemberComponent::assign( *pViewer, "" );
    Util::step( scene );
    Util::step( scene );
    objects.getTimeClocks().beginFrame( GameSeconds{ 0.0f } );
    SW_EXPECT_NEAR( 1.0f, pViewer->computeTimeScale(), 1.0e-3f );
}

/** @brief [SceneLinkSubsystemTest] 링크 밖에서 선 세계(세이브 복원)를 이어받아 멀어지면 놓는다 */
SW_TEST_CASE( SceneLinkSubsystemTest, RestoredWorldIsAdopted )
{
    const test::ScopedScratchDomain          domain;
    const test::ScopedDeterministicRunPolicy finishJobs{ true };
    Util::writeScenes( domain, "Seamless" );
    SceneDocument host{};
    SW_REQUIRE_TRUE( host.load( test::ScopedScratchDomain::makeID( "host.scene.xml" ), SerializeFormat::XML ) );
    Scene scene{ "Host" };
    SW_REQUIRE_TRUE( scene.instantiate( host ) );
    GameObjectManager&                      objects   = *scene.getObjectManager();
    SceneLinkSubsystem&                     links     = objects.getSubsystem<SceneLinkSubsystem>();
    SceneSubLevelSubsystem&                 subLevels = objects.getSubsystem<SceneSubLevelSubsystem>();
    const SceneSubLevelSubsystem::Placement placement{
        float3{ 200.0f, 0.0f, 0.0f },
        float3{}
    };
    SW_REQUIRE_TRUE( subLevels.addSubLevel( scene, "Annex", test::ScopedScratchDomain::makeID( "annex.scene.xml" ).str(), placement ) );

    // 이력 구간(10 ~ 15)은 올라 있는 세계를 둔다
    Util::moveTo( objects, "Viewer", float3{ 12.0f, 0.0f, 0.0f } );
    Util::step( scene );
    Util::step( scene );
    SW_EXPECT_EQUAL( 1u, SceneLinkSubsystemTestAccess::getHeldWorldCount( links ) );

    Util::moveTo( objects, "Viewer", float3{ 100.0f, 0.0f, 0.0f } );
    Util::step( scene );
    SW_EXPECT_EQUAL( 0u, SceneLinkSubsystemTestAccess::getHeldWorldCount( links ) );
    SW_EXPECT_EQUAL( 0u, subLevels.getSubLevelCount() );
}

/** @brief [SceneLinkSubsystemTest] 별관이 지은 것이 바탕 씬으로 넘어오면 별관을 내려도 남고, 별관을 다시 읽어도 둘이 되지 않는다 */
SW_TEST_CASE( SceneLinkSubsystemTest, TravelerLeavingItsWorldSurvivesUnload )
{
    const test::ScopedScratchDomain          domain;
    const test::ScopedDeterministicRunPolicy finishJobs{ true };
    Util::writeScenes( domain, "Seamless" );
    SceneDocument host{};
    SW_REQUIRE_TRUE( host.load( test::ScopedScratchDomain::makeID( "host.scene.xml" ), SerializeFormat::XML ) );
    Scene scene{ "Host" };
    SW_REQUIRE_TRUE( scene.instantiate( host ) );
    GameObjectManager&      objects   = *scene.getObjectManager();
    SceneSubLevelSubsystem& subLevels = objects.getSubsystem<SceneSubLevelSubsystem>();

    Util::moveTo( objects, "Viewer", float3{ 3.0f, 0.0f, 0.0f } );
    Util::step( scene );
    Util::step( scene );
    GameObject*         pCrate = objects.findGameObjectByName( hashed_string( "Annex/Crate" ) );
    SceneLinkComponent* pBack  = Util::findLink( objects, "Annex/Back" );
    SW_REQUIRE_TRUE( pCrate != nullptr && pBack != nullptr );
    SW_REQUIRE_TRUE( pBack->traverse( *pCrate ) );
    objects.mergePendingAdds();
    Util::step( scene );

    Util::moveTo( objects, "Viewer", float3{ 100.0f, 0.0f, 0.0f } );
    Util::step( scene );
    SW_EXPECT_EQUAL( 0u, subLevels.getSubLevelCount() );
    pCrate = objects.findGameObjectByName( hashed_string( "Annex/Crate" ) );
    SW_REQUIRE_TRUE( pCrate != nullptr );
    SW_EXPECT_NEAR( 0.0f, pCrate->getPrimarySceneComponent()->getWorldPosition()._x, 0.01f );

    // 다시 읽은 별관은 들고 나간 상자를 또 짓지 않는다(상자만 SignificanceComponent 를 든다)
    Util::moveTo( objects, "Viewer", float3{ 3.0f, 0.0f, 0.0f } );
    Util::step( scene );
    Util::step( scene );
    SW_EXPECT_EQUAL( 1u, subLevels.getLoadedSubLevelCount() );
    SW_EXPECT_EQUAL( size_t{ 1 }, objects.getComponentRegistry().getAll<SignificanceComponent>().size() );
}

/** @brief [SceneLinkSubsystemTest] 중첩 세계를 놓을 때 드는 배속은 바깥 세계 배속까지 곱한 값이다 */
SW_TEST_CASE( SceneLinkSubsystemTest, HeldNestedWorldKeepsEffectiveTimeScale )
{
    const test::ScopedScratchDomain          domain;
    const test::ScopedDeterministicRunPolicy finishJobs{ true };
    Util::writeNestedScenes( domain );
    SceneDocument host{};
    SW_REQUIRE_TRUE( host.load( test::ScopedScratchDomain::makeID( "host.scene.xml" ), SerializeFormat::XML ) );
    Scene scene{ "Host" };
    SW_REQUIRE_TRUE( scene.instantiate( host ) );
    GameObjectManager&      objects   = *scene.getObjectManager();
    SceneSubLevelSubsystem& subLevels = objects.getSubsystem<SceneSubLevelSubsystem>();

    Util::moveTo( objects, "Viewer", float3{ 3.0f, 0.0f, 0.0f } );
    Util::step( scene );
    Util::step( scene );
    SceneLinkComponent* pDoor   = Util::findLink( objects, "Door" );
    GameObject*         pViewer = objects.findGameObjectByName( hashed_string( "Viewer" ) );
    SW_REQUIRE_TRUE( pDoor != nullptr && pViewer != nullptr );
    SW_REQUIRE_TRUE( pDoor->traverse( *pViewer ) );
    objects.mergePendingAdds();
    Util::step( scene );
    Util::step( scene );
    SW_REQUIRE_EQUAL( 2u, subLevels.getLoadedSubLevelCount() );
    objects.getTimeClocks().beginFrame( GameSeconds{ 1.0f } );

    Util::moveTo( objects, "Viewer", float3{ 200.0f, 0.0f, 100.0f } );
    Util::step( scene );
    SceneSubLevelSubsystem::SaveState saved;
    SW_REQUIRE_TRUE( subLevels.captureSaveState( saved ) );
    bool bFound{ false };
    for ( const SceneSubLevelSubsystem::SavedSubLevel& entry : saved._listSubLevel )
    {
        if ( entry._name != "Deep" )
            continue;
        bFound = true;
        SW_EXPECT_TRUE( entry._bHeld );
        SW_EXPECT_NEAR( 0.5f, entry._timeScale, 0.001f );
    }
    SW_EXPECT_TRUE( bFound );
}

/** @brief [SceneLinkSubsystemTest] 열린 문에 걸친 몸만 건너편에 물리 없는 사본을 두고, 물러나면 끈다 */
SW_TEST_CASE( SceneLinkSubsystemTest, StraddlingBodyIsMirroredBeyondTheDoor )
{
    const test::ScopedScratchDomain          domain;
    const test::ScopedDeterministicRunPolicy finishJobs{ true };
    Util::writeScenes( domain, "Seamless" );
    SceneDocument host{};
    SW_REQUIRE_TRUE( host.load( test::ScopedScratchDomain::makeID( "host.scene.xml" ), SerializeFormat::XML ) );
    Scene scene{ "Host" };
    SW_REQUIRE_TRUE( scene.instantiate( host ) );
    GameObjectManager& objects = *scene.getObjectManager();
    GameObject*        pViewer = objects.findGameObjectByName( hashed_string( "Viewer" ) );
    SW_REQUIRE_TRUE( pViewer != nullptr );
    SW_REQUIRE_NOT_NULL( pViewer->addComponent<SceneLinkStraddleComponent>() );
    objects.mergePendingAdds();

    Util::moveTo( objects, "Viewer", float3{ 3.0f, 0.0f, 0.0f } );
    Util::step( scene );
    Util::step( scene );
    SW_EXPECT_TRUE( objects.findGameObjectByName( hashed_string( "Viewer_Through" ) ) == nullptr ); // 문 밖에서는 만들지 않는다

    // 문(0,0,0)에 0.2 m 걸친다. 출구(200,0,0)는 반 바퀴 돌아 좌우 · 앞뒤가 뒤집힌다
    Util::moveTo( objects, "Viewer", float3{ 0.5f, 0.0f, 0.2f } );
    Util::step( scene );
    const GameObject* pCopy = objects.findGameObjectByName( hashed_string( "Viewer_Through" ) );
    SW_REQUIRE_TRUE( pCopy != nullptr );
    SW_EXPECT_TRUE( pCopy->isActiveSelf() );
    const float3 copyPosition = pCopy->getPrimarySceneComponent()->getWorldPosition();
    SW_EXPECT_NEAR( 199.5f, copyPosition._x, 0.01f );
    SW_EXPECT_NEAR( -0.2f, copyPosition._z, 0.01f );

    Util::moveTo( objects, "Viewer", float3{ 3.0f, 0.0f, 0.0f } );
    Util::step( scene );
    SW_EXPECT_FALSE( pCopy->isActiveSelf() );
}

/** @brief [SceneLinkSubsystemTest] 로딩 전환은 미리 읽지 않고, 넘은 몸들을 건너편이 선 뒤에 넘은 자리에서 옮긴다 */
SW_TEST_CASE( SceneLinkSubsystemTest, LoadingPassageBuildsAfterCrossing )
{
    const test::ScopedScratchDomain          domain;
    const test::ScopedDeterministicRunPolicy finishJobs{ true };
    Util::writeScenes( domain, "Loading" );
    SceneDocument host{};
    SW_REQUIRE_TRUE( host.load( test::ScopedScratchDomain::makeID( "host.scene.xml" ), SerializeFormat::XML ) );
    Scene scene{ "Host" };
    SW_REQUIRE_TRUE( scene.instantiate( host ) );
    GameObjectManager&  objects = *scene.getObjectManager();
    SceneLinkSubsystem& links   = objects.getSubsystem<SceneLinkSubsystem>();
    SceneLinkComponent* pDoor   = Util::findLink( objects, "Door" );
    GameObject*         pViewer = objects.findGameObjectByName( hashed_string( "Viewer" ) );
    SW_REQUIRE_TRUE( pDoor != nullptr && pViewer != nullptr );

    Util::moveTo( objects, "Viewer", float3{ 0.0f, 0.0f, 1.0f } );
    Util::step( scene );
    SW_EXPECT_EQUAL( 0u, SceneLinkSubsystemTestAccess::getHeldWorldCount( links ) );
    SW_EXPECT_TRUE( pDoor->canCross() );

    GameObject* pHome = objects.findGameObjectByName( hashed_string( "Home" ) );
    SW_REQUIRE_TRUE( pHome != nullptr );
    SW_REQUIRE_TRUE( pDoor->traverse( *pViewer ) );
    SW_REQUIRE_TRUE( pDoor->traverse( *pHome ) );
    SW_EXPECT_NEAR( 0.0f, pViewer->getPrimarySceneComponent()->getWorldPosition()._x, 0.01f ); // 아직 옮기지 않았다
    Util::moveTo( objects, "Viewer", float3{ 0.0f, 0.0f, 5.0f } );                             // 기다리는 동안 더 걷는다
    for ( uint32 frame = 0; frame < 8 && pViewer->getComponent<SubLevelMemberComponent>() == nullptr; ++frame )
    {
        Util::step( scene );
    }
    SW_REQUIRE_NOT_NULL( pViewer->getComponent<SubLevelMemberComponent>() );
    SW_EXPECT_NEAR( 200.0f, pViewer->getPrimarySceneComponent()->getWorldPosition()._x, 0.01f );
    SW_EXPECT_NEAR( -1.0f, pViewer->getPrimarySceneComponent()->getWorldPosition()._z, 0.01f ); // 넘은 자리(z 1)에서 옮긴다
    SW_EXPECT_NEAR( -3.0f, pHome->getPrimarySceneComponent()->getWorldPosition()._z, 0.01f );
    Util::step( scene );
    SW_EXPECT_EQUAL( 1u, SceneLinkSubsystemTestAccess::getHeldWorldCount( links ) );
}

/** @brief [SceneLinkSubsystemTest] 건너편 씬을 읽지 못하면 로딩 전환의 기다림을 버리고 세계 칸을 놓는다 */
SW_TEST_CASE( SceneLinkSubsystemTest, FailedWorldDropsPendingCrossing )
{
    SW_EXPECT_LOG( "Scene.FileNotFound" );
    SW_EXPECT_LOG( "SceneSubLevels.SceneNotLoaded" );
    SW_EXPECT_LOG( "SceneLinks.CrossingDropped" );
    const test::ScopedScratchDomain          domain;
    const test::ScopedDeterministicRunPolicy finishJobs{ true };
    Util::writeScenes( domain, "Loading", "missing.scene.xml" );
    SceneDocument host{};
    SW_REQUIRE_TRUE( host.load( test::ScopedScratchDomain::makeID( "host.scene.xml" ), SerializeFormat::XML ) );
    Scene scene{ "Host" };
    SW_REQUIRE_TRUE( scene.instantiate( host ) );
    GameObjectManager&  objects = *scene.getObjectManager();
    SceneLinkSubsystem& links   = objects.getSubsystem<SceneLinkSubsystem>();
    SceneLinkComponent* pDoor   = Util::findLink( objects, "Door" );
    GameObject*         pViewer = objects.findGameObjectByName( hashed_string( "Viewer" ) );
    SW_REQUIRE_TRUE( pDoor != nullptr && pViewer != nullptr );

    SW_REQUIRE_TRUE( pDoor->traverse( *pViewer ) );
    for ( uint32 frame = 0; frame < 8; ++frame )
    {
        Util::step( scene );
    }
    SW_EXPECT_EQUAL( 0u, SceneLinkSubsystemTestAccess::getHeldWorldCount( links ) );
    SW_EXPECT_TRUE( pViewer->getComponent<SubLevelMemberComponent>() == nullptr );
    SW_EXPECT_NEAR( 100.0f, pViewer->getPrimarySceneComponent()->getWorldPosition()._x, 0.01f );
}

/** @brief [SceneLinkSubsystemTest] 별관 안의 문으로 더 들어간 세계에서 돌아올 별관 · 바탕을 잃지 않고, 세계의 배속과 환경이 넘어간 자를 따른다 */
SW_TEST_CASE( SceneLinkSubsystemTest, NestedWorldKeepsReturnPathClockAndEnvironment )
{
    const test::ScopedScratchDomain          domain;
    const test::ScopedDeterministicRunPolicy finishJobs{ true };
    Util::writeNestedScenes( domain );
    SceneDocument host{};
    SW_REQUIRE_TRUE( host.load( test::ScopedScratchDomain::makeID( "host.scene.xml" ), SerializeFormat::XML ) );
    Scene scene{ "Host" };
    SW_REQUIRE_TRUE( scene.instantiate( host ) );
    GameObjectManager&  objects = *scene.getObjectManager();
    SceneLinkSubsystem& links   = objects.getSubsystem<SceneLinkSubsystem>();
    SceneLinkComponent* pDoor   = Util::findLink( objects, "Door" );
    GameObject*         pViewer = objects.findGameObjectByName( hashed_string( "Viewer" ) );
    const GameObject*   pSun    = objects.findGameObjectByName( hashed_string( "Sun" ) );
    SW_REQUIRE_TRUE( pDoor != nullptr && pViewer != nullptr && pSun != nullptr );

    const auto stepTwice = [&scene]()
    {
        Util::step( scene );
        Util::step( scene );
    };
    const auto cross = [&objects, pViewer]( SceneLinkComponent* pLink )
    {
        SW_EXPECT_TRUE( pLink != nullptr && pLink->traverse( *pViewer ) );
        objects.mergePendingAdds();
    };
    const auto computeViewerScale = [&objects, pViewer]()
    {
        objects.getTimeClocks().beginFrame( GameSeconds{ 0.1f } );
        return pViewer->computeTimeScale();
    };

    Util::moveTo( objects, "Viewer", float3{ 3.0f, 0.0f, 0.0f } );
    stepTwice();
    SW_EXPECT_TRUE( pSun->isActiveSelf() );
    cross( pDoor );
    stepTwice();
    const GameObject* pMiddleSun = objects.findGameObjectByName( hashed_string( "Annex/Sun" ) );
    SW_REQUIRE_TRUE( pMiddleSun != nullptr );
    SW_EXPECT_TRUE( pMiddleSun->isActiveSelf() );
    SW_EXPECT_FALSE( pSun->isActiveSelf() );
    SW_EXPECT_NEAR( 0.5f, computeViewerScale(), 0.001f );

    cross( Util::findLink( objects, "Annex/ToDeep" ) );
    stepTwice();
    SW_EXPECT_EQUAL( 2u, SceneLinkSubsystemTestAccess::getHeldWorldCount( links ) ); // 돌아가는 링크가 별관을 남긴다
    SW_EXPECT_TRUE( pSun->isActiveSelf() );                                          // 제 환경이 없는 세계는 바탕의 것
    SW_EXPECT_NEAR( 0.5f, computeViewerScale(), 0.001f );                            // 별관 시계 아래

    cross( Util::findLink( objects, "Deep/Back" ) );
    stepTwice();
    cross( Util::findLink( objects, "Annex/Back" ) );
    stepTwice();
    SW_EXPECT_TRUE( pViewer->getTimeClock() == SceneTimeClocks::kDefaultGroupClock );
    SW_EXPECT_TRUE( pSun->isActiveSelf() );
    Util::moveTo( objects, "Viewer", float3{ 100.0f, 0.0f, 0.0f } );
    stepTwice();
    SW_EXPECT_EQUAL( 0u, SceneLinkSubsystemTestAccess::getHeldWorldCount( links ) );
}

/** @brief [SceneLinkSubsystemTest] 링크 밖에서 선 세계(세이브 복원)에 든 자도 그 세계의 배속을 따른다 */
SW_TEST_CASE( SceneLinkSubsystemTest, RestoredWorldKeepsItsTimeScale )
{
    const test::ScopedScratchDomain          domain;
    const test::ScopedDeterministicRunPolicy finishJobs{ true };
    Util::writeNestedScenes( domain );
    SceneDocument host{};
    SW_REQUIRE_TRUE( host.load( test::ScopedScratchDomain::makeID( "host.scene.xml" ), SerializeFormat::XML ) );
    Scene scene{ "Host" };
    SW_REQUIRE_TRUE( scene.instantiate( host ) );
    GameObjectManager&                      objects   = *scene.getObjectManager();
    SceneSubLevelSubsystem&                 subLevels = objects.getSubsystem<SceneSubLevelSubsystem>();
    const SceneSubLevelSubsystem::Placement placement{
        float3{ 200.0f, 0.0f, 0.0f },
        float3{}
    };
    SW_REQUIRE_TRUE( subLevels.addSubLevel( scene, "Annex", test::ScopedScratchDomain::makeID( "annex.scene.xml" ).str(), placement ) );
    GameObject* pViewer = objects.findGameObjectByName( hashed_string( "Viewer" ) );
    SW_REQUIRE_TRUE( pViewer != nullptr );
    SubLevelMemberComponentTestAccess::setWorldName( *pViewer->addComponent<SubLevelMemberComponent>(), "Annex" );
    objects.mergePendingAdds();

    Util::step( scene );
    Util::step( scene );
    objects.getTimeClocks().beginFrame( GameSeconds{ 0.1f } );
    SW_EXPECT_NEAR( 0.5f, pViewer->computeTimeScale(), 0.001f );
}

/** @brief [SceneLinkSubsystemTest] 링크 너머 화면은 열린 동안만 켜고, 눈과 출구 사각형에 맞춰 카메라를 놓는다 */
SW_TEST_CASE( SceneLinkSubsystemTest, LinkViewShowsWhileOpenAndFitsTheExit )
{
    const test::ScopedScratchDomain          domain;
    const test::ScopedDeterministicRunPolicy finishJobs{ true };
    Util::writeNestedScenes( domain );
    SceneDocument host{};
    SW_REQUIRE_TRUE( host.load( test::ScopedScratchDomain::makeID( "host.scene.xml" ), SerializeFormat::XML ) );
    Scene scene{ "Host" };
    SW_REQUIRE_TRUE( scene.instantiate( host ) );
    GameObjectManager&        objects = *scene.getObjectManager();
    const GameObject*         pCamera = objects.findGameObjectByName( hashed_string( "DoorCamera" ) );
    const GameObject*         pScreen = objects.findGameObjectByName( hashed_string( "DoorScreen" ) );
    const SceneLinkComponent* pDoor   = Util::findLink( objects, "Door" );
    SW_REQUIRE_TRUE( pCamera != nullptr && pScreen != nullptr && pDoor != nullptr );
    Util::step( scene );
    SW_EXPECT_FALSE( pScreen->isActiveSelf() );

    Util::moveTo( objects, "Viewer", float3{ 3.0f, 0.0f, 0.0f } );
    for ( uint32 frame = 0; frame < 3; ++frame )
    {
        Util::step( scene );
    }
    SW_EXPECT_TRUE( pCamera->isActiveSelf() );
    SW_EXPECT_TRUE( pScreen->isActiveSelf() );

    // 문(반 크기 1 x 1.5, 앞 +Z) 앞 3 m, 가운데에서 0.5 m 옆 — 건너편에서는 출구(x 200) 뒤 3 m 다
    const optional<CameraWindowView> view = SceneLinkViewComponentTestAccess::computeView( *pDoor, float3{ 0.5f, 0.0f, 3.0f } );
    SW_REQUIRE_TRUE( view.has_value() );
    SW_EXPECT_NEAR( 199.5f, view->_eye._x, 0.001f );
    SW_EXPECT_NEAR( -3.0f, view->_eye._z, 0.001f );
    SW_EXPECT_NEAR( 3.0f, view->_planeDistance, 0.001f );
    SW_EXPECT_NEAR( 0.25f, view->_lensShift._x, 0.001f );
    SW_EXPECT_NEAR( 2.0f / 3.0f, view->_aspect, 0.001f );
    SW_EXPECT_FALSE( SceneLinkViewComponentTestAccess::computeView( *pDoor, float3{ 0.0f, 0.0f, -3.0f } ).has_value() ); // 문 뒤

    Util::moveTo( objects, "Viewer", float3{ 100.0f, 0.0f, 0.0f } );
    Util::step( scene );
    Util::step( scene );
    SW_EXPECT_FALSE( pCamera->isActiveSelf() );
    SW_EXPECT_FALSE( pScreen->isActiveSelf() );
}

/** @brief [SceneLinkSubsystemTest] 상자 경계의 옆면마다 그 면을 창으로 본다 — 눈이 그 면 바깥일 때만이다 */
SW_TEST_CASE( SceneLinkSubsystemTest, BoxLinkViewLooksThroughTheFacingSide )
{
    const test::ScopedScratchDomain          domain;
    const test::ScopedDeterministicRunPolicy finishJobs{ true };
    Util::writeScenes( domain, "Seamless" );
    SceneDocument host{};
    SW_REQUIRE_TRUE( host.load( test::ScopedScratchDomain::makeID( "host.scene.xml" ), SerializeFormat::XML ) );
    Scene scene{ "Host" };
    SW_REQUIRE_TRUE( scene.instantiate( host ) );
    GameObjectManager& objects = *scene.getObjectManager();
    GameObject*        pExit   = objects.findGameObjectByName( hashed_string( "Home" ) );
    GameObject*        pBox    = objects.createGameObject( hashed_string( "Box" ) );
    SW_REQUIRE_TRUE( pExit != nullptr && pBox != nullptr );
    SceneLinkComponent* pLink = pBox->addComponent<SceneLinkComponent>();
    SW_REQUIRE_NOT_NULL( pLink );
    pLink->setBoundary( SceneLinkBoundary::Box );
    pLink->setHalfExtents( float3{ 0.5f, 1.0f, 2.0f } );
    pLink->setDestination( pExit->getHandle() );

    // 출구(0,0,3) 는 상자(0,0,0)를 회전 없이 옮긴다 — 뒷면(-Z, 반 깊이 2) 앞 3 m 의 눈은 (0,0,-2)에 선다
    const optional<CameraWindowView> back = SceneLinkViewComponentTestAccess::computeView( *pLink, float3{ 0.0f, 0.0f, -5.0f }, SceneLinkViewFace::Back );
    SW_REQUIRE_TRUE( back.has_value() );
    SW_EXPECT_NEAR( -2.0f, back->_eye._z, 0.001f );
    SW_EXPECT_NEAR( 3.0f, back->_planeDistance, 0.001f );
    SW_EXPECT_NEAR( 0.5f, back->_aspect, 0.001f );
    SW_EXPECT_FALSE( SceneLinkViewComponentTestAccess::computeView( *pLink, float3{ 0.0f, 0.0f, -5.0f }, SceneLinkViewFace::Front ).has_value() );
    const optional<CameraWindowView> right = SceneLinkViewComponentTestAccess::computeView( *pLink, float3{ 2.5f, 0.0f, 0.0f }, SceneLinkViewFace::Right );
    SW_REQUIRE_TRUE( right.has_value() );
    SW_EXPECT_NEAR( 2.0f, right->_planeDistance, 0.001f );
    SW_EXPECT_NEAR( 2.0f, right->_aspect, 0.001f );
}

SW_TEST_FILE_END()
