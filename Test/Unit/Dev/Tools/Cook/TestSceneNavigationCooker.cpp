// SceneNavigationCookerTest — 내비메시 쿠킹은 지은 씬에서 표면을 찾는다. 프리팹 안에만 있는 표면도 굽는다(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Tools/Cook/CookCache.h"
#include "Dev/Tools/Cook/CookStage.h"
#include "Dev/Tools/Cook/SceneCooker.h"

#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/World/Navigation/NavMeshAsset.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneEngineSubsystems.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Asset/Cook/DerivedDataCacheTestAccess.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/World/Scene/SceneSettingsFixture.h"

SW_TEST_FILE_BEGIN( TestSceneNavigationCooker )

using namespace sw;

namespace
{
    /**
     * @brief 작업 도메인 아래 임시 콘텐츠 루트(`scratch/navmeshcook`)이고, 시작할 때와 사라질 때 지웁니다.
     * @details 쿠커는 `<루트>/<도메인>/resource` 만 훑고, 거기서 얻은 id 를 엔진의 `AssetPaths` 로 다시 읽는다. 작업 도메인 아래 파일만 어느 루트에서 훑어도 제자리로 풀리는 id(`scratch/…`)를 얻는다.
     */
    struct ScratchContentRoot
    {
        AbsolutePath _folder;

        ScratchContentRoot()
            : _folder{ AssetPaths::getScratchFolderPath().join( "navmeshcook" ) }
        {
            (void)FileUtil::removeFolder( _folder ); // 앞 실행이 중단돼 남긴 것
        }
        ~ScratchContentRoot() { (void)FileUtil::removeFolder( _folder ); }
        ScratchContentRoot( const ScratchContentRoot& )            = delete;
        ScratchContentRoot& operator=( const ScratchContentRoot& ) = delete;

        AbsolutePath getDomainFolder() const { return AssetPaths::joinContentPath( _folder, "common" ); }
    };

    struct SceneNavigationCookerTestInternal
    {
        /** @brief 등록된 내비메시 쿠킹 단계를 @p contentRoot 에 돌립니다. 단계가 올라오지 않았으면 비었습니다. */
        [[nodiscard]] static optional<CookStageResult> runStage( const AbsolutePath& contentRoot, const AbsolutePath& cookedDir, const CookCache& cookCache )
        {
            const CookStage* const pStage = NamedEntryRegistry<CookStage>::find( "navmeshes" );
            if ( pStage == nullptr )
                return nullopt;
            const SceneEngineSubsystems     services = SceneEngineSubsystems::makeFromBoundEngine();
            const ShippedRenderFeatureCheck featureCheck;
            return pStage->_pRun( CookStageContext{ contentRoot, cookedDir, cookCache, services, featureCheck } );
        }
    };
} // namespace

/**
 * @brief [SceneNavigationCookerTest] 표면 컴포넌트가 프리팹 안에만 있고 씬 글에는 그 이름이 없어도 내비메시를 굽는다
 * @details 씬 글의 컴포넌트 이름으로 먼저 거르면 이 씬은 건너뛰어 배포에 내비메시가 없다. 변이: 글 거르기를 되살리면 쓴 수가 0 이고 파일이 없다.
 */
SW_TEST_CASE( SceneNavigationCookerTest, SurfaceInsidePrefabIsCooked )
{
    const test::ScopedScratchDomain           domain;
    const string_view                         surfaceObject = "<GameObject _schemaVersion=\"0\" _name=\"Surface\" _bActive=\"true\"><_listComponent>"
                                                              "<NavMeshSurfaceComponent _geometrySource=\"Both\" _boundsHalfExtents=\"0,0,0\"><_listAgentType><item>Humanoid</item></_listAgentType>"
                                                              "<_listExcludeTag /></NavMeshSurfaceComponent></_listComponent></GameObject>";
    StringBuilder<constant::buffer::kMax1024> prefab;
    prefab.appendFormat( "<Prefab formatVersion=\"0\" name=\"Surface\">%#</Prefab>", surfaceObject );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "surface.prefab.xml" ), prefab.view() ).has_value() );

    StringBuilder<constant::buffer::kMax4096> scene;
    scene.appendFormat( "<gameObjects>"
                        "<node id=\"1\" name=\"Ground\"><GameObject _schemaVersion=\"0\" _name=\"Ground\" _bActive=\"true\"><_listComponent>"
                        "<RigidBodyComponent _localPosition=\"0,-0.5,0\" _localRotation=\"0,0,0\" _localScale=\"1,1,1\" _attachOwner=\"None\" _attachComponent=\"None\" _bodyType=\"Static\" "
                        "_layer=\"Default\" _material=\"None\" _mass=\"0\"><_listShape><PhysicsShapeDesc3D _type=\"Box\" _halfExtents=\"10,0.5,10\" _radius=\"0.5\" _halfHeight=\"0.5\" "
                        "_localPosition=\"0,0,0\" _localRotation=\"0,0,0\" _material=\"None\"><_listPoint /><_listIndex /></PhysicsShapeDesc3D></_listShape></RigidBodyComponent>"
                        "</_listComponent></GameObject></node>"
                        "<node id=\"2\" name=\"Surface\" prefab=\"%#\" /></gameObjects>",
                        test::ScopedScratchDomain::makeID( "surface.prefab.xml" ).str() );
    const string sceneXML = test::SceneXMLTestUtil::makeMinimal( "NavPrefab", scene.view() );
    SW_REQUIRE_TRUE( sceneXML.find( "NavMeshSurfaceComponent" ) == string::npos ); // 씬 글에는 표면 이름이 없다
    const ScratchContentRoot content;
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( content.getDomainFolder() ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( content.getDomainFolder().join( "navprefab.scene.xml" ), sceneXML ).has_value() );

    const AbsolutePath cookedDir = test::TestRunner::makeScratchPath( "Cooked" );
    const AbsolutePath root      = test::TestRunner::makeScratchPath( "Store" );
    const CookCache    cookCache{
        root.join( "Record" ), DerivedDataCacheTestAccess::make( vector<DerivedDataLayer>{ DerivedDataLayer{ root.join( "DDC" ), DerivedDataAccess::ReadWrite } }
            )
    };
    const optional<CookStageResult> result = SceneNavigationCookerTestInternal::runStage( content._folder, cookedDir, cookCache );
    SW_REQUIRE_TRUE( result.has_value() );
    SW_EXPECT_EQUAL( 0u, result->_failedCount );
    SW_EXPECT_EQUAL( 1u, result->_writtenCount );
    SW_EXPECT_TRUE( FileUtil::exists( cookedDir.join( NavMeshAsset::makeCookedPath( "scratch/navmeshcook/common/resource/navprefab.scene.xml" ) ) ) );
}

/**
 * @brief [SceneNavigationCookerTest] 결함: 표면이 처음 꺼진 데이터 레이어에만 있는 에이전트 종류는 쿠킹본에 항목이 없는데 쿠킹은 말없이 지나갔다.
 *        쿠킹 실행은 런타임에 굽지 않아 그 레이어를 켜면 그 종류의 내비가 없다(`SceneNavigationSubsystem.CookedNavmeshRefused`) — 쿠킹이 그 씬을 오류로 지게 한다
 * @details 같은 표면을 늘 켜진 씬 오브젝트로 둔 씬은 그대로 굽는다. 변이: 끈 레이어의 표면을 보지 않으면 첫 씬도 실패 수 0 으로 지나간다.
 */
SW_TEST_CASE( SceneNavigationCookerTest, SurfaceOnlyInAnInactiveLayerFailsTheCook )
{
    const string_view ground  = "<node id=\"1\" name=\"Ground\"><GameObject _schemaVersion=\"0\" _name=\"Ground\" _bActive=\"true\"><_listComponent>"
                                "<RigidBodyComponent _localPosition=\"0,-0.5,0\" _localRotation=\"0,0,0\" _localScale=\"1,1,1\" _attachOwner=\"None\" _attachComponent=\"None\" _bodyType=\"Static\" "
                                "_layer=\"Default\" _material=\"None\" _mass=\"0\"><_listShape><PhysicsShapeDesc3D _type=\"Box\" _halfExtents=\"10,0.5,10\" _radius=\"0.5\" _halfHeight=\"0.5\" "
                                "_localPosition=\"0,0,0\" _localRotation=\"0,0,0\" _material=\"None\"><_listPoint /><_listIndex /></PhysicsShapeDesc3D></_listShape></RigidBodyComponent>"
                                "</_listComponent></GameObject></node>";
    const string_view surface = "<GameObject _schemaVersion=\"0\" _name=\"Surface\" _bActive=\"true\"><_listComponent>"
                                "<NavMeshSurfaceComponent _geometrySource=\"Both\" _boundsHalfExtents=\"0,0,0\"><_listAgentType><item>Humanoid</item></_listAgentType>"
                                "<_listExcludeTag /></NavMeshSurfaceComponent></_listComponent></GameObject>";
    test::SceneSettingsFixture settings;
    settings._extraChildren = "<_listDataLayer><SceneDataLayerDef _name=\"Night\" _bInitiallyActive=\"false\" /></_listDataLayer>";
    // 표면 씬 오브젝트의 레이어 칸 @p layerAttribute 만 다른 씬 글을 짓는다.
    const auto makeSceneXML = [&]( string_view name, string_view layerAttribute )
    {
        StringBuilder<constant::buffer::kMax4096> body;
        body.appendFormat( "<gameObjects>%#<node id=\"2\" name=\"Surface\" %#>%#</node></gameObjects>", ground, layerAttribute, surface );
        return test::SceneXMLTestUtil::makeMinimal( name, body.view(), settings );
    };
    const AbsolutePath root = test::TestRunner::makeScratchPath( "LayerStore" );
    const CookCache    cookCache{
        root.join( "Record" ), DerivedDataCacheTestAccess::make( vector<DerivedDataLayer>{ DerivedDataLayer{ root.join( "DDC" ), DerivedDataAccess::ReadWrite } }
            )
    };
    {
        const ScratchContentRoot content;
        SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( content.getDomainFolder() ).has_value() );
        SW_REQUIRE_TRUE( FileUtil::writeFile( content.getDomainFolder().join( "navlayeroff.scene.xml" ), makeSceneXML( "NavLayerOff", "layers=\"Night\"" ) ).has_value() );
        SW_EXPECT_LOG( "SceneNavigationCooker.SurfaceOnlyInInactiveLayer" );
        const optional<CookStageResult> result = SceneNavigationCookerTestInternal::runStage( content._folder, test::TestRunner::makeScratchPath( "LayerCookedOff" ), cookCache );
        SW_REQUIRE_TRUE( result.has_value() );
        SW_EXPECT_EQUAL( 1u, result->_failedCount );
    }
    const ScratchContentRoot content;
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( content.getDomainFolder() ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( content.getDomainFolder().join( "navlayeron.scene.xml" ), makeSceneXML( "NavLayerOn", "" ) ).has_value() );
    const optional<CookStageResult> result = SceneNavigationCookerTestInternal::runStage( content._folder, test::TestRunner::makeScratchPath( "LayerCookedOn" ), cookCache );
    SW_REQUIRE_TRUE( result.has_value() );
    SW_EXPECT_EQUAL( 0u, result->_failedCount ); // 대조: 표면이 늘 켜져 있으면 끈 레이어가 선언돼 있어도 굽는다
    SW_EXPECT_EQUAL( 1u, result->_writtenCount );
}

SW_TEST_FILE_END()
