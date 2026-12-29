#include "pch.h"

#include "Core/Registry/RegistrationList.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Tools/Client/Automation/ScenarioFileCheck.h"

SW_TEST_FILE_BEGIN( TestEditorScenarioFiles )

using namespace sw;

// 편집기 시나리오를 실행 없이 실행기의 읽기 · 단계 검사에 넣는다 — 편집기 단계는 편집기 모듈이 등록하므로 엔진의 ScenarioFilesTest 가 아니라 여기서 본다.
SW_TEST_CASE( EditorScenarioFilesTest, AllEditorScenariosParseResolveAndValidate )
{
    const ModuleLoaderSubsystem* const pModuleLoader = editor::EditorSubsystem::findSubsystem<ModuleLoaderSubsystem>(); // 선택: 호스트 없는 하니스에는 없다 — 모듈을 요구하는 시나리오는 이름 검사를 건너뛴다
    SW_EXPECT_TRUE( test::ScenarioFileCheck::validateFolder( "dev/editor/automation/engine/editor/state_dir", pModuleLoader ) ); // 두 프로세스가 같은 상태 폴더를 이어 쓰는 쌍
    // 도메인마다의 편집기 시나리오(편집기 체인이 함께 돈다)와 편집기를 켜고 혼자 도는 데스크톱 시나리오(플레이 중 리로드 — Test/Integration/Scenario 가 따로 등록한다).
    // 묶음마다 있지는 않지만 도메인 전체로는 하나 이상 있어야 한다.
    const AbsolutePath& contentRoot = editor::EditorSubsystem::getSubsystem<AssetPaths>().getRootFolderPath();
    for ( const string_view domain : { "editor", "engine", "game" } )
    {
        bool bAnyScenario = false;
        for ( const string_view subFolder : { "editor", "desktop/editor" } )
        {
            for ( const string& folder : test::ScenarioFileCheck::listAutomationFolders( contentRoot, domain, subFolder ) )
            {
                bAnyScenario = test::ScenarioFileCheck::validateFolder( folder, pModuleLoader ) || bAnyScenario;
            }
        }
        SW_EXPECT_TRUE( bAnyScenario );
    }
}

SW_TEST_FILE_END()
