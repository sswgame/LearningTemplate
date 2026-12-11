// 플레이 중 리로드 단계의 읽기 — 모듈 다시 짓기 판 표 · 설정 덮어쓰기 경로 · 단계 속성 검사(nogpu). 빌드 도구를 부르는 실행은 시나리오(desktop/editor/playreload)가 본다.
#include "pch.h"

#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Automation/AutomationScenario.h"
#include "Dev/Engine/Automation/AutomationStepParams.h"
#include "Dev/Engine/Automation/AutomationStepRegistry.h"
#include "Dev/Tools/AssetReload/AutomationHotReloadSteps.h"

#include "Engine/Config/ConfigSubsystem.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;

namespace
{
    /** @brief 단계 하나뿐인 시나리오 글을 읽어 그 단계를 등록된 검사 함수에 넣습니다(실행기의 시작 검사와 같은 길). */
    expected<void> validateSingleStep( string_view stepXML )
    {
        AutomationScenario                        scenario;
        StringBuilder<constant::buffer::kMax1024> text;
        text.appendFormat( "<Scenario name=\"test.reloadsteps\">%#<Pass/></Scenario>", stepXML );
        const auto parsed = scenario.parse( text.view(), "test.scenario.xml" );
        if ( parsed.has_value() == false )
            return parsed;
        const AutomationStep&                   step          = scenario.getSteps().front();
        const AutomationStepRegistration* const pRegistration = AutomationStepRegistry::find( step._kind );
        if ( pRegistration == nullptr || pRegistration->_pValidate == nullptr )
            return sw::unexpected( Error{ ErrorKind::NotFound, "no registered step validator", step._kind } );
        return pRegistration->_pValidate( step );
    }
} // namespace

/** @brief [AutomationHotReloadStepsTest] 판 표에서 이름으로 판을 읽는다 — 없는 판 · 빈 글 · 빌드 트리를 벗어나는 머리 경로 · JSON 이 아닌 표는 오류다 */
SW_TEST_CASE( AutomationHotReloadStepsTest, VariantTableReadsOnlyWellFormedVariants )
{
    const auto parse = []( string_view variants )
    {
        StringBuilder<constant::buffer::kMax1024> text;
        text.appendFormat( R"({ "_baseline": { "_header": "sw/dev/Probe.h", "_text": "#define STEP 0\n" }, "_mapVariant": { %# } })", variants );
        return ConfigSubsystem::parseConfig<ModuleRebuildVariantTable>( text.view(), "table.json" );
    };
    const expected<ModuleRebuildVariantTable> table = parse( R"("next": { "_header": "sw/dev/Probe.h", "_text": "#define STEP 1\n" })" );
    SW_REQUIRE_TRUE( table.has_value() );
    const expected<ModuleRebuildVariant> next = table->find( "next" );
    SW_REQUIRE_TRUE( next.has_value() );
    SW_EXPECT_EQUAL( string( "sw/dev/Probe.h" ), next->_header );
    SW_EXPECT_EQUAL( string( "#define STEP 1\n" ), next->_text );
    SW_EXPECT_EQUAL( string( "#define STEP 0\n" ), table->_baseline._text );
    SW_EXPECT_FALSE( table->find( "missing" ).has_value() );

    SW_EXPECT_FALSE( parse( R"("escape": { "_header": "../Source/Probe.h", "_text": "x" })" ).has_value() ); // `..` 로 추적 소스를 덮지 못한다
    SW_EXPECT_FALSE( parse( R"("blank": { "_header": "sw/dev/Probe.h", "_text": "" })" ).has_value() );
    SW_EXPECT_FALSE( parse( R"("other": { "_header": "sw/dev/Other.h", "_text": "x" })" ).has_value() ); // 기본 글이 없는 머리는 끝에 되돌릴 글이 없다
    SW_EXPECT_LOG( "Serialization.NotRead" );
    // 표 전체가 객체가 아닌 글은 parse 를 거치지 않는다(parse 는 판 자리에 끼워 넣어 JSON 문법 오류가 된다)
    SW_EXPECT_FALSE( ConfigSubsystem::parseConfig<ModuleRebuildVariantTable>( "[ 1, 2 ]", "table.json" ).has_value() );
}

/** @brief [AutomationHotReloadStepsTest] 기본 글(_baseline)이 없거나 비거나 빌드 트리를 벗어나는 표는 읽히지 않는다 — 판 머리를 되돌릴 글을 디스크에서 원본으로 맡기지 않는다 */
SW_TEST_CASE( AutomationHotReloadStepsTest, VariantTableNeedsABaseline )
{
    const auto parse = []( string_view text )
    { return ConfigSubsystem::parseConfig<ModuleRebuildVariantTable>( text, "table.json" ); };
    SW_EXPECT_LOG( "Serialization.RequiredMissing" ); // 선언 뒤에 남은 로그만 세므로 첫 읽기보다 앞에 둔다
    SW_EXPECT_FALSE( parse( R"({ "_mapVariant": { "next": { "_header": "sw/dev/Probe.h", "_text": "x" } } })" ).has_value() );
    SW_EXPECT_FALSE( parse( R"({ "_baseline": { "_header": "sw/dev/Probe.h", "_text": "" }, "_mapVariant": {} })" ).has_value() );
    SW_EXPECT_FALSE( parse( R"({ "_baseline": { "_header": "../Probe.h", "_text": "x" }, "_mapVariant": {} })" ).has_value() );
}

/** @brief [AutomationHotReloadStepsTest] 저장소의 판 표(Config/Dev/DevConfig.json:_moduleRebuildVariants)는 시나리오가 쓰는 세 판을 읽힌다 — 데이터가 틀리면 시나리오 전에 여기서 진다 */
SW_TEST_CASE( AutomationHotReloadStepsTest, ShippedVariantTableHasTheScenarioVariants )
{
    const expected<ModuleRebuildVariantTable> table = ConfigSubsystem::readConfig( ModuleRebuildVariantTable::kConfigFile );
    SW_REQUIRE_TRUE( table.has_value() );
    const expected<ModuleRebuildVariant> next    = table->find( "probe-next" );
    const expected<ModuleRebuildVariant> broken  = table->find( "probe-broken" );
    const expected<ModuleRebuildVariant> foreign = table->find( "probe-foreign" );
    SW_REQUIRE_TRUE( next.has_value() );
    SW_REQUIRE_TRUE( broken.has_value() );
    SW_REQUIRE_TRUE( foreign.has_value() );
    SW_EXPECT_EQUAL( next->_header, broken->_header );                // 같은 판 머리를 덮는다 — 끝의 되돌리기가 한 파일이다
    SW_EXPECT_EQUAL( next->_header, foreign->_header );
    SW_EXPECT_TRUE( broken->_text.find( "#error" ) != string::npos ); // 컴파일 오류 판
    // 리로드 준비가 거절하는 판: 빌드는 되고(오류 줄 없음) 확인용 컴포넌트가 남의 모듈 이름 등록자를 켠다(HotReloadTestComponent.cpp)
    SW_EXPECT_TRUE( foreign->_text.find( "SW_HOTRELOAD_PROBE_FOREIGN_REGISTRAR" ) != string::npos );
    SW_EXPECT_TRUE( foreign->_text.find( "#error" ) == string::npos );
    // 시나리오 끝에 쓰는 기본 글은 판 100(STEP 0)이다 — playreload 의 첫 `HotReload.TestVersion == 100` 과 맞는다
    SW_EXPECT_EQUAL( next->_header, table->_baseline._header );
    SW_EXPECT_TRUE( table->_baseline._text.find( "SW_HOTRELOAD_PROBE_STEP 0" ) != string::npos );
}

/** @brief [AutomationHotReloadStepsTest] 설정 덮어쓰기 경로는 Config/ 아래 .json 상대 경로만 받는다 */
SW_TEST_CASE( AutomationHotReloadStepsTest, ConfigFileMustBeARelativeJSONPath )
{
    SW_EXPECT_TRUE( AutomationHotReloadSteps::validateConfigFile( "Editor/editortooldefaults.json" ).has_value() );
    SW_EXPECT_FALSE( AutomationHotReloadSteps::validateConfigFile( "" ).has_value() );
    SW_EXPECT_FALSE( AutomationHotReloadSteps::validateConfigFile( "../Source/a.json" ).has_value() );
    SW_EXPECT_FALSE( AutomationHotReloadSteps::validateConfigFile( "Editor/../../a.json" ).has_value() );
    SW_EXPECT_FALSE( AutomationHotReloadSteps::validateConfigFile( "/etc/a.json" ).has_value() );
    SW_EXPECT_FALSE( AutomationHotReloadSteps::validateConfigFile( "C:/a.json" ).has_value() );
    SW_EXPECT_FALSE( AutomationHotReloadSteps::validateConfigFile( "Editor/a.xml" ).has_value() );
}

/** @brief [AutomationHotReloadStepsTest] 단계 속성 검사 — OverwriteConfig 는 configFile 이 필수이고 경로 규칙을 따르며, RestoreOverwrites 는 속성이 없다 */
SW_TEST_CASE( AutomationHotReloadStepsTest, StepAttributesAreValidatedAtLoad )
{
    SW_EXPECT_TRUE( validateSingleStep( "<OverwriteConfig configFile=\"Editor/editortooldefaults.json\"/>" ).has_value() );
    SW_EXPECT_FALSE( validateSingleStep( "<OverwriteConfig/>" ).has_value() );
    SW_EXPECT_FALSE( validateSingleStep( "<OverwriteConfig configFile=\"../Config/a.json\"/>" ).has_value() );
    SW_EXPECT_FALSE( validateSingleStep( "<OverwriteConfig configFile=\"Editor/a.json\" form=\"typo\"/>" ).has_value() ); // 모르는 속성
    SW_EXPECT_TRUE( validateSingleStep( "<RestoreOverwrites/>" ).has_value() );
    SW_EXPECT_FALSE( validateSingleStep( "<RestoreOverwrites file=\"x\"/>" ).has_value() );
}

/** @brief [AutomationHotReloadStepsTest] RebuildModule 의 인자: name 은 필수, variant 는 선택이다(등록은 모듈 리로드가 있는 구성만 하지만 스키마는 어디서나 본다) */
SW_TEST_CASE( AutomationHotReloadStepsTest, RebuildModuleNeedsAName )
{
    AutomationScenario scenario;
    SW_REQUIRE_TRUE( scenario.parse( "<Scenario name=\"test.rebuild\"><RebuildModule variant=\"probe-next\"/><RebuildModule name=\"SWGame\"/>"
                                     "<RebuildModule name=\"SWGame\" variant=\"probe-next\"/><Pass/></Scenario>",
                                     "test.scenario.xml" )
                         .has_value() );
    SW_REQUIRE_TRUE( scenario.getSteps().size() >= 3u );
    SW_EXPECT_FALSE( AutomationStep::validateProperties<AutomationRebuildModuleParams>( scenario.getSteps()[0] ).has_value() );
    SW_EXPECT_TRUE( AutomationStep::validateProperties<AutomationRebuildModuleParams>( scenario.getSteps()[1] ).has_value() );
    SW_EXPECT_TRUE( AutomationStep::validateProperties<AutomationRebuildModuleParams>( scenario.getSteps()[2] ).has_value() );
}
