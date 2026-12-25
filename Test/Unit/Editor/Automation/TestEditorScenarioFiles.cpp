#include "pch.h"

#include "Core/Registry/RegistrationList.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Tools/Client/Automation/ScenarioFileCheck.h"

SW_TEST_FILE_BEGIN( TestEditorScenarioFiles )

using namespace sw;

// 편집기 시나리오를 실행 없이 실행기의 읽기 · 단계 검사에 넣는다 — 편집기 단계는 편집기 모듈이 등록하므로 엔진의 ScenarioFilesTest 가 아니라 여기서 본다.
SW_TEST_CASE( EditorScenarioFilesTest, AllEditorScenariosParseResolveAndValidate )
{
    const ModuleLoaderSubsystem* const pModuleLoader = editor::findSubsystem<ModuleLoaderSubsystem>(); // 선택: 호스트 없는 하니스에는 없다 — 모듈을 요구하는 시나리오는 이름 검사를 건너뛴다
    SW_EXPECT_TRUE( test::validateScenarioFolder( "dev/automation/engine/editor", pModuleLoader ) );
    SW_EXPECT_TRUE( test::validateScenarioFolder( "dev/automation/engine/editor/state_dir", pModuleLoader ) ); // 두 프로세스가 같은 상태 폴더를 이어 쓰는 쌍
    // 게임의 편집기 시나리오(편집기 체인이 함께 돈다)와 편집기를 켜고 혼자 도는 데스크톱 시나리오(플레이 중 리로드 — Test/Integration/Scenario 가 따로 등록한다).
    // 묶음마다 있지는 않지만 게임 전체로는 하나 이상 있어야 한다.
    const AbsolutePath& contentRoot   = editor::getSubsystem<AssetPaths>().getRootFolderPath();
    bool                bGameScenario = false;
    for ( const string& folder : test::listGameAutomationFolders( contentRoot, "editor" ) )
    {
        bGameScenario = test::validateScenarioFolder( folder, pModuleLoader ) || bGameScenario;
    }
    for ( const string& folder : test::listGameAutomationFolders( contentRoot, "desktop/editor" ) )
    {
        bGameScenario = test::validateScenarioFolder( folder, pModuleLoader ) || bGameScenario;
    }
    SW_EXPECT_TRUE( bGameScenario );
}

SW_TEST_FILE_END()
