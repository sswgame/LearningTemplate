// SceneNavigationCookerTest — 내비메시 쿠킹은 지은 씬에서 표면을 찾는다. 프리팹 안에만 있는 표면도 굽는다(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Tools/Cook/CookCache.h"
#include "Dev/Tools/Cook/SceneNavigationCooker.h"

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

    const AbsolutePath cookedDir = test::makeScratchPath( "Cooked" );
    const AbsolutePath root      = test::makeScratchPath( "Store" );
    const CookCache    cookCache{
        root.join( "Record" ), DerivedDataCacheTestAccess::make( vector<DerivedDataLayer>{ DerivedDataLayer{ root.join( "DDC" ), DerivedDataAccess::ReadWrite } }
            )
    };
    uint32       failedCount  = 0;
    const uint32 writtenCount = SceneNavigationCooker::cookAll( SceneEngineSubsystems::makeFromBoundEngine(), content._folder, cookedDir, cookCache, 0, failedCount );
    SW_EXPECT_EQUAL( 0u, failedCount );
    SW_EXPECT_EQUAL( 1u, writtenCount );
    SW_EXPECT_TRUE( FileUtil::exists( cookedDir.join( NavMeshAsset::makeCookedPath( "scratch/navmeshcook/common/resource/navprefab.scene.xml" ) ) ) );
}

SW_TEST_FILE_END()
