// RenderStabilityWatchTest — 렌더 진단 감시 값(`Render.ExposureAdaptation`)은 재지 않은 값을 0 으로 내지 않는다. 0 은 "다 적응했다" 라 `<WaitUntil atMost>` 가 바로 놓인다.
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"

#include "Engine/Rendering/Renderer/Frame/View/RenderConvergenceSample.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestRenderStabilityWatches )

using namespace sw;

/**
 * @brief [RenderStabilityWatchTest] 올린 표본에 잰 노출 적응 값이 없으면 감시 값이 없고, 있으면 그 값이다
 * @details 변이: 감시 값이 늘 참을 돌려주면 첫 단언이 진다(auto_exposure 시나리오의 `camera.cut` 뒤 대기가 적응을 기다리지 않았다).
 */
SW_TEST_CASE( RenderStabilityWatchTest, ExposureAdaptationHasNoValueUntilMeasured )
{
    const AutomationWatchRegistration* const pWatch = AutomationWatchRegistry::find( "Render.ExposureAdaptation" );
    SW_REQUIRE_NOT_NULL( pWatch );
    const AutomationWatchQuery query = AutomationWatchQuery::make( nullptr, {}, {} );
    AutomationWatchValue       value{};

    RenderConvergenceSample sample{};
    RenderConvergenceSample::publish( sample ); // 기록을 버린 뒤 아직 되읽지 않았다
    SW_EXPECT_FALSE( AutomationWatchRegistry::read( *pWatch, query, value ) );

    sample._exposureAdaptationEv = 0.5f;
    sample._bExposureAdaptation  = SW_TRUE;
    RenderConvergenceSample::publish( sample );
    SW_REQUIRE_TRUE( AutomationWatchRegistry::read( *pWatch, query, value ) );
    SW_EXPECT_NEAR( 0.5, value._number, 0.0 );

    RenderConvergenceSample::publish( RenderConvergenceSample{} ); // 뒤 테스트가 보는 엔진 값을 되돌린다
}

SW_TEST_FILE_END()
