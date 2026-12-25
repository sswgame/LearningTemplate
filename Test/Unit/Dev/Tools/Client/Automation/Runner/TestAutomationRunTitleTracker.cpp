// AutomationRunTitleTest — 재현 명령(`AutomationRunTitleInput::makeReproduceCommand`): 원본 인자를 옮기되 비밀 값을 가린다.
#include "pch.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationRunTitleTracker.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationScenarioChain.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAutomationRunTitleTracker )

// 이름에 비밀 조각(token · secret · password …)이 없는 비밀 변수다 — 등록 형식(`GlobalVariableType::Secret`)으로만 가려진다.
SW_TEST_GLOBAL_VARIABLE( sw::GlobalSecret, gv_reproduceTestVault, "", "재현 명령 테스트의 비밀 변수" );

/**
 * @brief [AutomationRunTitleTest] 비밀로 등록한 전역 변수의 값은 이름에 비밀 조각이 없어도 재현 명령에서 `REDACTED` 로 가린다. 이름 조각 규칙도 그대로다
 * @details 변이: 이름 조각만 보면 `-gv_reproduceTestVault=…` 의 값이 보고 · 행 덤프 · 로그의 재현 명령에 평문으로 남는다.
 */
SW_TEST_CASE( AutomationRunTitleTest, ReproduceCommandHidesSecretVariables )
{
    sw::AutomationReproduceInput input;
    input._scenarioArgument     = "dev/engine/automation/engine/isolation.scenario.xml";
    input._listOriginalArgument = { "-gv_reproduceTestVault=hunter2", "-apiKey=abc123", "-unattended" };
    const sw::string command    = sw::AutomationRunTitleInput::makeReproduceCommand( input );
    SW_EXPECT_TRUE( command.find( "hunter2" ) == sw::string::npos );
    SW_EXPECT_TRUE( command.find( "-gv_reproduceTestVault=REDACTED" ) != sw::string::npos );
    SW_EXPECT_TRUE( command.find( "abc123" ) == sw::string::npos );
    SW_EXPECT_TRUE( command.find( "-unattended" ) != sw::string::npos );
}

SW_TEST_FILE_END()
