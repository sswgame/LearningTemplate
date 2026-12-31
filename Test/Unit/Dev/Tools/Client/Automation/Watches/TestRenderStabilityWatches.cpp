// RenderStabilityWatchTest — 렌더 진단 감시 값과 정착 조건은 재지 않은 값을 0 으로 내지 않는다. 0 은 "다 적응했다" 라 `<WaitUntil atMost>` 가 바로 놓인다.
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Tools/Automation/Interface/AutomationStepRegistry.h"
#include "Dev/Tools/Automation/Interface/AutomationWatchRegistration.h"
#include "Dev/Tools/Automation/Interface/AutomationWatchRegistry.h"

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
    SW_EXPECT_TRUE( pWatch->_bGameClock ); // 이 값의 대기는 실행기가 배속을 건다 — 시나리오가 `gv_timeScale` 로 감싸지 않는다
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

    RenderConvergenceSample::publish( nullopt ); // 뒤 테스트가 보는 엔진 값을 되돌린다
}

/**
 * @brief [RenderStabilityWatchTest] 주 렌더러가 올린 표본이 없으면 감시 값 넷은 값이 없고 정착 조건은 진행 중이다
 * @details 변이: 표본이 없을 때 기본값(0)을 읽으면 `Render.ExposureErrorEv` 가 "다 적응했다" 로, 정착 조건이 "해당 없음" 으로 읽혀 첫 그린 프레임 앞의 사진이 바로 찍힌다.
 */
SW_TEST_CASE( RenderStabilityWatchTest, NothingIsReadBeforeTheFirstSample )
{
    const AutomationWatchQuery query = AutomationWatchQuery::make( nullptr, {}, {} );
    RenderConvergenceSample::publish( nullopt );
    for ( const utf8* pName : { "Render.StillFrames", "Render.ExposureErrorEv", "Render.ExposureAdaptation", "Render.GIError" } )
    {
        const AutomationWatchRegistration* const pWatch = AutomationWatchRegistry::find( pName );
        SW_REQUIRE_NOT_NULL( pWatch );
        AutomationWatchValue value{};
        SW_EXPECT_FALSE( AutomationWatchRegistry::read( *pWatch, query, value ) );
    }
    // 문턱이 없는 조건으로 본다 — 다른 조건은 문턱을 싣지 않은 이 테스트에서 표본과 상관없이 진행 중이다.
    const AutomationBlocker* const pExtraViewDraw = NamedEntryRegistry<AutomationBlocker>::find( "RenderExtraViewDraw" );
    SW_REQUIRE_NOT_NULL( pExtraViewDraw );
    SW_EXPECT_TRUE( pExtraViewDraw->_pReadiness().isWaiting() );

    RenderConvergenceSample::publish( RenderConvergenceSample{} );
    const AutomationWatchRegistration* const pStillFrames = AutomationWatchRegistry::find( "Render.StillFrames" );
    AutomationWatchValue                     value{};
    SW_EXPECT_TRUE( AutomationWatchRegistry::read( *pStillFrames, query, value ) );
    SW_EXPECT_FALSE( pExtraViewDraw->_pReadiness().isWaiting() );
    RenderConvergenceSample::publish( nullopt ); // 뒤 테스트가 보는 엔진 값을 되돌린다
}

SW_TEST_FILE_END()
