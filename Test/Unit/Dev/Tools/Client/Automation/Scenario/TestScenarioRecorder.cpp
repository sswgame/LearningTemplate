#include "pch.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationScenario.h"
#include "Dev/Tools/Client/Automation/Scenario/ScenarioRecorder.h"

#include "Engine/Platform/Input/RawInputEvent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestScenarioRecorder )

using namespace sw;

namespace
{
    /** @struct ScenarioRecorderTestAccess @brief `ScenarioRecorder` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ScenarioRecorderTestAccess
    {
        static constexpr const utf8* kToScenarioXML = "toScenarioXML";

        static ScenarioRecorder::RecordOutput toScenarioXML( const vector<ReplayRawInputFrame>& listFrame, const ScenarioRecorder::RecordParams& settings ) { return test::ReflectedMethod<ScenarioRecorder::RecordOutput( const vector<ReplayRawInputFrame>&, const ScenarioRecorder::RecordParams& )>::callStatic<ScenarioRecorder>( kToScenarioXML, listFrame, settings ); }
    };
} // namespace

// 녹화한 프레임 사이의 간격은 고정 대기(`<Wait>`)가 아니라 그리지 않고 진행하는 고정 걸음(`<AdvanceSimulation>`)으로 쓴다 — 쓴 글이 그대로 읽히고, 단계는 녹화한 프레임에 놓인다.
SW_TEST_CASE( ScenarioRecorderTest, GapsBetweenRecordedFramesBecomeAdvanceSimulation )
{
    vector<ReplayRawInputFrame> listFrame( 4 );
    listFrame[0]._listRawEvent.push_back( RawInputEvent::makeKeyDown( Key::A ) );
    listFrame[3]._listRawEvent.push_back( RawInputEvent::makeKeyUp( Key::A ) );
    ScenarioRecorder::RecordParams settings;
    settings._firstFrame = 1;

    const ScenarioRecorder::RecordOutput output = ScenarioRecorderTestAccess::toScenarioXML( listFrame, settings );
    SW_EXPECT_EQUAL( 2u, output._writtenStepCount );
    SW_EXPECT_TRUE( output._xmlText.find( "<Wait" ) == string::npos );
    SW_EXPECT_TRUE( output._xmlText.find( "<AdvanceSimulation frames=\"1\"" ) != string::npos );  // 프레임 0 → 첫 녹화 프레임(1)
    SW_EXPECT_TRUE( output._xmlText.find( "<AdvanceSimulation frames=\"3\"" ) != string::npos );  // 누름(1) → 뗌(4)
    SW_EXPECT_TRUE( output._xmlText.find( "<AdvanceSimulation frames=\"10\"" ) != string::npos ); // 마지막 입력 → Pass(꼬리 10 프레임)

    AutomationScenario   scenario;
    const expected<void> parsed = scenario.parse( output._xmlText, "recorded.scenario.xml" );
    SW_REQUIRE_TRUE( parsed.has_value() );
    const vector<AutomationStep>& listStep = scenario.getSteps();
    SW_REQUIRE_TRUE( listStep.size() == 3u ); // Press · Release · Pass
    SW_EXPECT_EQUAL( 1u, listStep[0]._frameIndex );
    SW_EXPECT_EQUAL( 4u, listStep[1]._frameIndex );
    SW_EXPECT_EQUAL( 14u, listStep[2]._frameIndex );
    SW_EXPECT_EQUAL( 2u, scenario.findAdvanceSimulationFramesStartingAt( 2 ) ); // 누름 뒤 2 · 3 프레임을 그리지 않고 흘린다
    SW_EXPECT_EQUAL( string( "Press" ), listStep[0]._type );                   // 입력 맵이 없으면 슬롯 단계다
    SW_EXPECT_EQUAL( string( "Release" ), listStep[1]._type );
}

// 녹화 출력은 `Automation/` 아래 이름이 있는 `.scenario.xml` 상대 경로만 받는다.
SW_TEST_CASE( ScenarioRecorderTest, OutputPathMustBeAScenarioUnderTheAutomationFolder )
{
    SW_EXPECT_TRUE( ScenarioRecorder::isAllowedOutputPath( "Automation/a.scenario.xml" ) );
    SW_EXPECT_TRUE( ScenarioRecorder::isAllowedOutputPath( "Automation/Recorded/b.scenario.xml" ) );
    SW_EXPECT_FALSE( ScenarioRecorder::isAllowedOutputPath( "Automation/.scenario.xml" ) ); // 이름이 없다
    SW_EXPECT_FALSE( ScenarioRecorder::isAllowedOutputPath( "AutomationX/a.scenario.xml" ) );
    SW_EXPECT_FALSE( ScenarioRecorder::isAllowedOutputPath( "Automation/a.xml" ) );
    SW_EXPECT_FALSE( ScenarioRecorder::isAllowedOutputPath( "Automation/../a.scenario.xml" ) );
    SW_EXPECT_FALSE( ScenarioRecorder::isAllowedOutputPath( "Other/a.scenario.xml" ) );
}

SW_TEST_FILE_END()
