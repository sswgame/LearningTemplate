#include "pch.h"

#include "Dev/Tools/Automation/AutomationRunnerParams.h"
#include "Dev/Tools/Automation/Interface/AutomationScenario.h"
#include "Dev/Tools/Automation/Interface/AutomationStepParams.h"
#include "Dev/Tools/Automation/Interface/AutomationStepRegistry.h"

#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/FormatRoundTripTestUtil.h"

SW_TEST_FILE_BEGIN( TestAutomationStepDesc )

using namespace sw;

namespace
{
    struct AutomationStepDescTestUtil
    {
        static bool               run( IAutomationStepContext&, const AutomationStep& ) { return true; }
        static expected<void>     prepare( IAutomationStepContext&, const AutomationStep& ) { return {}; }
        static AutomationStepReadiness hold( IAutomationStepContext&, const AutomationStep&, InputSubsystem& ) { return AutomationStepReadiness::Run; }
        static bool               needsStable( const AutomationStep& step ) { return step._frameIndex == 0; }
        static optional<string>   declaredLog( const AutomationStep& ) { return {}; }
    };
} // namespace

/**
 * @brief [AutomationStepParamsTest] 선택 항목을 적지 않으면 틱 뒤에 도는 평범한 단계이고, 적은 항목은 다른 칸을 건드리지 않고 등록 칸으로 가는지 검증
 */
SW_TEST_CASE( AutomationStepParamsTest, ParamsReachTheirRegistrationProperties )
{
    using Util = AutomationStepDescTestUtil;

    const AutomationStepRegistration plain{ AutomationStepDesc{}, "Plain", &Util::run, AutomationStepSchema{},AutomationReadSource::Simulation };
    SW_EXPECT_TRUE( plain._pPrepare == nullptr );
    SW_EXPECT_TRUE( plain._pStepReadiness == nullptr );
    SW_EXPECT_FALSE( plain._bBeforeInput );
    SW_EXPECT_FALSE( plain._bUsesDesktop );
    SW_EXPECT_TRUE( plain._wallBudget == Duration::zero() );
    SW_EXPECT_TRUE( plain._source == AutomationReadSource::Simulation );
    SW_EXPECT_TRUE( plain._pNeedsRenderStable == nullptr );
    SW_EXPECT_TRUE( plain._pDeclaredLog == nullptr );
    SW_EXPECT_TRUE( plain._reference == AutomationStepReference::None );
    SW_EXPECT_FALSE( plain._bPressDuration );
    SW_EXPECT_FALSE( plain._bEndsWithPass );
    SW_EXPECT_FALSE( plain._bReadsFrameHistory );
    SW_EXPECT_FALSE( plain._bWaitsUntilStable );
    SW_EXPECT_FALSE( plain._bWritesImage );
    SW_EXPECT_FALSE( plain._bImageComparison );
    SW_EXPECT_FALSE( plain._bReadOnly ); // 적지 않은 단계는 상태를 바꾸는 것으로 본다
    AutomationStep step;
    SW_EXPECT_FALSE( plain.needsRenderStable( step ) ); // 묻는 함수가 없으면 정착을 기다리지 않는다

    const AutomationStepRegistration full{ AutomationStepDesc{}.withPrepare( &Util::prepare ).withStepReadiness( &Util::hold ).withBeforeInput().withDesktop().withWallBudget( Duration::fromSeconds( 7 ) ), "Full", &Util::run, AutomationStepSchema{},AutomationReadSource::Render };
    SW_EXPECT_TRUE( full._pPrepare == &Util::prepare );
    SW_EXPECT_TRUE( full._pStepReadiness == &Util::hold );
    SW_EXPECT_TRUE( full._bBeforeInput );
    SW_EXPECT_TRUE( full._bUsesDesktop );
    SW_EXPECT_TRUE( full._wallBudget == Duration::fromSeconds( 7 ) );
    SW_EXPECT_TRUE( full._source == AutomationReadSource::Render );

    const AutomationStepRegistration waitOnly{ AutomationStepDesc{}.withStepReadiness( &Util::hold ), "Wait", nullptr, AutomationStepSchema{},AutomationReadSource::Simulation };
    SW_EXPECT_TRUE( waitOnly.isWaitOnly() );
    SW_EXPECT_FALSE( full.isWaitOnly() );
}

/**
 * @brief [AutomationStepParamsTest] 실행기 · 시작 검사가 단계마다 다르게 다루는 속성이 이름이 아니라 등록 칸으로 가고, 다른 칸을 건드리지 않는지 검증
 */
SW_TEST_CASE( AutomationStepParamsTest, TraitsReachTheirRegistrationProperties )
{
    using Util = AutomationStepDescTestUtil;

    const AutomationStepDesc desc = AutomationStepDesc{}
                                        .withRenderStableWait( &Util::needsStable )
                                        .withLogDeclaration( &Util::declaredLog )
                                        .withReference( AutomationStepReference::DevCommandLine )
                                        .withPressDuration()
                                        .withPassEnd()
                                        .withFrameHistory()
                                        .withStableWait()
                                        .withImageOutput()
                                        .withImageComparison()
                                        .withReadOnly();
    const AutomationStepRegistration traits{ desc, "Traits", &Util::run, AutomationStepSchema{},AutomationReadSource::Simulation };
    SW_EXPECT_TRUE( traits._pNeedsRenderStable == &Util::needsStable );
    SW_EXPECT_TRUE( traits._pDeclaredLog == &Util::declaredLog );
    SW_EXPECT_TRUE( traits._reference == AutomationStepReference::DevCommandLine );
    SW_EXPECT_TRUE( traits._bPressDuration );
    SW_EXPECT_TRUE( traits._bEndsWithPass );
    SW_EXPECT_TRUE( traits._bReadsFrameHistory );
    SW_EXPECT_TRUE( traits._bWaitsUntilStable );
    SW_EXPECT_TRUE( traits._bWritesImage );
    SW_EXPECT_TRUE( traits._bImageComparison );
    SW_EXPECT_TRUE( traits._bReadOnly );
    SW_EXPECT_TRUE( traits._pPrepare == nullptr );
    SW_EXPECT_FALSE( traits._bBeforeInput );

    AutomationStep step;
    SW_EXPECT_TRUE( traits.needsRenderStable( step ) ); // 묻는 함수가 단계마다 답한다
    step._frameIndex = 1;
    SW_EXPECT_FALSE( traits.needsRenderStable( step ) );
}

/**
 * @brief [AutomationStepParamsTest] 스키마 검사 함수가 모르는 속성을 거절하고 스키마에 맞는 단계를 통과시키는지 검증
 */
SW_TEST_CASE( AutomationStepParamsTest, ValidatePropertiesFollowsTheSchema )
{
    AutomationStep step;
    step._type                        = "Pass";
    const AutomationStepSchema schema = AutomationStepSchema::of<AutomationNoParams>();
    SW_EXPECT_TRUE( schema.validate( step ).has_value() );

    step.setAttribute( "unknown", "1" );
    const expected<void> rejected = schema.validate( step );
    SW_REQUIRE_FALSE( rejected.has_value() );
    SW_EXPECT_TRUE( rejected.error().detail().find( "unknown" ) != string_view::npos );

    // 공용 머리 이름은 `XMLFields` 가 칸이 아니어도 넘기지만 단계에서는 오타다
    AutomationStep headerStep;
    headerStep._type = "Pass";
    headerStep.setAttribute( "id", "1" );
    SW_EXPECT_FALSE( schema.validate( headerStep ).has_value() );

    // 인자 이름은 단계를 돌리지 않고 스키마의 형식에서 안다
    const TypeInfo& screenshot = AutomationStepSchema::of<AutomationScreenshotParams>()._pParamsType();
    SW_EXPECT_TRUE( XMLFields::isFieldName( screenshot, "stability" ) );
    SW_EXPECT_FALSE( XMLFields::isFieldName( screenshot, "unknown" ) );
}

/**
 * @brief [AutomationStepParamsTest] `<Screenshot stability>` 는 열거자 철자 그대로만 받고, 적지 않으면 Render 다 — 모르는 값은 읽기에서 진다
 */
SW_TEST_CASE( AutomationStepParamsTest, ScreenshotStabilityReadsEnumeratorNames )
{
    AutomationStep step;
    step._type = "Screenshot";
    step.setAttribute( "file", "a.ppm" );
    const expected<AutomationScreenshotParams> render = step.readProperties<AutomationScreenshotParams>();
    SW_REQUIRE_TRUE( render.has_value() );
    SW_EXPECT_TRUE( render->_stability == AutomationScreenshotStability::Render );

    step.setAttribute( "stability", "None" );
    const expected<AutomationScreenshotParams> none = step.readProperties<AutomationScreenshotParams>();
    SW_REQUIRE_TRUE( none.has_value() );
    SW_EXPECT_TRUE( none->_stability == AutomationScreenshotStability::None );

    SW_EXPECT_LOG( "Serialization.UnknownEnumerator" );
    step.setAttribute( "stability", "assets" );
    SW_EXPECT_FALSE( step.readProperties<AutomationScreenshotParams>().has_value() );
}

/** @brief [AutomationStepParamsTest] 단계 원소의 속성은 열린 이름 목록으로 읽고 쓰고 다시 읽어도 같다 */
SW_TEST_CASE( AutomationStepParamsTest, StepAttributesSurviveRewrite )
{
    FormatRoundTripTestUtil::expectXMLSurvivesRewrite( "sw::AutomationStepAttributes", R"(<WaitUntil condition="ready" frames="3"/>)" );
}

SW_TEST_FILE_END()
