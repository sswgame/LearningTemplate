// AutomationSessionTest — 무인 실행의 내보내기 판정(`AutomationSessionSubsystem::isPresentSkippable`)을 본다.
#include "pch.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationSessionSubsystem.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAutomationSessionSubsystem )

using namespace sw;

/**
 * @brief [AutomationSessionTest] 내보내기를 건너뛰는 것은 보는 사람이 없을 때뿐이다 — 캡처 도구가 붙으면 무인 실행도 내보낸다
 * @details RenderDoc 은 Present 사이를 한 프레임으로 캡처한다. 건너뛰면 무인 실행의 `renderdoc.capture` 가 캡처 파일을 만들지 못한다.
 */
SW_TEST_CASE( AutomationSessionTest, PresentIsSkippedOnlyWhenNothingWatches )
{
    SW_EXPECT_TRUE( AutomationSessionSubsystem::isPresentSkippable( true, false, false ) );
    SW_EXPECT_FALSE( AutomationSessionSubsystem::isPresentSkippable( true, false, true ) );  // 캡처 도구
    SW_EXPECT_FALSE( AutomationSessionSubsystem::isPresentSkippable( true, true, false ) );  // present="true"
    SW_EXPECT_FALSE( AutomationSessionSubsystem::isPresentSkippable( false, false, false ) ); // 지켜보는 실행
}

SW_TEST_FILE_END()
