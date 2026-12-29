#include "pch.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationRunnerParams.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationStepParams.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationStepRegistry.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationRunner.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationStepArgsUtil.h"
#include "Dev/Tools/Client/Automation/Scenario/AutomationEnvironmentSteps.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Engine/Diagnostics/Automation/AutomationTestParamsTestAccess.h"
#include "Unit/Dev/Tools/Client/Automation/ScenarioFileCheck.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestScenarioFiles )

using namespace sw;

namespace
{
    /** @struct AutomationScenarioTestAccess @brief `AutomationScenario` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AutomationScenarioTestAccess
    {
        static constexpr const utf8* kIsAdvanceSimulationFrame = "isAdvanceSimulationFrame";
        static constexpr const utf8* kHasDrawnResultReaderFrom = "hasDrawnResultReaderFrom";

        static bool isAdvanceSimulationFrame( const AutomationScenario& self, uint32 frameIndex ) { return test::ReflectedMethod<bool( uint32 )>::call( self, kIsAdvanceSimulationFrame, frameIndex ); }
        static bool hasDrawnResultReaderFrom( const AutomationScenario& self, size_t firstStepIndex ) { return test::ReflectedMethod<bool( size_t )>::call( self, kHasDrawnResultReaderFrom, firstStepIndex ); }
    };
} // namespace

// 실행 없이 모든 시나리오를 실행기의 읽기 · 단계 검사(`AutomationRunner::prepare` 앞부분)에 넣는다 — 엔진 · 게임 도메인의 자동화 묶음마다(하위 폴더 포함).
SW_TEST_CASE( ScenarioFilesTest, AllScenariosParseResolveAndValidate )
{
    const ModuleLoaderSubsystem* const pModuleLoader = engine::EngineScopeUtil::findSubsystem<ModuleLoaderSubsystem>(); // 선택: 호스트 없는 하니스에는 없다 — 모듈을 요구하는 시나리오는 이름 검사를 건너뛴다
    for ( const string_view domain : { "engine", "game" } )
    {
        bool bAnyScenario = false; // 묶음마다는 시나리오가 없어도 되지만 도메인 전체에 하나도 없으면 폴더를 잘못 짚었다
        for ( const string& groupFolder : test::ScenarioFileCheck::listAutomationFolders( engine::EngineScopeUtil::getSubsystem<AssetPaths>().getRootFolderPath(), domain, {} ) )
        {
            bAnyScenario = test::ScenarioFileCheck::validateFolder( groupFolder, pModuleLoader ) || bAnyScenario;
            // desktop: 혼자 도는 데스크톱 시나리오(Test/Integration/Scenario 가 따로 등록한다), sequence: 두 번 기동 쌍, showcase: 따로 띄우는 쇼케이스 씬, load: 부하 측정, net_pair: 여러 프로세스(Test/Integration/Network),
            // render · rhi_swap: 조건이 붙은 시나리오, debugger · web: 도구가 띄우는 것(Config/Verify/ManualScenarios.json) — 손으로만 도는 것일수록 여기서 이름(감시 값 · 명령)이 썩지 않는지 본다
            for ( const string_view subFolder : { "desktop", "sequence", "showcase", "load", "net_pair", "render", "rhi_swap", "debugger", "web" } )
            {
                StringBuilder<constant::buffer::kMax256> folder;
                folder.appendFormat( "%#/%#", groupFolder, subFolder );
                (void)test::ScenarioFileCheck::validateFolder( folder.view(), pModuleLoader );
            }
        }
        SW_EXPECT_TRUE( bAnyScenario );
    }
}

// 벽시계 배율은 0 · 음수 · NaN 을 받지 않는다 - 받으면 모든 벽시계 시한이 0 이 되어 시나리오마다 첫 프레임에 시한으로 졌다(변이: 범위 없는 변수로 되돌리면 첫 두 단언이 진다).
SW_TEST_CASE( ScenarioFilesTest, WallScaleRejectsNonPositiveValues )
{
    GlobalVariableManager& variables = engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>();
    SW_EXPECT_FALSE( variables.setValueFromString( "gv_scenarioWallScale", "0" ) );
    SW_EXPECT_FALSE( variables.setValueFromString( "gv_scenarioWallScale", "-1" ) );
    SW_EXPECT_FALSE( variables.setValueFromString( "gv_scenarioWallScale", "nan" ) );
    SW_EXPECT_TRUE( AutomationRunner::scaleWallTime( Duration::fromSeconds( 1 ) ) > Duration::zero() );
}

// 개발 명령 줄의 `{gv_…}` 은 그 전역 변수의 값이다 - 실행마다 다른 주소를 시나리오에 적지 않는다. 없는 변수 · 안 닫힌 자리는 오류다.
SW_TEST_CASE( ScenarioFilesTest, DevCommandLineTakesGlobalVariables )
{
    const expected<string> plain = AutomationEnvironmentSteps::expandVariables( "hub.attack 100000" );
    SW_REQUIRE_TRUE( plain.has_value() );
    SW_EXPECT_EQUAL( string( "hub.attack 100000" ), *plain );
    StringBuilder<constant::buffer::kMax64> wanted;
    wanted.appendFormat( "a%#b c", engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>().findVariable( "gv_standardInputCommands" )->getValueAsString() );
    const expected<string> expanded = AutomationEnvironmentSteps::expandVariables( "a{gv_standardInputCommands}b c" );
    SW_REQUIRE_TRUE( expanded.has_value() );
    SW_EXPECT_EQUAL( wanted.toString(), *expanded );
    SW_EXPECT_FALSE( AutomationEnvironmentSteps::expandVariables( "a {gv_noSuchVariable}" ).has_value() );
    SW_EXPECT_FALSE( AutomationEnvironmentSteps::expandVariables( "a {gv_standardInputCommands" ).has_value() );
}

// `<DevCommand>` 단계는 결과 형식으로만 판정한다 - 실패 문구를 담은 답 글도 성공이고, 실패는 기대가 Failed 일 때만 통과다. 까닭이 빈 실패는 사용법을 적는다.
SW_TEST_CASE( ScenarioFilesTest, DevCommandStepJudgesByResultType )
{
    const DevCommandResult succeeded = DevCommandReply::ok( "camera.preset: no director" );
    const DevCommandResult failed    = DevCommandFailure::make( "no director" );
    const DevCommandResult refused   = DevCommandFailure::invalidArguments();

    SW_EXPECT_FALSE( AutomationEnvironmentSteps::findDevCommandMismatch( succeeded, AutomationDevCommandResult::Succeeded, "usage" ).has_value() );
    SW_EXPECT_TRUE( AutomationEnvironmentSteps::findDevCommandMismatch( succeeded, AutomationDevCommandResult::Failed, "usage" ).has_value() );
    SW_EXPECT_FALSE( AutomationEnvironmentSteps::findDevCommandMismatch( failed, AutomationDevCommandResult::Failed, "usage" ).has_value() );

    const optional<string> failedMismatch = AutomationEnvironmentSteps::findDevCommandMismatch( failed, AutomationDevCommandResult::Succeeded, "usage" );
    SW_REQUIRE_TRUE( failedMismatch.has_value() );
    SW_EXPECT_TRUE( failedMismatch->find( "no director" ) != string::npos );
    const optional<string> refusedMismatch = AutomationEnvironmentSteps::findDevCommandMismatch( refused, AutomationDevCommandResult::Succeeded, "camera.preset <id>" );
    SW_REQUIRE_TRUE( refusedMismatch.has_value() );
    SW_EXPECT_TRUE( refusedMismatch->find( "camera.preset <id>" ) != string::npos );
}

// `<ExpectImage>` 는 시나리오 끝에서 판정한다 - 같은 파일을 두 번 찍으면 앞 단언이 뒤 그림을 보므로 읽을 때 거절한다.
SW_TEST_CASE( ScenarioFilesTest, ScreenshotFileTakenTwiceIsRejected )
{
    const string       kText = "<Scenario name=\"test.screenshots\"><Screenshot file=\"a.ppm\"/><Screenshot file=\"b.ppm\"/><Screenshot file=\"a.ppm\"/><Pass/></Scenario>";
    AutomationScenario scenario;
    SW_REQUIRE_TRUE( scenario.parse( kText, "test.scenario.xml" ).has_value() );
    const expected<void> rejected = AutomationStepValidation::validateScreenshotFiles( scenario );
    SW_REQUIRE_FALSE( rejected.has_value() );
    SW_EXPECT_TRUE( rejected.error().detail().find( "a.ppm" ) != string_view::npos );
}

// `<ExpectImagesDiffer>` 의 두 사진은 렌더 정착 뒤 같은 차례로 찍어야 TAA 상태가 같다 - 정착 뒤 에셋 대기 한 프레임이 지터 위상을 바꿨다(post_process_ssr · post_process_material).
SW_TEST_CASE( ScenarioFilesTest, ComparedScreenshotsNeedTheSameStabilityOrder )
{
    static constexpr string_view kAssets = " stability=\"Assets\"";
    const auto                   check   = []( string_view firstSteps, string_view firstStability, string_view secondSteps )
    {
        StringBuilder<constant::buffer::kMax1024> text;
        text.appendFormat( "<Scenario name=\"test.stability\">%#<Screenshot file=\"a.ppm\"%#/><DevCommand line=\"scene.layer A off\"/>%#<Screenshot file=\"b.ppm\"/>"
                           "<ExpectImagesDiffer first=\"a.ppm\" second=\"b.ppm\" minDiffering=\"0\" maxDiffering=\"0.001\"/><Pass/></Scenario>",
                           firstSteps, firstStability, secondSteps );
        AutomationScenario scenario;
        SW_EXPECT_TRUE( scenario.parse( text.view(), "test.scenario.xml" ).has_value() ); // 람다라 REQUIRE 의 빈 return 을 쓸 수 없다
        return AutomationStepValidation::validateComparedScreenshotStability( scenario );
    };
    // 정착 뒤 에셋 대기가 한쪽에만 있다 - 두 차례를 오류에 적는다.
    const expected<void> rejected = check( "<DevCommand line=\"camera.cut\"/><WaitRenderStable/><WaitUntil watch=\"Assets.Pending\" equals=\"0\"/>", kAssets,
                                           "<DevCommand line=\"camera.cut\"/>" );
    SW_REQUIRE_FALSE( rejected.has_value() );
    SW_EXPECT_TRUE( rejected.error().detail().find( "first +1 WaitUntil(Assets.Pending) +1 Screenshot(Assets)" ) != string_view::npos );
    SW_EXPECT_TRUE( rejected.error().detail().find( "second +1 Screenshot(Assets)" ) != string_view::npos );
    // `<WaitRenderStable/>` 바로 뒤 `Assets` 사진은 `Render` 사진과 같은 프레임에 찍는다.
    SW_EXPECT_TRUE( check( "<WaitRenderStable/>", kAssets, "<DevCommand line=\"camera.cut\"/>" ).has_value() );
    // 정착하지 않는 사진(정착 대기 없는 `Assets` 는 쓴 사람이 고른 모양)은 보지 않는다.
    SW_EXPECT_TRUE( check( "<WaitUntil watch=\"Assets.Pending\" equals=\"0\"/>", kAssets, "" ).has_value() );
    // 끝 상태에서 바로 지는 칸(`failIs`)은 대기 단계의 칸이다 — 모르는 속성으로 거절되지 않는다
    SW_EXPECT_TRUE( check( "<WaitUntil watch=\"Assets.Pending\" equals=\"0\" failIs=\"-1\"/>", kAssets, "" ).has_value() );
}

// 사진 앞 렌더 정착의 벽시계 몫은 `stability` 를 열거로 읽어 정한다 - 적지 않은 사진 · `Render` 는 같은 몫을 받고 `None` 은 받지 않는다(글로 `render` 와 견주면 `Render` 가 몫을 잃었다).
SW_TEST_CASE( ScenarioFilesTest, RenderStableScreenshotRaisesTheWallLimit )
{
    const auto computeLimit = []( string_view stabilityAttribute )
    {
        StringBuilder<constant::buffer::kMax256> text;
        text.appendFormat( "<Scenario name=\"test.stability\"><Screenshot file=\"a.ppm\"%#/><Pass/></Scenario>", stabilityAttribute );
        AutomationScenario scenario;
        const bool         bParsed = scenario.parse( text.view(), "test.scenario.xml" ).has_value();
        SW_EXPECT_TRUE( bParsed );
        return bParsed ? AutomationRunner::computeWallLimit( scenario ) : Duration::zero();
    };
    const Duration defaultLimit = computeLimit( "" );
    SW_EXPECT_TRUE( defaultLimit == computeLimit( " stability=\"Render\"" ) );
    SW_EXPECT_TRUE( computeLimit( " stability=\"None\"" ) < defaultLimit );
}

// 입력은 그 프레임의 틱 전에 든다 - 같은 프레임에서 `<Expect>` 아래에 적힌 입력은 단언보다 먼저 돌므로, 읽기가 그 입력을 다음 프레임으로 넘긴다(적은 순서가 곧 도는 순서다).
// 예전에는 사이에 `<Wait frames="1"/>` 를 쓰라고 거절했다 - 프레임 경계를 쓰는 사람이 세지 않는다.
SW_TEST_CASE( ScenarioFilesTest, InputBelowEvaluationMovesToTheNextFrame )
{
    AutomationScenario scenario;
    SW_REQUIRE_TRUE( scenario.parse( "<Scenario name=\"test.phase\"><Expect watch=\"Scene.Transitioning\" equals=\"0\"/><Press slot=\"Key.D\"/><Pass/></Scenario>", "test.scenario.xml" ).has_value() );
    SW_REQUIRE_EQUAL( size_t{ 3 }, scenario.getSteps().size() );
    SW_EXPECT_EQUAL( scenario.getSteps()[0]._frameIndex + 1u, scenario.getSteps()[1]._frameIndex );
    SW_EXPECT_TRUE( AutomationStepValidation::validateStepPhaseOrder( scenario ).has_value() );
}

// `<Tap hold="N">` 뒤 단계는 떼는 프레임 뒤에 돈다 - 누르는 동안 돌던 같은 슬롯의 다음 `<Tap>` 은 아직 눌린 키를 다시 눌러 새 누름이 되지 않았다(일시정지 메뉴의 둘째 Esc).
SW_TEST_CASE( ScenarioFilesTest, HeldTapPushesLaterStepsPastTheRelease )
{
    AutomationScenario scenario;
    SW_REQUIRE_TRUE( scenario.parse( "<Scenario name=\"test.hold\"><Tap slot=\"Key.Escape\" hold=\"6\"/><Tap slot=\"Key.Escape\" hold=\"1\"/><Tap slot=\"Key.A\"/><Pass/></Scenario>", "test.scenario.xml" )
                         .has_value() );
    SW_REQUIRE_EQUAL( size_t{ 4 }, scenario.getSteps().size() );
    SW_EXPECT_TRUE( scenario.getSteps()[1]._frameIndex > scenario.getSteps()[0]._frameIndex + 6u ); // 첫 탭이 뗀(+6) 뒤에 누른다
    SW_EXPECT_EQUAL( scenario.getSteps()[1]._frameIndex, scenario.getSteps()[2]._frameIndex );      // hold 1 은 다른 슬롯의 다음 단계를 밀지 않는다
}

// 연달은 같은 슬롯의 `<Tap>` 은 떼는 프레임 뒤에 다시 누른다 - 한 프레임에 겹치면 아홉 번이 한 번의 누름이었다(복셀 가방 넘기기).
SW_TEST_CASE( ScenarioFilesTest, RepeatedTapsOfOneSlotPressOnSeparateFrames )
{
    AutomationScenario scenario;
    SW_REQUIRE_TRUE( scenario.parse( "<Scenario name=\"test.repeat\"><Tap slot=\"Key.B\"/><Tap slot=\"Key.B\"/><Expect watch=\"Scene.Transitioning\" equals=\"0\"/><Tap slot=\"Key.B\"/><Pass/></Scenario>",
                                     "test.scenario.xml" )
                         .has_value() );
    SW_REQUIRE_EQUAL( size_t{ 5 }, scenario.getSteps().size() );
    SW_EXPECT_EQUAL( scenario.getSteps()[0]._frameIndex + 2u, scenario.getSteps()[1]._frameIndex ); // 누름 · 뗌 · 다음 누름
    SW_EXPECT_EQUAL( scenario.getSteps()[1]._frameIndex + 2u, scenario.getSteps()[3]._frameIndex );
}

// `<Action>` 도 같은 액션을 연달아 적으면 뗀 다음에 다시 누른다 - velmora_relics 의 붙이기 · 올라타기 두 번이 한 번이었다.
SW_TEST_CASE( ScenarioFilesTest, RepeatedActionsOfOneNamePressOnSeparateFrames )
{
    AutomationScenario scenario;
    SW_REQUIRE_TRUE( scenario.parse( "<Scenario name=\"test.action\"><Action name=\"Use\"/><Action name=\"Use\"/><Action name=\"Jump\"/><Pass/></Scenario>", "test.scenario.xml" ).has_value() );
    SW_REQUIRE_EQUAL( size_t{ 4 }, scenario.getSteps().size() );
    SW_EXPECT_EQUAL( scenario.getSteps()[0]._frameIndex + 2u, scenario.getSteps()[1]._frameIndex );
    SW_EXPECT_EQUAL( scenario.getSteps()[1]._frameIndex, scenario.getSteps()[2]._frameIndex ); // 다른 액션은 함께 든다
}

// `<AdvanceSimulation frames>` 는 고정 프레임 시간을 적은 시나리오에서만 받는다 - 적지 않은 파일에서는 N 프레임의 길이가 읽히지 않는다. 받으면 뒤 단계가 N 프레임 뒤에 돈다.
SW_TEST_CASE( ScenarioFilesTest, AdvanceSimulationNeedsAFixedFrameTime )
{
    AutomationScenario scenario;
    SW_EXPECT_FALSE( scenario.parse( "<Scenario name=\"test.advance\"><AdvanceSimulation frames=\"3\"/><Pass/></Scenario>", "test.scenario.xml" ).has_value() );
    SW_EXPECT_FALSE( scenario.parse( "<Scenario name=\"test.advance\" fixedDelta=\"0.0166667\"><AdvanceSimulation frames=\"0\"/><Pass/></Scenario>", "test.scenario.xml" ).has_value() );
    SW_EXPECT_FALSE( scenario.parse( "<Scenario name=\"test.advance\" fixedDelta=\"0.0166667\"><AdvanceSimulation seconds=\"1\"/><Pass/></Scenario>", "test.scenario.xml" ).has_value() );
    SW_REQUIRE_TRUE(
        scenario.parse( "<Scenario name=\"test.advance\" fixedDelta=\"0.0166667\"><Expect watch=\"Scene.Transitioning\" equals=\"0\"/><AdvanceSimulation frames=\"3\"/><Pass/></Scenario>", "test.scenario.xml" )
            .has_value() );
    SW_REQUIRE_EQUAL( size_t{ 2 }, scenario.getSteps().size() );
    SW_EXPECT_EQUAL( scenario.getSteps()[0]._frameIndex + 3u, scenario.getSteps()[1]._frameIndex );
    // 진행 구간은 단계가 도는 프레임을 빼고 그 사이다 - 판정 · 사진 프레임은 늘 보통 프레임이다.
    SW_EXPECT_FALSE( AutomationScenarioTestAccess::isAdvanceSimulationFrame( scenario, 0 ) );
    SW_EXPECT_TRUE( AutomationScenarioTestAccess::isAdvanceSimulationFrame( scenario, 1 ) );
    SW_EXPECT_TRUE( AutomationScenarioTestAccess::isAdvanceSimulationFrame( scenario, 2 ) );
    SW_EXPECT_FALSE( AutomationScenarioTestAccess::isAdvanceSimulationFrame( scenario, 3 ) );
}

// 진행 프레임 · 누름 길이의 합이 프레임 번호 끝을 넘으면 읽기 오류다 - uint32 덧셈이 감기면 뒤 단계가 앞 프레임에 섰다(변이: 맨 덧셈으로 되돌리면 두 줄 다 읽힌다).
SW_TEST_CASE( ScenarioFilesTest, FrameCursorPastTheLastFrameIsRejected )
{
    // 거절 이유가 프레임 끝 넘침인지까지 본다 — 다른 검사가 먼저 거절해도 "거절됨" 만으로는 통과하기 때문이다.
    AutomationScenario   scenario;
    const expected<void> advanceOverflow = scenario.parse( "<Scenario name=\"test.overflow\" fixedDelta=\"0.0166667\"><AdvanceSimulation frames=\"2147483647\"/><AdvanceSimulation frames=\"2147483647\"/>"
                                                           "<AdvanceSimulation frames=\"2147483647\"/><Pass/></Scenario>",
                                                           "test.scenario.xml" );
    SW_REQUIRE_FALSE( advanceOverflow.has_value() );
    SW_EXPECT_TRUE( advanceOverflow.error().message().find( "last frame index" ) != string_view::npos );
    const expected<void> holdOverflow = scenario.parse(
        "<Scenario name=\"test.overflow\"><Tap slot=\"Key.A\" hold=\"2147483647\"/><Tap slot=\"Key.A\" hold=\"2147483647\"/><Pass/></Scenario>", "test.scenario.xml" );
    SW_REQUIRE_FALSE( holdOverflow.has_value() );
    SW_EXPECT_TRUE( holdOverflow.error().message().find( "last frame index" ) != string_view::npos );
}

// `render="true"` 는 모든 프레임을 그리는 진행이다 - 프레임 수는 같고 그리지 않는 구간을 두지 않는다. 옛 `<Wait>` 는 읽기 오류다(대신 쓸 요소를 알린다).
// 그린 결과를 읽는 것이 뒤에 없으면 그리기만 늘리므로 읽기 오류다. `<Load>` 측정 창은 프레임 시간이 내용이라 받는다.
SW_TEST_CASE( ScenarioFilesTest, RenderedAdvanceKeepsEveryFrameAndWaitIsGone )
{
    AutomationScenario scenario;
    SW_EXPECT_FALSE( scenario.parse( "<Scenario name=\"test.advance\" fixedDelta=\"0.0166667\"><AdvanceSimulation frames=\"3\" render=\"true\"/><Pass/></Scenario>", "test.scenario.xml" ).has_value() );
    SW_EXPECT_TRUE( scenario.parse( "<Scenario name=\"test.advance\" fixedDelta=\"0.0166667\"><Load frames=\"60\" scales=\"1\" scope=\"GT.Frame\"/><BeginLoadWindow/><AdvanceSimulation frames=\"3\" render=\"true\"/></Scenario>", "test.scenario.xml" )
                        .has_value() );
    SW_REQUIRE_TRUE( scenario.parse( "<Scenario name=\"test.advance\" fixedDelta=\"0.0166667\"><Expect watch=\"Scene.Transitioning\" equals=\"0\"/><AdvanceSimulation frames=\"3\" render=\"true\"/>"
                                     "<Expect watch=\"Assets.Pending\" equals=\"0\"/><Pass/></Scenario>",
                                     "test.scenario.xml" )
                         .has_value() );
    SW_REQUIRE_EQUAL( size_t{ 3 }, scenario.getSteps().size() );
    SW_EXPECT_EQUAL( scenario.getSteps()[0]._frameIndex + 3u, scenario.getSteps()[1]._frameIndex );
    SW_EXPECT_FALSE( AutomationScenarioTestAccess::isAdvanceSimulationFrame( scenario, 1 ) );
    SW_EXPECT_FALSE( AutomationScenarioTestAccess::isAdvanceSimulationFrame( scenario, 2 ) );
    // 재지 않는 부하 실행이 걸음을 묶는 구간은 단계 프레임(0 · 3)을 빼고 따로 나온다.
    SW_EXPECT_EQUAL( 0u, scenario.findAdvanceSimulationFramesStartingAt( 1 ) );
    SW_EXPECT_EQUAL( 2u, scenario.findRenderedAdvanceFramesStartingAt( 1 ) );
    SW_EXPECT_EQUAL( 0u, scenario.findRenderedAdvanceFramesStartingAt( 2 ) );
    SW_EXPECT_FALSE( scenario.parse( "<Scenario name=\"test.advance\" fixedDelta=\"0.0166667\"><AdvanceSimulation frames=\"3\" render=\"maybe\"/><Pass/></Scenario>", "test.scenario.xml" ).has_value() );
    SW_EXPECT_FALSE( scenario.parse( "<Scenario name=\"test.wait\" fixedDelta=\"0.0166667\"><Wait frames=\"3\"/><Pass/></Scenario>", "test.scenario.xml" ).has_value() );
}

// 그리지 않는 대기 · 진행은 뒤 단계가 그 앞 프레임의 렌더 기록을 읽는지로 정한다 - 정착 뒤 읽기와 정착 값(`Assets.Pending`) 대기는 읽지 않는 것으로 센다. 값 이력과 정착 없는 렌더 읽기는 그린다.
SW_TEST_CASE( ScenarioFilesTest, SkippedFramesFollowTheLaterRenderReaders )
{
    const auto needsDrawn = []( string_view steps )
    {
        StringBuilder<constant::buffer::kMax1024> text;
        text.appendFormat( "<Scenario name=\"test.drawn\">%#<Pass/></Scenario>", steps );
        AutomationScenario scenario;
        SW_EXPECT_TRUE( scenario.parse( text.view(), "test.scenario.xml" ).has_value() );
        return scenario.needsDrawnFramesFrom( 0 );
    };
    SW_EXPECT_FALSE( needsDrawn( "<Expect watch=\"Scene.Transitioning\" equals=\"0\"/>" ) );
    SW_EXPECT_TRUE( needsDrawn( "<Expect watch=\"Assets.Pending\" equals=\"0\"/>" ) );
    SW_EXPECT_FALSE( needsDrawn( "<WaitUntil watch=\"Assets.Pending\" equals=\"0\"/>" ) );
    SW_EXPECT_TRUE( needsDrawn( "<WaitUntil watch=\"Assets.Pending\" equals=\"0\"/><Screenshot file=\"a.ppm\" stability=\"None\"/>" ) );
    SW_EXPECT_TRUE( needsDrawn( "<Screenshot file=\"a.ppm\" stability=\"None\"/>" ) );
    SW_EXPECT_FALSE( needsDrawn( "<Screenshot file=\"a.ppm\"/><Expect watch=\"Assets.Pending\" equals=\"0\"/>" ) );
    SW_EXPECT_TRUE( needsDrawn( "<Screenshot file=\"a.ppm\"/><EndFrameStats file=\"frames.json\"/>" ) );
    // `render="true"` 읽기 검사는 정착 사진도 그린 결과를 읽는 단계로 센다.
    AutomationScenario scenario;
    SW_REQUIRE_TRUE( scenario.parse( "<Scenario name=\"test.drawn\"><Screenshot file=\"a.ppm\"/><Pass/></Scenario>", "test.scenario.xml" ).has_value() );
    SW_EXPECT_TRUE( AutomationScenarioTestAccess::hasDrawnResultReaderFrom( scenario, 0 ) );
    SW_EXPECT_FALSE( AutomationScenarioTestAccess::hasDrawnResultReaderFrom( scenario, 1 ) );
}

// 진행 구간의 끝 프레임은 그린 결과를 읽는 단계 바로 앞 구간만 그린다 - 뒤에 읽는 단계가 하나라도 있으면 구간마다 그리던 때는 발자국 서른두 자리가 자리마다 16 프레임을 그렸다.
// 변이: 뒤의 읽기를 모두 세면 첫 구간 줄이, 다음 구간이면 길이와 상관없이 끝을 맡는다고 보면 짧은 구간 줄이 진다.
SW_TEST_CASE( ScenarioFilesTest, OnlyTheAdvanceBeforeARenderReaderDrawsItsTail )
{
    constexpr uint32   kTailFrames = 16;
    AutomationScenario scenario;
    SW_REQUIRE_TRUE( scenario.parse( "<Scenario name=\"test.tail\" fixedDelta=\"0.0166667\"><AdvanceSimulation frames=\"60\"/><Expect watch=\"Scene.Transitioning\" equals=\"0\"/>"
                                     "<AdvanceSimulation frames=\"60\"/><Screenshot file=\"a.ppm\"/><AdvanceSimulation frames=\"60\"/><Pass/></Scenario>",
                                     "test.scenario.xml" )
                         .has_value() );
    SW_REQUIRE_EQUAL( size_t{ 3 }, scenario.getSteps().size() );
    const uint32 secondSpan = scenario.getSteps()[0]._frameIndex + 1u; // 구간은 앞 단계가 돈 프레임 다음에서 시작한다
    const uint32 thirdSpan  = scenario.getSteps()[1]._frameIndex + 1u;
    SW_REQUIRE_EQUAL( 60u, scenario.findAdvanceSimulationFramesStartingAt( 0 ) );
    SW_REQUIRE_EQUAL( 59u, scenario.findAdvanceSimulationFramesStartingAt( secondSpan ) );
    SW_REQUIRE_EQUAL( 59u, scenario.findAdvanceSimulationFramesStartingAt( thirdSpan ) );
    SW_EXPECT_FALSE( scenario.needsDrawnAdvanceTail( 0, kTailFrames ) );         // 사진 앞의 둘째 구간이 끝을 그린다
    SW_EXPECT_TRUE( scenario.needsDrawnAdvanceTail( secondSpan, kTailFrames ) ); // 정착 사진만 뒤에 있어도 그린다(깊이 충돌 GPU 입자)
    SW_EXPECT_FALSE( scenario.needsDrawnAdvanceTail( thirdSpan, kTailFrames ) ); // 뒤에 읽는 단계가 없다

    // 끝 프레임 수보다 짧은 구간은 통째로 그려도 그 수를 못 채운다 - 앞 구간도 끝을 그려 사진 앞에 그린 프레임이 그 수 이상 이어진다.
    SW_REQUIRE_TRUE( scenario.parse( "<Scenario name=\"test.tail\" fixedDelta=\"0.0166667\"><AdvanceSimulation frames=\"60\"/><Expect watch=\"Scene.Transitioning\" equals=\"0\"/>"
                                     "<AdvanceSimulation frames=\"4\"/><Screenshot file=\"a.ppm\"/><Pass/></Scenario>",
                                     "test.scenario.xml" )
                         .has_value() );
    SW_REQUIRE_EQUAL( size_t{ 3 }, scenario.getSteps().size() );
    SW_EXPECT_TRUE( scenario.needsDrawnAdvanceTail( 0, kTailFrames ) );
    SW_EXPECT_TRUE( scenario.needsDrawnAdvanceTail( scenario.getSteps()[0]._frameIndex + 1u, kTailFrames ) );
}

// `<WaitRenderStable/>` 바로 뒤 단계가 렌더 정착을 다시 기다리면(기본 `<Screenshot>`) 앞 대기는 기다리지 않는다 - 뒤 단계가 뷰 기록을 새로 시작해 같은 정착을 두 번 그렸다(사진마다 17 프레임).
// 뒤 사진이 정착하지 않거나(`Assets` · `None`) 사이에 판정 · 입력 · 진행 구간이 있으면 앞 대기가 세운 화면을 쓰므로 기다린다(변이: 뒤 단계의 종류만 보면 `Assets` · `None` 줄이, 프레임을 안 보면 진행 구간 줄이 진다).
SW_TEST_CASE( ScenarioFilesTest, RenderStableWaitYieldsToTheStableStepRightAfter )
{
    const auto isFollowed = []( string_view stepsAfterWait )
    {
        StringBuilder<constant::buffer::kMax512> text;
        text.appendFormat( "<Scenario name=\"test.repeat\" fixedDelta=\"0.0166667\"><WaitRenderStable/>%#<Pass/></Scenario>", stepsAfterWait );
        AutomationScenario scenario;
        SW_EXPECT_TRUE( scenario.parse( text.view(), "test.scenario.xml" ).has_value() );
        return scenario.isFollowedByRenderStableStep( 0 );
    };
    SW_EXPECT_TRUE( isFollowed( "<Screenshot file=\"a.ppm\"/>" ) );
    SW_EXPECT_TRUE( isFollowed( "<Screenshot file=\"a.ppm\" stability=\"Render\"/>" ) );
    SW_EXPECT_TRUE( isFollowed( "<WaitRenderStable/>" ) );
    SW_EXPECT_FALSE( isFollowed( "<Screenshot file=\"a.ppm\" stability=\"Assets\"/>" ) );
    SW_EXPECT_FALSE( isFollowed( "<Screenshot file=\"a.ppm\" stability=\"None\"/>" ) );
    SW_EXPECT_FALSE( isFollowed( "<Expect watch=\"Scene.Transitioning\" equals=\"0\"/><Screenshot file=\"a.ppm\"/>" ) );
    SW_EXPECT_FALSE( isFollowed( "<Press slot=\"Key.D\"/><Screenshot file=\"a.ppm\"/>" ) );
    SW_EXPECT_FALSE( isFollowed( "<AdvanceSimulation frames=\"3\"/><Screenshot file=\"a.ppm\"/>" ) );
    SW_EXPECT_FALSE( isFollowed( "" ) ); // 뒤가 `<Pass/>` 다
}

namespace ScenarioFilesTestUtil
{
    /** @brief `<WaitUntil>` 한 줄(@p attributes 는 watch · 시한 뒤에 붙는 비교)을 읽어 실행기와 같은 단계 검사에 넣습니다. */
    expected<void> validateWaitUntil( const string& attributes, AutomationScenario& outScenario )
    {
        StringBuilder<constant::buffer::kMax256> text;
        text.appendFormat( "<Scenario name=\"test.increase\" fixedDelta=\"0.0166667\"><WaitUntil watch=\"Scene.ObjectCount\" timeoutFrames=\"10\" %#/><Pass/></Scenario>", attributes );
        const expected<void> parsed = outScenario.parse( text.view(), "test.scenario.xml" );
        if ( parsed.has_value() == false )
            return parsed;
        const AutomationStepRegistration* pRegistration = AutomationStepRegistry::find( "WaitUntil" );
        if ( pRegistration == nullptr )
            return sw::unexpected( Error{ Error::Type::NotFound, "WaitUntil has no validator in this process" } );
        return pRegistration->_schema.validate( outScenario.getSteps()[0] );
    }
} // namespace ScenarioFilesTestUtil

// `increaseFrom` · `increaseBy` 는 짝이다 — 한쪽만 적으면 무엇에서 늘었는지 몰라 읽을 때(단계 검사) 거절한다. 짝이면 받는다.
SW_TEST_CASE( ScenarioFilesTest, IncreaseComparisonNeedsBothHalves )
{
    AutomationScenario scenario;
    SW_EXPECT_FALSE( ScenarioFilesTestUtil::validateWaitUntil( "increaseBy=\"60\"", scenario ).has_value() );
    SW_EXPECT_FALSE( ScenarioFilesTestUtil::validateWaitUntil( "increaseFrom=\"before\"", scenario ).has_value() );
    SW_EXPECT_FALSE( ScenarioFilesTestUtil::validateWaitUntil( "increaseFrom=\"before\" increaseBy=\"many\"", scenario ).has_value() );
    SW_EXPECT_TRUE( ScenarioFilesTestUtil::validateWaitUntil( "increaseFrom=\"before\" increaseBy=\"60\"", scenario ).has_value() );
}

// 실행 때의 판정: 기억한 값이 없거나 수가 아니면 오류, 기억한 값에서 increaseBy 미만으로 늘면 거짓, 이상이면 참이다.
SW_TEST_CASE( ScenarioFilesTest, IncreaseComparisonCountsFromTheStoredValue )
{
    AutomationScenario scenario;
    SW_REQUIRE_TRUE( ScenarioFilesTestUtil::validateWaitUntil( "increaseFrom=\"before\" increaseBy=\"60\"", scenario ).has_value() );
    const expected<AutomationExpectParams> params = scenario.getSteps()[0].readPart<AutomationExpectParams>();
    SW_REQUIRE_TRUE( params.has_value() );

    SW_EXPECT_FALSE( AutomationStepArgsUtil::matchesIncrease( *params, 200.0, nullptr ).has_value() ); // 그 이름으로 Store 한 적이 없다
    const string notNumber = "text";
    SW_EXPECT_FALSE( AutomationStepArgsUtil::matchesIncrease( *params, 200.0, &notNumber ).has_value() );

    const string         stored = "100";
    const expected<bool> below  = AutomationStepArgsUtil::matchesIncrease( *params, 159.0, &stored );
    SW_REQUIRE_TRUE( below.has_value() );
    SW_EXPECT_FALSE( *below );
    const expected<bool> exact = AutomationStepArgsUtil::matchesIncrease( *params, 160.0, &stored );
    SW_REQUIRE_TRUE( exact.has_value() );
    SW_EXPECT_TRUE( *exact );
    const expected<bool> above = AutomationStepArgsUtil::matchesIncrease( *params, 500.0, &stored );
    SW_REQUIRE_TRUE( above.has_value() );
    SW_EXPECT_TRUE( *above );
}

// 사진은 다음에 그리는 패킷이 찍는다 - `<Screenshot>` 바로 뒤의 진행 구간 · 입력은 그 프레임 처음에 돌므로, 실행기가 사진이 실릴 때까지 그 프레임을 붙잡는다
// (`AutomationRunner::holdClockForScreenshot`). 붙잡을 프레임은 처음 할 일이 있는 프레임뿐이다 - 판정만 있는 프레임은 사진 패킷보다 뒤에 돈다.
SW_TEST_CASE( ScenarioFilesTest, FrameAfterScreenshotKnowsItsFrameStartJob )
{
    AutomationScenario scenario;
    SW_REQUIRE_TRUE( scenario.parse( "<Scenario name=\"test.shot\" fixedDelta=\"0.0166667\"><Screenshot file=\"a.ppm\"/><AdvanceSimulation frames=\"3\"/><Pass/></Scenario>", "test.scenario.xml" )
                         .has_value() );
    SW_REQUIRE_EQUAL( size_t{ 2 }, scenario.getSteps().size() );
    SW_EXPECT_EQUAL( 0u, scenario.getSteps()[0]._frameIndex );
    // 사진 프레임(0) 다음 프레임이 진행 구간의 첫 프레임이다 - 사진이 실리기 전에 시작하면 사진이 구간 뒤로 밀린다.
    SW_EXPECT_FALSE( scenario.hasFrameStartJobAt( 1, 0 ) );
    SW_EXPECT_TRUE( scenario.hasFrameStartJobAt( 1, 1 ) );
    SW_EXPECT_FALSE( scenario.hasFrameStartJobAt( 1, 2 ) );

    SW_REQUIRE_TRUE( scenario.parse( "<Scenario name=\"test.shot\"><Screenshot file=\"a.ppm\"/><Press slot=\"Key.D\"/><Expect watch=\"Scene.Transitioning\" equals=\"0\"/><Pass/></Scenario>", "test.scenario.xml" )
                         .has_value() );
    SW_REQUIRE_EQUAL( size_t{ 4 }, scenario.getSteps().size() );
    // 사진 아래 입력은 다음 프레임 처음에 든다 - 붙잡을 프레임이다. 같은 프레임의 판정은 프레임 끝이라 붙잡지 않는다.
    SW_EXPECT_EQUAL( 1u, scenario.getSteps()[1]._frameIndex );
    SW_EXPECT_TRUE( scenario.hasFrameStartJobAt( 1, 1 ) );
    SW_EXPECT_FALSE( scenario.hasFrameStartJobAt( 2, 1 ) );
}

// 실행기 · 시작 검사가 이름으로 가르던 자리(누름 길이 · 통과 끝 · 정착 · 사진 · 로그 선언 · 가리키는 표)를 엔진 단계의 등록이 말한다.
SW_TEST_CASE( ScenarioFilesTest, EngineStepsDeclareTheirTraits )
{
    const auto find = []( string_view type )
    { return AutomationStepRegistry::find( type ); };
    SW_REQUIRE_TRUE( find( "Tap" ) != nullptr && find( "Press" ) != nullptr && find( "Pass" ) != nullptr );
    SW_EXPECT_TRUE( find( "Tap" )->_bPressDuration );
    SW_EXPECT_FALSE( find( "Press" )->_bPressDuration );
    SW_EXPECT_TRUE( find( "Pass" )->_bEndsWithPass );
    SW_REQUIRE_TRUE( find( "ExpectExitWithin" ) != nullptr );
    SW_EXPECT_TRUE( find( "ExpectExitWithin" )->_bEndsWithPass );
    SW_REQUIRE_TRUE( find( "Screenshot" ) != nullptr && find( "WaitRenderStable" ) != nullptr && find( "ExpectImagesDiffer" ) != nullptr );
    SW_EXPECT_TRUE( find( "Screenshot" )->_bWritesImage );
    SW_EXPECT_TRUE( find( "ExpectImagesDiffer" )->_bImageComparison );
    SW_REQUIRE_TRUE( find( "Variable" ) != nullptr && find( "DevCommand" ) != nullptr );
    SW_EXPECT_TRUE( find( "Variable" )->_reference == AutomationStepReference::GlobalVariable );
    SW_EXPECT_TRUE( find( "DevCommand" )->_reference == AutomationStepReference::DevCommandLine );

    AutomationStep shot;
    shot._type = "Screenshot";
    shot.setAttribute( "file", "a.ppm" );
    SW_EXPECT_TRUE( find( "Screenshot" )->needsRenderStable( shot ) ); // 적지 않은 stability 는 Render 다
    shot.setAttribute( "stability", "None" );
    SW_EXPECT_FALSE( find( "Screenshot" )->needsRenderStable( shot ) );
    SW_EXPECT_TRUE( find( "WaitRenderStable" )->needsRenderStable( AutomationStep{} ) );

    SW_REQUIRE_TRUE( find( "ExpectLog" ) != nullptr && find( "ExpectLog" )->_pDeclaredLog != nullptr );
    AutomationStep expectLog;
    expectLog._type = "ExpectLog";
    expectLog.setAttribute( "id", "Test.Declared" );
    expectLog.setAttribute( "count", "0" );
    SW_EXPECT_FALSE( find( "ExpectLog" )->_pDeclaredLog( expectLog ).has_value() ); // count="0" 은 선언이 아니다
    expectLog.setAttribute( "count", "1" );
    const optional<string> declared = find( "ExpectLog" )->_pDeclaredLog( expectLog );
    SW_REQUIRE_TRUE( declared.has_value() );
    SW_EXPECT_EQUAL( string( "Test.Declared" ), *declared );

    // 정착 감시 값 · 정착 개발 명령은 그 등록이 말한다.
    const AutomationWatchRegistration* pAssets = AutomationWatchRegistry::find( AutomationBlocker::kPendingCaptureWatch );
    SW_REQUIRE_TRUE( pAssets != nullptr );
    SW_EXPECT_TRUE( pAssets->_bRenderStableOrder );
    // 실행기는 정착 감시 값의 대기에서만 등장 디더를 끝낸다(`AutomationRunner::finishAppearDither`) - 같은 벽시계 렌더 감시 값이어도 정착 값이 아니면 디더가 흐르는 그대로 본다.
    const AutomationWatchRegistration* pPresented = AutomationWatchRegistry::find( "Render.PresentedFrames" );
    SW_REQUIRE_TRUE( pPresented != nullptr );
    SW_EXPECT_FALSE( pPresented->_bRenderStableOrder );
    const DevCommandRegistration* pCut = engine::EngineScopeUtil::getSubsystem<DevCommandRegistrySubsystem>().findCommand( "camera.cut" );
    SW_REQUIRE_TRUE( pCut != nullptr );
    SW_EXPECT_TRUE( pCut->_bRenderStableOrder == SW_TRUE );
}

namespace ScenarioFilesTestUtil
{
    /** @brief `<Load …/>` 한 줄(@p loadAttributes)과 @p steps 로 된 부하 시나리오를 @p request 로 읽습니다. */
    expected<void> parseLoadScenario( AutomationScenario& outScenario, string_view loadAttributes, string_view steps, const AutomationLoadRequest& request = {} )
    {
        StringBuilder<constant::buffer::kMax512> text;
        text.appendFormat( "<Scenario name=\"test.load\"><Load %#/>%#</Scenario>", loadAttributes, steps );
        return outScenario.parse( text.view(), "test.scenario.xml", request );
    }

    /** @brief 거절된 읽기의 고정 문장이 @p message 를 담는지 봅니다 — 다른 검사가 먼저 거절해도 통과하지 않게. */
    bool isRejectedWith( const expected<void>& read, string_view message )
    {
        return read.has_value() == false && read.error().message().find( message ) != string_view::npos;
    }

    constexpr const utf8* kLoad = "frames=\"600\" scales=\"50, 200,800\" scope=\"GT.Frame,GT.Tick\"";
} // namespace ScenarioFilesTestUtil

// `<Load>` 시나리오는 측정 창이 끝낸다 - 통과로 끝내는 단계(`_bEndsWithPass`)를 적으면 읽기가 거절한다.
SW_TEST_CASE( ScenarioFilesTest, LoadScenarioRejectsAPassingEnd )
{
    using namespace ScenarioFilesTestUtil;
    AutomationScenario scenario;
    SW_EXPECT_TRUE( parseLoadScenario( scenario, kLoad, "<BeginLoadWindow/>" ).has_value() );
    const expected<void> rejected = parseLoadScenario( scenario, kLoad, "<BeginLoadWindow/><Pass/>" );
    SW_REQUIRE_FALSE( rejected.has_value() );
    SW_EXPECT_TRUE( rejected.error().detail().find( "<Pass>" ) != string_view::npos );
}

// 측정 창은 `<BeginLoadWindow/>` 만 연다 - `<Load>` 에 그 단계가 없으면 끝나지 않으므로 거절하고, `<Load>` 없이 적거나 두 번 적어도 거절한다.
SW_TEST_CASE( ScenarioFilesTest, LoadNeedsExactlyOneWindowStep )
{
    using namespace ScenarioFilesTestUtil;
    AutomationScenario scenario;
    SW_EXPECT_TRUE( isRejectedWith( parseLoadScenario( scenario, kLoad, "" ), "needs one <BeginLoadWindow/>" ) );
    SW_EXPECT_TRUE( isRejectedWith( parseLoadScenario( scenario, kLoad, "<BeginLoadWindow/><BeginLoadWindow/>" ), "appears once" ) );
    SW_EXPECT_TRUE( isRejectedWith( scenario.parse( "<Scenario name=\"test.window\"><BeginLoadWindow/><Pass/></Scenario>", "test.scenario.xml" ), "appears once" ) );
}

// 규모는 `scales` 의 값만 된다 - 안 주면 첫 값이고, 목록에 없는 값 · 내림차순 · 0 · 빈 칸은 거절한다. 부하 시나리오가 아닌데 규모를 주어도 거절한다.
SW_TEST_CASE( ScenarioFilesTest, LoadScaleComesFromTheDeclaredList )
{
    using namespace ScenarioFilesTestUtil;
    AutomationScenario scenario;
    SW_REQUIRE_TRUE( parseLoadScenario( scenario, kLoad, "<BeginLoadWindow/>" ).has_value() );
    SW_EXPECT_EQUAL( 50u, scenario.getTestParams()._loadScale );
    SW_REQUIRE_TRUE( parseLoadScenario( scenario, kLoad, "<BeginLoadWindow/>", AutomationLoadRequest{ 800 } ).has_value() );
    SW_EXPECT_EQUAL( 800u, scenario.getTestParams()._loadScale );
    SW_EXPECT_TRUE( isRejectedWith( parseLoadScenario( scenario, kLoad, "<BeginLoadWindow/>", AutomationLoadRequest{ 100 } ), "not in <Load scales>" ) );
    for ( const utf8* pScales : { "200,50", "50,50", "0,50", "50,,200", "", "many" } )
    {
        StringBuilder<constant::buffer::kMax256> attributes;
        attributes.appendFormat( "frames=\"600\" scales=\"%#\" scope=\"GT.Frame\"", pScales );
        SW_EXPECT_FALSE_MSG( parseLoadScenario( scenario, attributes.view(), "<BeginLoadWindow/>" ).has_value(), pScales );
    }
    SW_EXPECT_TRUE( isRejectedWith( scenario.parse( "<Scenario name=\"test.plain\"><Pass/></Scenario>", "test.scenario.xml", AutomationLoadRequest{ 50 } ), "has no <Load>" ) );
}

// 규모를 고르지 않은 측정은 첫 값 다음 규모를 작은 값부터 이어 잰다 - 규모를 골랐거나 재지 않는 실행은 규모 하나다.
SW_TEST_CASE( ScenarioFilesTest, LoadMeasuresTheLaterScalesInOneProcess )
{
    using namespace ScenarioFilesTestUtil;
    AutomationScenario scenario;
    SW_REQUIRE_TRUE( parseLoadScenario( scenario, kLoad, "<BeginLoadWindow/>" ).has_value() );
    const AutomationLoad& load      = *scenario.getTestParams()._load;
    const vector<uint32>  listLater = load.collectRemainingScales( AutomationLoadRequest{} );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listLater.size() );
    SW_EXPECT_EQUAL( 200u, listLater[0] );
    SW_EXPECT_EQUAL( 800u, listLater[1] );
    SW_EXPECT_TRUE( load.collectRemainingScales( AutomationLoadRequest{ 50 } ).empty() );
    SW_EXPECT_TRUE( load.collectRemainingScales( AutomationLoadRequest{ 0, 0, true } ).empty() );
}

// `{scale}` · `{scale*K}` 는 루트 · `<Launch>` · 단계의 값에서 이번 규모가 된다. 모양이 틀리거나 넘치면, 또 `<Load>` 가 없으면 거절한다 - 안 바뀐 글이 남으면 규모와 상관없는 부하를 잰다.
SW_TEST_CASE( ScenarioFilesTest, ScaleTokensExpandInEveryValue )
{
    using namespace ScenarioFilesTestUtil;
    AutomationScenario scenario;
    SW_REQUIRE_TRUE( parseLoadScenario( scenario, kLoad, "<Launch variable=\"gv_a\" value=\"{scale}\"/><Variable name=\"gv_b\" value=\"n{scale*20}-{scale}\"/><BeginLoadWindow/>", AutomationLoadRequest{ 200 } ).has_value() );
    SW_EXPECT_EQUAL( string( "-gv_a=200" ), AutomationTestParamsTestAccess::makeLaunchArguments( scenario.getTestParams() ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, scenario.getSteps().size() );
    SW_EXPECT_TRUE( scenario.getSteps()[0].hasValueContaining( "n4000-200" ) );
    for ( const utf8* pValue : { "{scale*0}", "{scale+1}", "{scale*}", "{scale", "{scaled}", "{scale*99999999}" } )
    {
        StringBuilder<constant::buffer::kMax256> step;
        step.appendFormat( "<Variable name=\"gv_b\" value=\"%#\"/><BeginLoadWindow/>", pValue );
        SW_EXPECT_FALSE_MSG( parseLoadScenario( scenario, kLoad, step.view() ).has_value(), pValue );
    }
    SW_EXPECT_TRUE( isRejectedWith( scenario.parse( "<Scenario name=\"test.plain\"><Variable name=\"gv_b\" value=\"{scale}\"/><Pass/></Scenario>", "test.scenario.xml" ), "needs <Load scales" ) );
}

// 벽시계 상한은 측정 프레임 수를 따라 는다 - 긴 실행(`-scenario-load-frames`)이 선언의 프레임 수로 계산한 상한에 걸려 지지 않게.
SW_TEST_CASE( ScenarioFilesTest, LoadWallLimitFollowsTheMeasuredFrames )
{
    using namespace ScenarioFilesTestUtil;
    AutomationScenario declared;
    AutomationScenario longRun;
    SW_REQUIRE_TRUE( parseLoadScenario( declared, kLoad, "<BeginLoadWindow/>" ).has_value() );
    SW_REQUIRE_TRUE( parseLoadScenario( longRun, kLoad, "<BeginLoadWindow/>", AutomationLoadRequest{ 0, 36000 } ).has_value() );
    SW_EXPECT_EQUAL( 600u, declared.getTestParams()._load->_frames );
    SW_EXPECT_EQUAL( 36000u, longRun.getTestParams()._load->_frames );
    const Duration extra = AutomationRunner::computeWallLimit( longRun ) - AutomationRunner::computeWallLimit( declared );
    SW_EXPECT_TRUE( extra == AutomationRunner::scaleWallTime( AutomationTimeLimits::kLoadFrameWall * int64{ 36000 - 600 } ) );
}

// 루트 아래 선언 원소(`<Load>` · `<AllowLog>` · `<Launch>`)는 스키마 구조체로 읽는다 - 모르는 속성 · 빠진 필수 칸 · 범위 밖 값은 거절이다.
SW_TEST_CASE( ScenarioFilesTest, DeclarationElementsReadTheirSchema )
{
    using namespace ScenarioFilesTestUtil;
    AutomationScenario scenario;
    SW_REQUIRE_TRUE( parseLoadScenario( scenario, "frames=\"600\" scales=\"1\" scope=\"GT.Frame\" steadyMemory=\"false\"", "<BeginLoadWindow/>" ).has_value() );
    const optional<AutomationLoad>& load = scenario.getTestParams()._load;
    SW_REQUIRE_TRUE( load.has_value() );
    SW_EXPECT_EQUAL( 600u, load->_frames );
    SW_EXPECT_EQUAL( string( "GT.Frame" ), load->_scope );
    SW_EXPECT_FALSE( load->_bSteadyMemory );
    for ( const utf8* pAttributes : { "duration=\"5\"", "frames=\"600\" scales=\"1\"", "frames=\"600\" scope=\"GT.Frame\"", "scales=\"1\" scope=\"GT.Frame\"",
                                      "frames=\"5\" scales=\"1\" scope=\"GT.Frame\"", "frames=\"600\" scales=\"1\" scope=\"GT.Frame,,GT.Tick\"", "frames=\"600\" scales=\"1\" scope=\"\"" } )
    {
        SW_EXPECT_FALSE_MSG( parseLoadScenario( scenario, pAttributes, "<BeginLoadWindow/>" ).has_value(), pAttributes );
    }
    SW_EXPECT_FALSE( scenario.parse( "<Scenario name=\"test.decl\"><AllowLog id=\"A.b\" reason=\"r\" extra=\"x\"/><Pass/></Scenario>", "test.scenario.xml" ).has_value() );
    SW_EXPECT_FALSE( scenario.parse( "<Scenario name=\"test.decl\"><AllowLog id=\"A.*\" reason=\"r\"/><Pass/></Scenario>", "test.scenario.xml" ).has_value() );
    SW_EXPECT_FALSE( scenario.parse( "<Scenario name=\"test.decl\"><Launch variable=\"gv_a\"/><Pass/></Scenario>", "test.scenario.xml" ).has_value() );
    SW_REQUIRE_TRUE( scenario.parse( "<Scenario name=\"test.decl\"><AllowLog id=\"A.b\" reason=\"r\"/><Launch variable=\"gv_a\" value=\"1\"/><Pass/></Scenario>", "test.scenario.xml" ).has_value() );
    SW_EXPECT_FALSE( scenario.getTestParams()._load.has_value() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, scenario.getTestParams()._listAllowedLog.size() );
    SW_EXPECT_EQUAL( string( "r" ), scenario.getTestParams()._listAllowedLog[0]._value );
    SW_EXPECT_EQUAL( string( "-gv_a=1" ), AutomationTestParamsTestAccess::makeLaunchArguments( scenario.getTestParams() ) );
}

// 루트 `needsModule` 은 쉼표로 나눈 모듈 이름이다 - 적고 비우면 거절이고, 적지 않으면 목록이 비어 있다.
SW_TEST_CASE( ScenarioFilesTest, RequiredModulesAreCommaSeparated )
{
    AutomationScenario scenario;
    SW_REQUIRE_TRUE( scenario.parse( "<Scenario name=\"test.module\"><Pass/></Scenario>", "test.scenario.xml" ).has_value() );
    SW_EXPECT_TRUE( scenario.getTestParams()._listRequiredModule.empty() );
    SW_REQUIRE_TRUE( scenario.parse( "<Scenario name=\"test.module\" needsModule=\"A, B\"><Pass/></Scenario>", "test.scenario.xml" ).has_value() );
    SW_REQUIRE_EQUAL( size_t{ 2 }, scenario.getTestParams()._listRequiredModule.size() );
    SW_EXPECT_EQUAL( string( "B" ), scenario.getTestParams()._listRequiredModule[1] );
    SW_EXPECT_FALSE( scenario.parse( "<Scenario name=\"test.module\" needsModule=\"\"><Pass/></Scenario>", "test.scenario.xml" ).has_value() );
}

SW_TEST_FILE_END()
