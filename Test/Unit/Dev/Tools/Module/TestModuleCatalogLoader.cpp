// ModuleCatalogLoaderTest — 실행 파일 옆 매니페스트의 실제 읽기 · 해석(nogpu).
// App 이 ModuleManager 를 통째로 링크해 이 등록이 남는다(`Source/Host/App/CMakeLists.txt` 의 `sw_link_whole_archive`) — Server 는 이 스위트를 돌리지 않는다.
#include "pch.h"

#include "Engine/Module/ModuleCatalog.h"

#include "Dev/Tools/Module/ModuleCatalogLoader.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestModuleCatalogLoader )

using namespace sw;

/**
 * @brief [ModuleCatalogLoaderTest] 이 실행 파일 옆 `Modules/` 를 실제로 읽어 해석한다 - 켜진 모듈은 모두 카탈로그에 있고, 꺼진 목록은 이름 순이다
 * @details 틀린 매니페스트 · 폴더 없음의 오류 길은 이 경로가 실행 파일 위치로 고정이라 여기서 보지 않는다(해석 규칙은 `ModuleCatalogTest`).
 */
SW_TEST_CASE( ModuleCatalogLoaderTest, LoadsManifestsBesideTheExecutable )
{
    ModuleCatalog    catalog;
    ModuleResolution resolution;
    SW_REQUIRE_TRUE( ModuleCatalogLoader::loadAndResolve( static_cast<uint8>( ModuleTarget::Client ), catalog, resolution ) );
    SW_EXPECT_TRUE( catalog.getManifestCount() > 0 );
    SW_EXPECT_FALSE( resolution._listLoadOrder.empty() );
    for ( const string& name : resolution._listLoadOrder )
    {
        SW_EXPECT_NOT_NULL( catalog.findManifest( name ) );
    }
    for ( size_t index = 1; index < resolution._listInactive.size(); ++index )
    {
        SW_EXPECT_FALSE( resolution._listInactive[index]._name < resolution._listInactive[index - 1]._name );
    }
}

SW_TEST_FILE_END()
