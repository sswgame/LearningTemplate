// RHIDiagnosticSwitches::resolveSwitch — EngineConfig `_rhi` 의 진단 칸(`_validationLayer` · `_dred`)이 기본값이고 시작 인자(`-rhi-validation` · `-rhi-dred`, `=0` 은 끔)가 이긴다. 값이 없으면 짐작하지 않고 오류다.
#include "pch.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/System/Subsystem/EngineDevArguments.h"
#include "Engine/Rendering/Graphics/RHI/RHIDiagnosticSwitches.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestRHIDiagnosticSwitches )

using namespace sw;

namespace
{
    /** @struct RHIDiagnosticSwitchesTestAccess @brief `RHIDiagnosticSwitches` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RHIDiagnosticSwitchesTestAccess
    {
        static constexpr const utf8* kResolveSwitch = "resolveSwitch";

        static expected<bool> resolveSwitch( RHIDiagnosticSwitch configValue, string_view argumentSpelling, const CommandLine* pCommandLine, RHIDiagnosticBuild build ) { return test::ReflectedMethod<expected<bool>( RHIDiagnosticSwitch, string_view, const CommandLine*, RHIDiagnosticBuild )>::callStatic<RHIDiagnosticSwitches>( kResolveSwitch, configValue, argumentSpelling, pCommandLine, build ); }
    };

    /** @brief @p pArgument 하나(없으면 nullptr)를 받은 명령줄 표를 @p outCommandLine 에 채웁니다. */
    void parseDiagnosticCommandLine( CommandLine& outCommandLine, const utf8* pArgument )
    {
        outCommandLine.initialize();
        utf8* argv[] = { const_cast<utf8*>( "TestApp.exe" ), const_cast<utf8*>( pArgument ) };
        outCommandLine.parse( pArgument != nullptr ? 2 : 1, argv, test::TestRunner::makeScratchPath( "base" ) );
        SW_EXPECT_TRUE( outCommandLine.getParseErrors().empty() );
    }

    /** @brief 검증 층 칸을 @p configValue · @p build 로 풉니다(값이 있다고 단언한다). */
    bool resolveValidation( RHIDiagnosticSwitch configValue, const CommandLine* pCommandLine, RHIDiagnosticBuild build )
    {
        const expected<bool> result = RHIDiagnosticSwitchesTestAccess::resolveSwitch( configValue, EngineDevArguments::kRHIValidation._pSpelling, pCommandLine, build );
        SW_EXPECT_TRUE( result.has_value() );
        return result.has_value() && *result;
    }
} // namespace

/** @brief [RHIDiagnosticSwitchTest] 인자가 없으면 설정값이다 — DebugBuildOnly 는 Debug 만, NonShippingOnly 는 Debug · Release 만, On · Off 는 구성과 상관없다. */
SW_TEST_CASE( RHIDiagnosticSwitchTest, ConfigValueDecidesWithoutArgument )
{
    CommandLine commandLine;
    parseDiagnosticCommandLine( commandLine, nullptr );

    SW_EXPECT_TRUE( resolveValidation( RHIDiagnosticSwitch::DebugBuildOnly, &commandLine, RHIDiagnosticBuild::Debug ) );
    SW_EXPECT_FALSE( resolveValidation( RHIDiagnosticSwitch::DebugBuildOnly, &commandLine, RHIDiagnosticBuild::Release ) );
    SW_EXPECT_TRUE( resolveValidation( RHIDiagnosticSwitch::NonShippingOnly, &commandLine, RHIDiagnosticBuild::Release ) );
    SW_EXPECT_FALSE( resolveValidation( RHIDiagnosticSwitch::NonShippingOnly, &commandLine, RHIDiagnosticBuild::Shipping ) );
    SW_EXPECT_TRUE( resolveValidation( RHIDiagnosticSwitch::On, &commandLine, RHIDiagnosticBuild::Shipping ) );
    SW_EXPECT_FALSE( resolveValidation( RHIDiagnosticSwitch::Off, &commandLine, RHIDiagnosticBuild::Debug ) );
    // 엔진 서비스가 없는 실행(명령줄 표 없음)도 설정값을 따른다.
    SW_EXPECT_FALSE( resolveValidation( RHIDiagnosticSwitch::DebugBuildOnly, nullptr, RHIDiagnosticBuild::Release ) );
}

/** @brief [RHIDiagnosticSwitchTest] `-rhi-validation` 은 Release 기본(끔)을 켜고, `-rhi-validation=0` 은 Debug 기본(켬)을 끈다. */
SW_TEST_CASE( RHIDiagnosticSwitchTest, ArgumentOverridesConfig )
{
    CommandLine commandLineOn;
    parseDiagnosticCommandLine( commandLineOn, "-rhi-validation" );
    SW_EXPECT_TRUE( resolveValidation( RHIDiagnosticSwitch::DebugBuildOnly, &commandLineOn, RHIDiagnosticBuild::Release ) );
    SW_EXPECT_TRUE( resolveValidation( RHIDiagnosticSwitch::Off, &commandLineOn, RHIDiagnosticBuild::Release ) );

    CommandLine commandLineOff;
    parseDiagnosticCommandLine( commandLineOff, "-rhi-validation=0" );
    SW_EXPECT_FALSE( resolveValidation( RHIDiagnosticSwitch::DebugBuildOnly, &commandLineOff, RHIDiagnosticBuild::Debug ) );
    SW_EXPECT_FALSE( resolveValidation( RHIDiagnosticSwitch::On, &commandLineOff, RHIDiagnosticBuild::Debug ) );
}

/** @brief [RHIDiagnosticSwitchTest] 진단마다 제 인자만 본다 — `-rhi-dred` 는 배포 구성의 DRED 를 켜고 검증 층은 건드리지 않는다. */
SW_TEST_CASE( RHIDiagnosticSwitchTest, EachSwitchReadsItsOwnArgument )
{
    CommandLine commandLine;
    parseDiagnosticCommandLine( commandLine, "-rhi-dred" );
    const expected<bool> dred = RHIDiagnosticSwitchesTestAccess::resolveSwitch( RHIDiagnosticSwitch::NonShippingOnly, CommandLine::getArgumentSpelling( CommandLineArgument::RHI_DRED ), &commandLine, RHIDiagnosticBuild::Shipping );
    SW_EXPECT_TRUE( dred.has_value() && *dred );
    SW_EXPECT_FALSE( resolveValidation( RHIDiagnosticSwitch::DebugBuildOnly, &commandLine, RHIDiagnosticBuild::Release ) );
}

/** @brief [RHIDiagnosticSwitchTest] `-rhi-breadcrumbs=0` 은 개발 구성 기본(켬)의 GPU 브레드크럼을 끄고, `-rhi-breadcrumbs` 는 배포 구성에서 켠다 — 검증 층은 건드리지 않는다. */
SW_TEST_CASE( RHIDiagnosticSwitchTest, BreadcrumbsArgumentDecidesAtStartup )
{
    CommandLine commandLineOff;
    parseDiagnosticCommandLine( commandLineOff, "-rhi-breadcrumbs=0" );
    const expected<bool> off = RHIDiagnosticSwitchesTestAccess::resolveSwitch( RHIDiagnosticSwitch::NonShippingOnly, CommandLine::getArgumentSpelling( CommandLineArgument::RHI_BREADCRUMBS ), &commandLineOff, RHIDiagnosticBuild::Release );
    SW_EXPECT_TRUE( off.has_value() && *off == false );

    CommandLine commandLineOn;
    parseDiagnosticCommandLine( commandLineOn, "-rhi-breadcrumbs" );
    const expected<bool> on = RHIDiagnosticSwitchesTestAccess::resolveSwitch( RHIDiagnosticSwitch::NonShippingOnly, CommandLine::getArgumentSpelling( CommandLineArgument::RHI_BREADCRUMBS ), &commandLineOn, RHIDiagnosticBuild::Shipping );
    SW_EXPECT_TRUE( on.has_value() && *on );
    SW_EXPECT_TRUE( resolveValidation( RHIDiagnosticSwitch::DebugBuildOnly, &commandLineOn, RHIDiagnosticBuild::Debug ) );
}

/** @brief [RHIDiagnosticSwitchTest] 파일에 값이 없으면(None) 인자가 있어도 오류다 — 기본값을 짐작하지 않고, 오류 대상은 인자 철자다. */
SW_TEST_CASE( RHIDiagnosticSwitchTest, MissingConfigValueIsAnError )
{
    CommandLine commandLine;
    parseDiagnosticCommandLine( commandLine, "-rhi-dred" );
    const expected<bool> result = RHIDiagnosticSwitchesTestAccess::resolveSwitch( RHIDiagnosticSwitch::None, CommandLine::getArgumentSpelling( CommandLineArgument::RHI_DRED ), &commandLine, RHIDiagnosticBuild::Debug );
    SW_EXPECT_FALSE( result.has_value() );
    SW_EXPECT_TRUE( result.error().type() == Error::Type::InvalidArgument );
    SW_EXPECT_TRUE( result.error().detail() == "rhi-dred" );
}

/**
 * @brief [RHIDiagnosticSwitchTest] 셋을 한 번에 풀면 배포 구성은 검증 층을 켜지 않는다(On 이어도) — DRED · 표지는 배포에서도 설정대로다. 칸 하나라도 비면 그 칸의 오류다.
 * @details 변이: 배포 구성의 검증 층 거르기를 빼면 첫 기대가 진다.
 */
SW_TEST_CASE( RHIDiagnosticSwitchTest, SwitchSetDropsValidationLayerInShipping )
{
    CommandLine commandLine;
    parseDiagnosticCommandLine( commandLine, nullptr );
    RHISettings config{};
    config._validationLayer = RHIDiagnosticSwitch::On;
    config._dred            = RHIDiagnosticSwitch::On;
    config._gpuBreadcrumbs  = RHIDiagnosticSwitch::Off;

    const expected<RHIDiagnosticSwitches> shipping = RHIDiagnosticSwitches::resolve( config, &commandLine, RHIDiagnosticBuild::Shipping );
    SW_REQUIRE_TRUE( shipping.has_value() );
    SW_EXPECT_FALSE( shipping->_bValidationLayer );
    SW_EXPECT_TRUE( shipping->_bDRED );
    SW_EXPECT_FALSE( shipping->_bGPUBreadcrumbs );

    const expected<RHIDiagnosticSwitches> release = RHIDiagnosticSwitches::resolve( config, &commandLine, RHIDiagnosticBuild::Release );
    SW_REQUIRE_TRUE( release.has_value() );
    SW_EXPECT_TRUE( release->_bValidationLayer );

    config._gpuBreadcrumbs                      = RHIDiagnosticSwitch::None;
    const expected<RHIDiagnosticSwitches> unset = RHIDiagnosticSwitches::resolve( config, &commandLine, RHIDiagnosticBuild::Release );
    SW_EXPECT_FALSE( unset.has_value() );
    SW_EXPECT_TRUE( unset.has_value() == false && unset.error().detail() == "rhi-breadcrumbs" );
}

SW_TEST_FILE_END()
