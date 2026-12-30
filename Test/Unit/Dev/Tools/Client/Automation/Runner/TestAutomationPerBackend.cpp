#include "pch.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Time/Duration.h"

#include "Dev/Tools/Automation/Interface/AutomationStepRegistry.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationPerBackend.h"

#include "Engine/Base/CommandletRegistration.h"
#include "Engine/Rendering/Graphics/RHI/RHIBackendInfo.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Tools/Client/Automation/Runner/AutomationPerBackendTestAccess.h"

SW_TEST_FILE_BEGIN( TestAutomationPerBackend )

// AutomationPerBackendTest — 백엔드 사이의 `<Record>` 대조(`findRecordMismatches`, 부모 App 가 자식 보고의 records[] 로 결정성을 판정하는 근거)와 백엔드 목록 · 나누기 값 읽기(`parseBackendList` · `parseBackendSplit`),
// 부모가 모듈을 여는 방법(`CommandletRegistration::findModuleOpenMode`)(nogpu).

/**
 * @brief [AutomationPerBackendTest] 백엔드마다 실행의 부모는 모듈을 복사본으로 연다. 원본을 쥐면 자식 에디터의 핫 리로드가 `Bin/Modules/SWGame.dll` 을 다시 링크하지 못한다(play_reload)
 * @details 변이: 부모 줄을 `Direct` 로 되돌리면 첫 단언이 진다. 단위 테스트(`--test`)는 원본을 그대로 연다.
 */
SW_TEST_CASE( AutomationPerBackendTest, ParentOpensModulesFromShadowCopies )
{
    const sw::AbsolutePath baseFolder      = sw::test::TestRunner::makeScratchPath( "base" );
    const auto             computeOpenMode = [&baseFolder]( const utf8* pArgument )
    {
        sw::CommandLine commandLine;
        commandLine.initialize();
        utf8* argv[] = { const_cast<utf8*>( "TestApp.exe" ), const_cast<utf8*>( pArgument ) };
        commandLine.parse( pArgument != nullptr ? 2 : 1, argv, baseFolder );
        return sw::CommandletRegistration::findModuleOpenMode( commandLine );
    };
    SW_EXPECT_TRUE( computeOpenMode( "-scenario-backends=dx12" ) == sw::ModuleOpenMode::ShadowCopy );
    SW_EXPECT_TRUE( computeOpenMode( "--test" ) == sw::ModuleOpenMode::Direct );
    SW_EXPECT_TRUE( computeOpenMode( nullptr ) == sw::ModuleOpenMode::ShadowCopy );
}

/**
 * @brief [AutomationPerBackendTest] 모두 같으면 빈 목록이고, 다른 순번만 한 줄로 각 백엔드의 값을 적는다
 */
SW_TEST_CASE( AutomationPerBackendTest, RecordMismatchNamesRecordAndEachBackendValue )
{
    const sw::vector<sw::AutomationRecord> listSame{
        {"Nile.Month",   "3", 300},
        {"Nile.Money", "120", 300}
    };
    SW_EXPECT_TRUE( sw::AutomationPerBackend::findRecordMismatches( {
                                                                        {"dx11", listSame},
                                                                        {  "vk", listSame}
    } )
                        .empty() );

    const sw::vector<sw::AutomationRecord> listDifferent{
        {"Nile.Month",   "3", 300},
        {"Nile.Money", "118", 300}
    };
    const sw::vector<sw::string> listMismatch =
        sw::AutomationPerBackend::findRecordMismatches( {
            {"dx11",      listSame},
            {"dx12",      listSame},
            {  "vk", listDifferent}
    } );
    SW_EXPECT_EQUAL( size_t{ 1 }, listMismatch.size() );
    if ( listMismatch.size() == 1 )
        SW_EXPECT_EQUAL( sw::string( "record #2 'frame 300 Nile.Money': dx11=120 dx12=120 vk=118" ), listMismatch[0] );
}

/**
 * @brief [AutomationPerBackendTest] 백엔드 하나는 견줄 것이 없고, 기록 수가 다르면 없는 쪽을 (none) 으로, 이름이 다르면 줄 전체를 적는다
 */
SW_TEST_CASE( AutomationPerBackendTest, RecordMismatchReportsMissingAndRenamedLines )
{
    SW_EXPECT_TRUE( sw::AutomationPerBackend::findRecordMismatches( {
                                                                        { "dx12", { { "A", "1", 1 } } }
    } )
                        .empty() );

    const sw::vector<sw::string> listMismatch =
        sw::AutomationPerBackend::findRecordMismatches( {
            {"dx11", { { "A", "1", 1 }, { "B", "2", 2 } }},
            {  "gl",                  { { "C", "1", 1 } }}
    } );
    SW_EXPECT_EQUAL( size_t{ 2 }, listMismatch.size() );
    if ( listMismatch.size() == 2 )
    {
        SW_EXPECT_EQUAL( sw::string( "record #1 'frame 1 A': dx11=1 gl='frame 1 C = 1'" ), listMismatch[0] );
        SW_EXPECT_EQUAL( sw::string( "record #2 'frame 2 B': dx11=2 gl=(none)" ), listMismatch[1] );
    }
}

/**
 * @brief [AutomationPerBackendTest] 같이 맡은 백엔드가 열리지 않아 기록이 한 백엔드에만 있으면 한 줄이 남는다. 상대가 둘 남았거나 기록이 없으면 빈 목록이다
 * @details 변이: 백엔드가 하나면 바로 돌아가게 되돌리면 첫 단언이 진다(둘에게 맡긴 `<Record>` 시나리오가 대조 없이 통과했다).
 */
SW_TEST_CASE( AutomationPerBackendTest, RecordWithoutPartnerIsReportedWhenABackendCannotOpen )
{
    const sw::vector<sw::AutomationRecord> listRecord{
        {"Nile.Month", "3", 300}
    };
    const sw::vector<sw::string> listUnusable{ "dx12" };
    const sw::vector<sw::string> listMismatch = sw::AutomationPerBackend::findRecordMismatches( { { "dx11", listRecord } }, listUnusable );
    SW_EXPECT_EQUAL( size_t{ 1 }, listMismatch.size() );
    if ( listMismatch.size() == 1 )
        SW_EXPECT_EQUAL( sw::string( "견줄 백엔드가 없다 - dx11 의 기록 1 줄, 이 기계에서 못 연 백엔드: dx12" ), listMismatch[0] );

    SW_EXPECT_TRUE( sw::AutomationPerBackend::findRecordMismatches( {
                                                                        {"dx11", listRecord},
                                                                        {  "vk", listRecord}
    },
                                                                    listUnusable )
                        .empty() );
    SW_EXPECT_TRUE( sw::AutomationPerBackend::findRecordMismatches( { { "dx11", {} } }, listUnusable ).empty() );
}

/**
 * @brief [AutomationPerBackendTest] 측정 기록(`measured` 칸)은 값이 달라도 어긋남이 아니고, 결정 기록과 측정 기록이 빠진 백엔드는 그대로 어긋남이다
 */
SW_TEST_CASE( AutomationPerBackendTest, RecordMismatchSkipsMeasuredValues )
{
    const auto measured = []( const char* pValue )
    { return sw::AutomationRecord{ "Save.CaptureMs", pValue, 60, true }; };
    const sw::AutomationRecord month{ "Nile.Month", "3", 60 };
    SW_EXPECT_TRUE( sw::AutomationPerBackend::findRecordMismatches( {
                                                                        {"dx11", { measured( "1.25" ), month }},
                                                                        {  "vk", { measured( "0.75" ), month }}
    } )
                        .empty() );

    const sw::vector<sw::string> listMismatch =
        sw::AutomationPerBackend::findRecordMismatches( {
            {"dx11",                     { measured( "1.25" ), month }},
            {  "vk", { measured( "0.75" ), { "Nile.Month", "4", 60 } }},
            {  "gl",                                         { month }}
    } );
    SW_EXPECT_EQUAL( size_t{ 2 }, listMismatch.size() ); // #1 은 gl 에 측정 줄 대신 결정 줄이 있다, #2 는 vk 의 결정 값이 다르다
}

/**
 * @brief [AutomationPerBackendTest] all 은 이 플랫폼의 검증 백엔드(쿠킹 표 scenario_backends — Windows 넷, 리눅스 vk · gl, 데스크톱 WebGPU 는 만들 수 있어도 아니다), 이름을 적은 백엔드는 플랫폼과 무관하게 표 순서로 고른다
 */
SW_TEST_CASE( AutomationPerBackendTest, BackendListAllFollowsPlatformAvailability )
{
    const sw::expected<sw::vector<sw::string>> listAll = sw::AutomationPerBackend::parseBackendList( "all" );
    SW_REQUIRE_TRUE( listAll.has_value() );
#if defined( SW_PLATFORM_WINDOWS )
    const sw::vector<sw::string> listExpectedAll{ "dx11", "dx12", "vk", "gl" };
#elif defined( SW_PLATFORM_LINUX )
    const sw::vector<sw::string> listExpectedAll{ "vk", "gl" };
#elif defined( SW_PLATFORM_ANDROID )
    const sw::vector<sw::string> listExpectedAll{ "vk" };
#elif defined( SW_PLATFORM_WEB )
    const sw::vector<sw::string> listExpectedAll{ "wgpu" };
#else
    #error "Unsupported platform"
#endif
    SW_EXPECT_TRUE( *listAll == listExpectedAll );

    const sw::expected<sw::vector<sw::string>> listNamed = sw::AutomationPerBackend::parseBackendList( "gl,dx12" );
    SW_REQUIRE_TRUE( listNamed.has_value() );
    SW_EXPECT_TRUE( *listNamed == ( sw::vector<sw::string>{ "dx12", "gl" } ) );
    SW_EXPECT_FALSE( sw::AutomationPerBackend::parseBackendList( "all,vk" ).has_value() );

    // 거절 오류의 대상은 받는 이름을 백엔드 기술자 표에서 모두 적는다(손으로 적은 목록이 wgpu 를 빠뜨렸다).
    const sw::expected<sw::vector<sw::string>> listUnknown = sw::AutomationPerBackend::parseBackendList( "metal" );
    SW_REQUIRE_TRUE( listUnknown.has_value() == false );
    for ( const sw::RHIBackendInfo& info : sw::RHIBackendInfoTable::kArrInfo )
    {
        SW_EXPECT_TRUE( listUnknown.error().detail().find( info._pCommandLineName ) != sw::string_view::npos );
    }
}

/**
 * @brief [AutomationPerBackendTest] 나누기 값은 independent · all 과 independent 의 두 몫(every-backend · one-backend)뿐이다 — 빈 값 · 옛 맨 플래그 꼴 · 모르는 값은 오류다(체인이 말없이 나누지 않고 돌지 않게)
 */
SW_TEST_CASE( AutomationPerBackendTest, BackendSplitTakesIndependentOrAll )
{
    const sw::expected<sw::AutomationBackendSplit> independent = sw::AutomationPerBackend::parseBackendSplit( "independent" );
    SW_REQUIRE_TRUE( independent.has_value() );
    SW_EXPECT_TRUE( *independent == sw::AutomationBackendSplit::Independent );
    const sw::expected<sw::AutomationBackendSplit> all = sw::AutomationPerBackend::parseBackendSplit( "all" );
    SW_REQUIRE_TRUE( all.has_value() );
    SW_EXPECT_TRUE( *all == sw::AutomationBackendSplit::All );
    const sw::expected<sw::AutomationBackendSplit> everyBackend = sw::AutomationPerBackend::parseBackendSplit( "every-backend" );
    SW_REQUIRE_TRUE( everyBackend.has_value() );
    SW_EXPECT_TRUE( *everyBackend == sw::AutomationBackendSplit::EveryBackendPart );
    const sw::expected<sw::AutomationBackendSplit> oneBackend = sw::AutomationPerBackend::parseBackendSplit( "one-backend" );
    SW_REQUIRE_TRUE( oneBackend.has_value() );
    SW_EXPECT_TRUE( *oneBackend == sw::AutomationBackendSplit::OneBackendPart );
    SW_EXPECT_FALSE( sw::AutomationPerBackend::parseBackendSplit( "" ).has_value() );
    SW_EXPECT_FALSE( sw::AutomationPerBackend::parseBackendSplit( "true" ).has_value() );
}

/**
 * @brief [AutomationPerBackendTest] 나누면 렌더러 감시 값(`Render.*`)을 보는 시나리오는 모두에게, CPU 값만 보는 시나리오는 하나에게 간다
 */
SW_TEST_CASE( AutomationPerBackendTest, IndependentSplitKeepsRendererWatchesOnEveryBackend )
{
    sw::AutomationPerBackendParams params;
    params._listBackend                       = { "dx11", "dx12" };
    params._scenarioPath                      = "dev/engine/automation/engine/isolation.scenario.xml,dev/engine/automation/engine/window_present.scenario.xml";
    params._split                             = sw::AutomationBackendSplit::Independent;
    params._splitOffset                       = 1;
    const sw::vector<sw::string> listAssigned = sw::AutomationPerBackendTestAccess::assignScenarios( params, sw::AutomationPerBackendTestAccess::loadScenarios( params._scenarioPath ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listAssigned.size() );
    SW_EXPECT_EQUAL( sw::string( "dev/engine/automation/engine/window_present.scenario.xml" ), listAssigned[0] );
    SW_EXPECT_EQUAL( params._scenarioPath, listAssigned[1] );
}

/**
 * @brief [AutomationPerBackendTest] 정착 감시 값(`Assets.Pending`)을 기다리기만 하는 시나리오는 하나에게 가고, 같은 값을 단언하는(`<Expect>`) 시나리오는 모두에게 간다
 * @details 변이: 정착 대기를 렌더 감시 값 읽기로 세면 첫 시나리오도 두 백엔드에 다 간다(에셋 대기 한 줄로 게임 규칙 시나리오 131 개가 네 번 돌았다).
 */
SW_TEST_CASE( AutomationPerBackendTest, StableWaitDoesNotPutAScenarioOnEveryBackend )
{
    const auto parseScenario = []( sw::string_view text )
    {
        sw::shared_ptr<sw::AutomationScenario> pScenario = sw::make_shared<sw::AutomationScenario>();
        SW_EXPECT_TRUE( pScenario->parse( text, "test.scenario.xml" ).has_value() ); // 람다라 REQUIRE 의 빈 return 을 쓸 수 없다
        return sw::shared_ptr<const sw::AutomationScenario>{ std::move( pScenario ) };
    };
    sw::AutomationScenarioTable table;
    table.emplace( sw::string( "wait.scenario.xml" ), parseScenario( "<Scenario name=\"test.wait\"><WaitUntil watch=\"Assets.Pending\" equals=\"0\" timeoutWall=\"60\"/><Pass/></Scenario>" ) );
    table.emplace( sw::string( "expect.scenario.xml" ), parseScenario( "<Scenario name=\"test.expect\"><Expect watch=\"Assets.Pending\" equals=\"0\"/><Pass/></Scenario>" ) );

    sw::AutomationPerBackendParams params;
    params._listBackend                       = { "dx11", "dx12" };
    params._scenarioPath                      = "wait.scenario.xml,expect.scenario.xml";
    params._split                             = sw::AutomationBackendSplit::Independent;
    params._splitOffset                       = 0;
    const sw::vector<sw::string> listAssigned = sw::AutomationPerBackendTestAccess::assignScenarios( params, table );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listAssigned.size() );
    SW_EXPECT_EQUAL( params._scenarioPath, listAssigned[0] );
    SW_EXPECT_EQUAL( sw::string( "expect.scenario.xml" ), listAssigned[1] );
}

/**
 * @brief [AutomationPerBackendTest] 그려야 바뀌어도 CPU 가 세는 값(`Log.Count`, 등록 `DrawnFrame`)만 보는 시나리오는 하나에게 가고,
 *        independent 의 두 몫(every-backend · one-backend)은 합치면 independent 의 배정 그대로다
 * @details 변이: `Log.Count` 를 `Render` 로 등록하면 첫 시나리오도 두 백엔드에 다 간다. 몫이 돌림 차례를 따로 세면 one-backend 의 둘째 시나리오가 다른 백엔드로 간다.
 */
SW_TEST_CASE( AutomationPerBackendTest, SplitPartsTogetherMakeTheIndependentAssignment )
{
    const auto parseScenario = []( sw::string_view text )
    {
        sw::shared_ptr<sw::AutomationScenario> pScenario = sw::make_shared<sw::AutomationScenario>();
        SW_EXPECT_TRUE( pScenario->parse( text, "test.scenario.xml" ).has_value() ); // 람다라 REQUIRE 의 빈 return 을 쓸 수 없다
        return sw::shared_ptr<const sw::AutomationScenario>{ std::move( pScenario ) };
    };
    sw::AutomationScenarioTable table;
    table.emplace( sw::string( "log.scenario.xml" ), parseScenario( "<Scenario name=\"test.log\"><Expect watch=\"Log.Count\" key=\"Test.Line\" equals=\"0\"/><Pass/></Scenario>" ) );
    table.emplace( sw::string( "render.scenario.xml" ), parseScenario( "<Scenario name=\"test.render\"><Expect watch=\"Assets.Pending\" equals=\"0\"/><Pass/></Scenario>" ) );
    table.emplace( sw::string( "rule.scenario.xml" ), parseScenario( "<Scenario name=\"test.rule\"><WaitUntil watch=\"Assets.Pending\" equals=\"0\" timeoutWall=\"60\"/><Pass/></Scenario>" ) );

    sw::AutomationPerBackendParams params;
    params._listBackend                          = { "dx11", "dx12" };
    params._scenarioPath                         = "log.scenario.xml,render.scenario.xml,rule.scenario.xml";
    params._splitOffset                          = 0;
    params._split                                = sw::AutomationBackendSplit::Independent;
    const sw::vector<sw::string> listIndependent = sw::AutomationPerBackendTestAccess::assignScenarios( params, table );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listIndependent.size() );
    SW_EXPECT_EQUAL( sw::string( "log.scenario.xml,render.scenario.xml" ), listIndependent[0] );
    SW_EXPECT_EQUAL( sw::string( "render.scenario.xml,rule.scenario.xml" ), listIndependent[1] );

    params._split                                 = sw::AutomationBackendSplit::EveryBackendPart;
    const sw::vector<sw::string> listEveryBackend = sw::AutomationPerBackendTestAccess::assignScenarios( params, table );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listEveryBackend.size() );
    SW_EXPECT_EQUAL( sw::string( "render.scenario.xml" ), listEveryBackend[0] );
    SW_EXPECT_EQUAL( sw::string( "render.scenario.xml" ), listEveryBackend[1] );

    params._split                               = sw::AutomationBackendSplit::OneBackendPart;
    const sw::vector<sw::string> listOneBackend = sw::AutomationPerBackendTestAccess::assignScenarios( params, table );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listOneBackend.size() );
    SW_EXPECT_EQUAL( sw::string( "log.scenario.xml" ), listOneBackend[0] );
    SW_EXPECT_EQUAL( sw::string( "rule.scenario.xml" ), listOneBackend[1] );
}

/**
 * @brief [AutomationPerBackendTest] 렌더 이름 묶음(`RenderView.*`) 안이어도 등록이 `DrawnFrame` 인 값만 보는 시나리오는 하나에게 가고, 같은 묶음의 `Render` 값은 모두에게 간다
 * @details 변이: 나누기가 이름 묶음을 등록보다 먼저 보면 첫 시나리오도 두 백엔드에 다 간다.
 */
SW_TEST_CASE( AutomationPerBackendTest, DrawnFrameRegistrationOverridesTheNameGroup )
{
    const auto parseScenario = []( sw::string_view text )
    {
        sw::shared_ptr<sw::AutomationScenario> pScenario = sw::make_shared<sw::AutomationScenario>();
        SW_EXPECT_TRUE( pScenario->parse( text, "test.scenario.xml" ).has_value() ); // 람다라 REQUIRE 의 빈 return 을 쓸 수 없다
        return sw::shared_ptr<const sw::AutomationScenario>{ std::move( pScenario ) };
    };
    sw::AutomationScenarioTable table;
    table.emplace( sw::string( "cpu.scenario.xml" ), parseScenario( "<Scenario name=\"test.cpu\"><Expect watch=\"RenderView.OverflowCount\" equals=\"0\"/><Pass/></Scenario>" ) );
    table.emplace( sw::string( "gpu.scenario.xml" ), parseScenario( "<Scenario name=\"test.gpu\"><Expect watch=\"RenderView.DrawnCount\" equals=\"0\"/><Pass/></Scenario>" ) );

    sw::AutomationPerBackendParams params;
    params._listBackend                       = { "dx11", "dx12" };
    params._scenarioPath                      = "cpu.scenario.xml,gpu.scenario.xml";
    params._split                             = sw::AutomationBackendSplit::Independent;
    params._splitOffset                       = 0;
    const sw::vector<sw::string> listAssigned = sw::AutomationPerBackendTestAccess::assignScenarios( params, table );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listAssigned.size() );
    SW_EXPECT_EQUAL( params._scenarioPath, listAssigned[0] );
    SW_EXPECT_EQUAL( sw::string( "gpu.scenario.xml" ), listAssigned[1] );
}

/**
 * @brief [AutomationPerBackendTest] 그림 · 기록을 판정하는 단계는 등록이 판정 정도를 말하고, 이 프로세스에 등록이 없는 에디터 단계는 데이터의 `everyBackend` 로 모두에게 간다
 */
SW_TEST_CASE( AutomationPerBackendTest, BackendEvaluationComesFromTheStepNotATypeTable )
{
    for ( const sw::string_view type : { "ExpectImage", "ExpectImagesDiffer", "SimulateAppSuspend" } )
    {
        const sw::AutomationStepRegistration* pStep = sw::AutomationStepRegistry::find( type );
        SW_REQUIRE_TRUE( pStep != nullptr );
        SW_EXPECT_TRUE( pStep->_backendEvaluation == sw::AutomationBackendEvaluation::EveryBackend );
    }
    const sw::AutomationStepRegistration* pRecord = sw::AutomationStepRegistry::find( "Record" );
    SW_REQUIRE_TRUE( pRecord != nullptr );
    SW_EXPECT_TRUE( pRecord->_backendEvaluation == sw::AutomationBackendEvaluation::CrossCheck );

    const sw::string               gpuTests = "dev/editor/automation/engine/editor/self_tests_gpu.scenario.xml";
    sw::AutomationPerBackendParams params;
    params._listBackend                       = { "dx11", "dx12" };
    params._scenarioPath                      = "dev/editor/automation/engine/editor/self_tests_gpu.scenario.xml,dev/editor/automation/engine/editor/self_tests.scenario.xml";
    params._split                             = sw::AutomationBackendSplit::Independent;
    params._splitOffset                       = 0;
    const sw::vector<sw::string> listAssigned = sw::AutomationPerBackendTestAccess::assignScenarios( params, sw::AutomationPerBackendTestAccess::loadScenarios( params._scenarioPath ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listAssigned.size() );
    SW_EXPECT_EQUAL( params._scenarioPath, listAssigned[0] );
    SW_EXPECT_EQUAL( gpuTests, listAssigned[1] );
}

/**
 * @brief [AutomationPerBackendTest] CPU 값의 `<Record>` 만 있는 시나리오는 이어지는 백엔드 둘에게 가고(every-backend 몫), 렌더러 값을 적으면 모두에게 간다
 * @details 변이: `Record` 를 `EveryBackend` 로 등록하면 첫 시나리오가 네 백엔드에 가고, `OneBackend` 로 등록하면 견줄 둘째 백엔드가 없다.
 */
SW_TEST_CASE( AutomationPerBackendTest, RecordOnlyScenarioGoesToTwoBackends )
{
    const auto parseScenario = []( sw::string_view text )
    {
        sw::shared_ptr<sw::AutomationScenario> pScenario = sw::make_shared<sw::AutomationScenario>();
        SW_EXPECT_TRUE( pScenario->parse( text, "test.scenario.xml" ).has_value() ); // 람다라 REQUIRE 의 빈 return 을 쓸 수 없다
        return sw::shared_ptr<const sw::AutomationScenario>{ std::move( pScenario ) };
    };
    sw::AutomationScenarioTable table;
    table.emplace( sw::string( "a.scenario.xml" ), parseScenario( "<Scenario name=\"test.a\"><Record watch=\"Scene.ObjectCount\"/><Pass/></Scenario>" ) );
    table.emplace( sw::string( "b.scenario.xml" ), parseScenario( "<Scenario name=\"test.b\"><Expect watch=\"Log.Count\" key=\"Test.Line\" equals=\"0\"/><Pass/></Scenario>" ) );
    table.emplace( sw::string( "c.scenario.xml" ), parseScenario( "<Scenario name=\"test.c\"><Record watch=\"Render.GIError\"/><Pass/></Scenario>" ) );
    table.emplace( sw::string( "d.scenario.xml" ), parseScenario( "<Scenario name=\"test.d\"><Record watch=\"Scene.ObjectCount\"/><Pass/></Scenario>" ) );

    sw::AutomationPerBackendParams params;
    params._listBackend                          = { "dx11", "dx12", "vk", "gl" };
    params._scenarioPath                         = "a.scenario.xml,b.scenario.xml,c.scenario.xml,d.scenario.xml";
    params._splitOffset                          = 0;
    params._split                                = sw::AutomationBackendSplit::Independent;
    const sw::vector<sw::string> listIndependent = sw::AutomationPerBackendTestAccess::assignScenarios( params, table );
    SW_REQUIRE_EQUAL( size_t{ 4 }, listIndependent.size() );
    SW_EXPECT_EQUAL( sw::string( "a.scenario.xml,c.scenario.xml,d.scenario.xml" ), listIndependent[0] );
    SW_EXPECT_EQUAL( sw::string( "a.scenario.xml,c.scenario.xml" ), listIndependent[1] );
    SW_EXPECT_EQUAL( sw::string( "b.scenario.xml,c.scenario.xml" ), listIndependent[2] );
    SW_EXPECT_EQUAL( sw::string( "c.scenario.xml,d.scenario.xml" ), listIndependent[3] );

    params._split                                 = sw::AutomationBackendSplit::EveryBackendPart;
    const sw::vector<sw::string> listEveryBackend = sw::AutomationPerBackendTestAccess::assignScenarios( params, table );
    SW_REQUIRE_EQUAL( size_t{ 4 }, listEveryBackend.size() );
    SW_EXPECT_EQUAL( sw::string( "a.scenario.xml,c.scenario.xml,d.scenario.xml" ), listEveryBackend[0] );
    SW_EXPECT_EQUAL( sw::string( "c.scenario.xml" ), listEveryBackend[2] );

    params._split                               = sw::AutomationBackendSplit::OneBackendPart;
    const sw::vector<sw::string> listOneBackend = sw::AutomationPerBackendTestAccess::assignScenarios( params, table );
    SW_REQUIRE_EQUAL( size_t{ 4 }, listOneBackend.size() );
    SW_EXPECT_EQUAL( sw::string{}, listOneBackend[0] );
    SW_EXPECT_EQUAL( sw::string( "b.scenario.xml" ), listOneBackend[2] );
}

/**
 * @brief [AutomationPerBackendTest] 자식은 자기가 맡은 목록의 첫 시나리오 `<Launch>` 값만 받는다 — 체인의 첫 시나리오 값을 물려받으면 남의 미니게임으로 선다
 */
SW_TEST_CASE( AutomationPerBackendTest, EachChildStartsWithItsOwnFirstScenario )
{
    const sw::vector<sw::string>      listNone;
    const sw::AutomationScenarioTable table = sw::AutomationPerBackendTestAccess::loadScenarios(
        "dev/engine/automation/engine/render/hdr_output.scenario.xml,dev/engine/automation/engine/runner.scenario.xml,dev/engine/automation/engine/isolation.scenario.xml" );
    const sw::vector<sw::string> listFirst = sw::AutomationPerBackendTestAccess::makeLaunchArguments( "dev/engine/automation/engine/render/hdr_output.scenario.xml,dev/engine/automation/engine/runner.scenario.xml", table, listNone );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listFirst.size() );
    SW_EXPECT_EQUAL( sw::string( "-gv_displayOutput=HDR10ST2084" ), listFirst[1] );
    const sw::vector<sw::string> listSecond = sw::AutomationPerBackendTestAccess::makeLaunchArguments( "dev/engine/automation/engine/runner.scenario.xml", table, listNone );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listSecond.size() );
    SW_EXPECT_TRUE( listSecond[0].find( "-gv_firstScene=" ) == 0 );
    SW_EXPECT_TRUE( sw::AutomationPerBackendTestAccess::makeLaunchArguments( "dev/engine/automation/engine/runner.scenario.xml", table, { "-gv_firstScene=x" } ).empty() );
    SW_EXPECT_TRUE( sw::AutomationPerBackendTestAccess::makeLaunchArguments( "dev/engine/automation/engine/isolation.scenario.xml", table, listNone ).empty() );
}

/**
 * @brief [AutomationPerBackendTest] 프로세스 시한은 자식이 맡은 목록으로 잰다 — 나눠서 한 단계만 맡은 자식은 체인 전체보다 짧고, 맡은 목록의 단계마다 몫을 더한다
 * @details 변이: 체인 전체(`params._scenarioPath`)로 한 번 재어 모든 자식에게 주면 한 단계를 맡은 자식이 멈춰도 체인 전체만큼 기다렸다.
 */
SW_TEST_CASE( AutomationPerBackendTest, KillTimeoutFollowsEachChildsOwnStages )
{
    const sw::string                  chainList = "dev/engine/automation/engine/isolation.scenario.xml,dev/engine/automation/engine/window_present.scenario.xml";
    const sw::AutomationScenarioTable table     = sw::AutomationPerBackendTestAccess::loadScenarios( chainList );
    const sw::Duration                isolation = sw::AutomationPerBackendTestAccess::computeProcessKillTimeout( "dev/engine/automation/engine/isolation.scenario.xml", table );
    const sw::Duration                present   = sw::AutomationPerBackendTestAccess::computeProcessKillTimeout( "dev/engine/automation/engine/window_present.scenario.xml", table );
    const sw::Duration                chain     = sw::AutomationPerBackendTestAccess::computeProcessKillTimeout( chainList, table );
    SW_EXPECT_TRUE( isolation > sw::Duration::zero() );
    SW_EXPECT_TRUE( isolation < chain );
    SW_EXPECT_TRUE( chain == isolation + present );
}

SW_TEST_FILE_END()
