// SceneNavigationCookerTest — 내비메시 쿠킹은 지은 씬에서 표면을 찾는다. 프리팹 안에만 있는 표면도 굽는다(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/TestFramework/TestCaseRegistration.h"

#include "DevTools/Cook/CookStore.h"
#include "DevTools/Cook/SceneNavigationCooker.h"

#include "Engine/Asset/Cook/Tests/DerivedDataCacheTestAccess.h"
#include "Engine/Content/Tests/ScopedScratchDomain.h"
#include "Engine/Navigation/NavMeshAsset.h"
#include "Engine/Object/GameObject/Subsystem/SceneEngineSubsystems.h"

using namespace sw;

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
    SW_REQUIRE_TRUE( FileUtil::writeTextFile( domain.makeDiskPath( "surface.prefab.xml" ), prefab.view() ).has_value() );

    StringBuilder<constant::buffer::kMax4096> scene;
    scene.appendFormat( "<Scene formatVersion=\"0\" name=\"NavPrefab\"><SceneSettings _bStreaming=\"false\" _unloadMargin=\"0\" _maxCellLoadsPerFrame=\"0\" _addToWorldBudgetMicroseconds=\"0\">"
                        "<_cellGrid _cellSize=\"0\" _loadingRadius=\"0\" /></SceneSettings><entities>"
                        "<entity id=\"1\" name=\"Ground\"><GameObject _schemaVersion=\"0\" _name=\"Ground\" _bActive=\"true\"><_listComponent>"
                        "<RigidBodyComponent _localPosition=\"0,-0.5,0\" _localRotation=\"0,0,0\" _localScale=\"1,1,1\" _attachOwner=\"None\" _attachComponent=\"None\" _bodyType=\"Static\" "
                        "_layer=\"Default\" _material=\"None\" _mass=\"0\"><_listShape><PhysicsShapeDesc3D _type=\"Box\" _halfExtents=\"10,0.5,10\" _radius=\"0.5\" _halfHeight=\"0.5\" "
                        "_localPosition=\"0,0,0\" _localRotation=\"0,0,0\" _material=\"None\"><_listPoint /><_listIndex /></PhysicsShapeDesc3D></_listShape></RigidBodyComponent>"
                        "</_listComponent></GameObject></entity>"
                        "<entity id=\"2\" name=\"Surface\" prefab=\"%#\" /></entities></Scene>",
                        test::ScopedScratchDomain::makeID( "surface.prefab.xml" ).str() );
    SW_REQUIRE_TRUE( scene.view().find( "NavMeshSurfaceComponent" ) == string_view::npos ); // 씬 글에는 표면 이름이 없다
    SW_REQUIRE_TRUE( FileUtil::writeTextFile( domain.makeDiskPath( "navprefab.scene.xml" ), scene.view() ).has_value() );

    // 콘텐츠 루트를 도메인 폴더의 부모로 두면 씬의 상대 경로(`testproject/navprefab.scene.xml`)가 붙인 도메인의 id 다.
    const AbsolutePath cookedDir = test::makeScratchPath( "Cooked" );
    const AbsolutePath root      = test::makeScratchPath( "Store" );
    const CookStore    store{
        root.join( "Record" ), DerivedDataCacheTestAccess::make( vector<DerivedDataLayer>{ DerivedDataLayer{ root.join( "DDC" ), DerivedDataAccess::ReadWrite } }
            )
    };
    uint32       failedCount  = 0;
    const uint32 writtenCount = SceneNavigationCooker::cookAll( SceneEngineSubsystems::makeFromBoundEngine(), domain.getFolder().getParent(), cookedDir, store, 0, failedCount );
    SW_EXPECT_EQUAL( 0u, failedCount );
    SW_EXPECT_EQUAL( 1u, writtenCount );
    StringBuilder<constant::buffer::kMax256> sceneID;
    sceneID.appendFormat( "%#/navprefab.scene.xml", test::ScopedScratchDomain::kDomain );
    SW_EXPECT_TRUE( FileUtil::exists( cookedDir.join( NavMeshAsset::makeCookedPath( sceneID.view() ) ) ) );
}
