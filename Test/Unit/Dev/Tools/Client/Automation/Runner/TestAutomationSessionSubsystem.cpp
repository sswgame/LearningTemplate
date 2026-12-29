// AutomationSessionTest — 무인 실행의 내보내기 판정(`AutomationSessionSubsystem::isPresentSkippable`)을 본다.
#include "pch.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationSessionSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestAutomationSessionSubsystem )

using namespace sw;

namespace
{
    /** @struct AutomationSessionSubsystemTestAccess @brief `AutomationSessionSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AutomationSessionSubsystemTestAccess
    {
        static constexpr const utf8* kIsPresentSkippable = "isPresentSkippable";

        static bool isPresentSkippable( bool bUnattended, bool bPresents, bool bFrameCaptureAttached ) { return test::ReflectedMethod<bool( bool, bool, bool )>::callStatic<AutomationSessionSubsystem>( kIsPresentSkippable, bUnattended, bPresents, bFrameCaptureAttached ); }
    };
} // namespace

/**
 * @brief [AutomationSessionTest] 내보내기를 건너뛰는 것은 보는 사람이 없을 때뿐이다 — 캡처 도구가 붙으면 무인 실행도 내보낸다
 * @details RenderDoc 은 Present 사이를 한 프레임으로 캡처한다. 건너뛰면 무인 실행의 `renderdoc.capture` 가 캡처 파일을 만들지 못한다.
 */
SW_TEST_CASE( AutomationSessionTest, PresentIsSkippedOnlyWhenNothingWatches )
{
    SW_EXPECT_TRUE( AutomationSessionSubsystemTestAccess::isPresentSkippable( true, false, false ) );
    SW_EXPECT_FALSE( AutomationSessionSubsystemTestAccess::isPresentSkippable( true, false, true ) );   // 캡처 도구
    SW_EXPECT_FALSE( AutomationSessionSubsystemTestAccess::isPresentSkippable( true, true, false ) );   // present="true"
    SW_EXPECT_FALSE( AutomationSessionSubsystemTestAccess::isPresentSkippable( false, false, false ) ); // 지켜보는 실행
}

SW_TEST_FILE_END()
