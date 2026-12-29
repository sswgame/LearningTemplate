#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationScenario.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetPaths.h"

#include "Foundation/Reflection/ReflectionValidation.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ValidationContextTestAccess.h"

SW_TEST_FILE_BEGIN( TestAutomationScratch )

// AutomationScratchTest — 작업 도메인(`scratch/`)이 이 프로세스의 실행 뿌리 아래로 풀린다. 나란히 도는 실행(백엔드마다 하나)의 사본이 이 프로세스의 콘텐츠 트리에 없는 근거다(nogpu).

/**
 * @brief [AutomationScratchTest] 사본 id 는 적은 그대로 실행 뿌리 아래 디스크 자리로 풀리고, 그 자리는 다시 같은 id 로 돌아온다. 콘텐츠 트리(`Content/`) 안이 아니다
 * @details 변이: 작업 도메인을 콘텐츠 루트 아래(예전 `scratch/` 자리)로 풀면 둘째 · 셋째 단언이 진다 — 그 자리는 같은 체크아웃의 모든 App 이 나눠 썼다.
 */
SW_TEST_CASE( AutomationScratchTest, ScratchDomainLivesUnderTheRunRoot )
{
    const sw::AssetPaths&            paths = sw::engine::EngineScopeUtil::getSubsystem<sw::AssetPaths>();
    const sw::optional<sw::DiskPath> file  = paths.toDiskPath( "scratch/assetmanage/probe.material" );
    SW_REQUIRE_TRUE( file.has_value() );
    SW_EXPECT_TRUE( sw::PathUtil::isPathUnderRoot( sw::ProcessRoots::get()._run.str(), file->str(), sw::RootInclusion::ExcludeRoot ) );
    SW_EXPECT_FALSE( sw::PathUtil::isPathUnderRoot( sw::ProcessRoots::get()._content.str(), file->str(), sw::RootInclusion::IncludeRoot ) );
    SW_EXPECT_EQUAL( sw::string( "scratch/assetmanage/probe.material" ), paths.toAssetID( *file ) );
    // 가져오기 그릇 아래 토막 이름도 그대로다(예전 pid 꼬리는 `scratch/import/<이름>_p<pid>` 였다)
    const sw::optional<sw::DiskPath> imported = paths.toDiskPath( "scratch/import/editor.flow_import/a.prefab.xml" );
    SW_REQUIRE_TRUE( imported.has_value() );
    SW_EXPECT_EQUAL( sw::string( "scratch/import/editor.flow_import/a.prefab.xml" ), paths.toAssetID( *imported ) );
}

/**
 * @brief [AutomationScratchTest] 예전 자리(콘텐츠 루트의 `scratch/`)에 남은 찌꺼기는 에셋 id 가 아니다 — 같은 id 의 실행 뿌리 사본과 섞이지 않는다
 * @details 변이: `toAssetID` 가 콘텐츠 루트 아래 `scratch/` 를 id 로 돌려주면 에디터 감시가 찌꺼기 사건을 이 실행의 사본 사건으로 읽는다.
 */
SW_TEST_CASE( AutomationScratchTest, LeftoversUnderTheContentTreeAreNotScratchIDs )
{
    const sw::AssetPaths&  paths    = sw::engine::EngineScopeUtil::getSubsystem<sw::AssetPaths>();
    const sw::AbsolutePath leftover = paths.getRootFolderPath().join( sw::AssetPaths::getDomainName( sw::AssetDomainRole::Scratch ) ).join( "assetmanage_p12/probe.material" );
    SW_EXPECT_TRUE( paths.toAssetID( leftover ).empty() );
}

/**
 * @brief [AutomationScratchTest] 역할 질의는 `ContentFolders.json` 의 `_domainRoles` · `_typeFolders` 이름을 그대로 준다 — 시나리오 XML · 기존 id 가 이 이름을 적는다
 * @details 변이: 표의 이름을 바꾸면 이 단언이 지고, 시나리오 `as="scratch/…"` 는 읽기 검사(`AutomationScratchFolder::validate`)가 거절한다(아래 케이스).
 */
SW_TEST_CASE( AutomationScratchTest, DomainRolesMatchTheContentFoldersTable )
{
    SW_EXPECT_EQUAL( sw::string_view( "scratch" ), sw::AssetPaths::getDomainName( sw::AssetDomainRole::Scratch ) );
    SW_EXPECT_EQUAL( sw::string_view( "scratch/import" ), sw::AssetPaths::getDomainName( sw::AssetDomainRole::ImportScratch ) );
    SW_EXPECT_EQUAL( sw::string_view( "raw" ), sw::AssetPaths::getDomainName( sw::AssetDomainRole::ImportSource ) );
    SW_EXPECT_EQUAL( sw::string_view( "automation" ), sw::AssetPaths::getDomainName( sw::AssetDomainRole::Automation ) );
    SW_EXPECT_EQUAL( sw::string_view( "autosave" ), sw::AssetPaths::getDomainName( sw::AssetDomainRole::Autosave ) );
    SW_EXPECT_EQUAL( sw::string_view( "fixture" ), sw::AssetPaths::getDomainName( sw::AssetDomainRole::ScenarioFixture ) );
}

/**
 * @brief [AutomationScratchTest] `<Scratch as>` 의 앞머리가 표의 사본 도메인 이름과 다르면 읽기 검사가 이유(표 이름)와 함께 거절한다
 * @details 변이: 검사가 앞머리를 보지 않으면 사본이 콘텐츠 트리 쪽 도메인에 써 추적 중인 에셋을 바꾼다.
 */
SW_TEST_CASE( AutomationScratchTest, ScratchFolderOutsideTheTableDomainIsRefused )
{
    const sw::AutomationScratchFolder good{ "dev/editor/automation/engine/editor/asset_manage", "scratch/assetmanage" };
    sw::ValidationContext             goodContext;
    good.validate( goodContext );
    SW_EXPECT_FALSE( goodContext.hasError() );

    const sw::AutomationScratchFolder wrong{ "dev/editor/automation/engine/editor/asset_manage", "temp/assetmanage" };
    sw::ValidationContext             wrongContext;
    wrong.validate( wrongContext );
    SW_REQUIRE_EQUAL( 1u, sw::ValidationContextTestAccess::countWithLogID( wrongContext, "AutomationScratch.Invalid" ) );
    SW_EXPECT_TRUE( wrongContext.joinMessages().find( "ContentFolders.json" ) != sw::string::npos );
}

SW_TEST_FILE_END()
