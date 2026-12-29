// CommandLine — 기본값 · 인자마다 철자 하나 · RHI 플래그 · 커스텀 인자 · "적혔는가" 와 "읽히는가" · 열거형 조회 = 문자열 조회 · 값 빠진 인자 · initialize 의 표 비우기 · 목록 인자 · 다음 인자 값 · 응답 파일 · 층이 올린 인자(`CommandLineOption`).
// 틀린 인자(모르는 이름 · 빠진 값)는 경고 없이 `getParseErrors` 에 모인다(호스트가 기동을 멈춘다) — 케이스는 그 수를 본다.
#include "pch.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringUtil.h"

#include "Framework/TestCaseRegistration.h"

namespace sw
{
    /** @struct CommandLineTestAccess @brief `CommandLine` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CommandLineTestAccess
    {
        static void parse( CommandLine& self, int32 argc, utf16* pPpArgv[], const AbsolutePath& baseFolder, const AbsolutePath& outputFolder = {} )
        {
            self._outputFolder = outputFolder;
            self.parseArgv( argc, pPpArgv, baseFolder );
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestCommandLine )

// 층이 올리는 인자의 견본이다. Core 는 개발 도구의 인자를 모르므로(`-scenario` · `-EnableEditor` 같은 철자는 읽는 층의 표에 있다) 이 파일이 제 인자를 선언해 등록한다.
// 철자는 어느 층의 표와도 겹치지 않는다(등록은 철자가 겹치면 단언으로 멈춘다).
constexpr sw::CommandLineOption kLayerFlag{ "layer-test-flag" };
constexpr sw::CommandLineOption kLayerCheck{ "layer-test-check" };
constexpr sw::CommandLineOption kLayerPath{ "layer-test-dir" };
constexpr sw::CommandLineOption kLayerOffset{ "layer-test-offset", -1, 100 };
constexpr sw::CommandLineOption kLayerRun{ "layer-test-run", sw::CommandLineRunMode::Unattended };
constexpr sw::CommandLineOption kLayerScope{ "layer-test-scope", sw::CommandLineTextRule::NonEmpty };

const sw::CommandLineOptionAutoRegister s_arrLayerAutoRegister[] = {
    { kLayerFlag, false }, { kLayerCheck, false }, { kLayerPath, sw::CommandLineDiskPath{} }, { kLayerOffset, 0 }, { kLayerRun, "" }, { kLayerScope, "" },
};

/**
 * @brief Width 기본값 존재
 */
SW_TEST_CASE( CommandLineTest, WindowSizeHasNoCommandLineDefault )
{
    sw::CommandLine commandManager;
    commandManager.initialize();

    // 창 크기의 기본값은 EngineConfig 가 갖는다. 여기서 기본값을 돌려주면 호출부의
    //   h = config._window._height;  tryGetArgument( HEIGHT, h );
    // 가 설정값을 항상 덮어쓴다 — 1280×720 설정이 무시되고 1280×1280 으로 뜬다.
    int32 width{ -1 };
    SW_EXPECT_FALSE( commandManager.tryGetArgument( sw::CommandLineArgument::WIDTH, width ) );
    SW_EXPECT_EQUAL( -1, width );

    int32 height{ -1 };
    SW_EXPECT_FALSE( commandManager.tryGetArgument( sw::CommandLineArgument::HEIGHT, height ) );
    SW_EXPECT_EQUAL( -1, height );
}

/**
 * @brief Width 인자 파싱
 */
SW_TEST_CASE( CommandLineTest, ParseWidthArgument )
{
    sw::CommandLine commandManager;
    commandManager.initialize();

    utf8* argv[] = {
        const_cast<utf8*>( "TestApp.exe" ),
        const_cast<utf8*>( "W=1920" ),
    };
    commandManager.parse( 2, argv, sw::test::TestRunner::makeScratchPath( "base" ) );

    int32 width{ 0 };
    bool  bHasWidth = commandManager.tryGetArgument( sw::CommandLineArgument::WIDTH, width );
    SW_EXPECT_TRUE( bHasWidth );
    SW_EXPECT_EQUAL( 1920, width );
}

/**
 * @brief 좁은 정수 형식으로 읽을 때 범위 밖 값은 거절한다
 * @details 잘라 넣으면 300 이 uint8 에서 44 가 되고 읽는 쪽은 성공으로 본다. 음수는 부호 없는 형식에 들지 않는다.
 *          음수는 범위가 -1 을 받는 층 인자(`kLayerOffset`)로 본다(`-H` 는 1 부터라 `parse` 가 먼저 거절한다).
 */
SW_TEST_CASE( CommandLineTest, NarrowIntegerOutOfRangeIsRefused )
{
    sw::CommandLine commandManager;
    commandManager.initialize();
    utf8* argv[] = {
        const_cast<utf8*>( "TestApp.exe" ),
        const_cast<utf8*>( "W=300" ),
        const_cast<utf8*>( "-layer-test-offset=-1" ),
    };
    commandManager.parse( 3, argv, sw::test::TestRunner::makeScratchPath( "base" ) );
    SW_REQUIRE_TRUE( commandManager.getParseErrors().empty() );

    uint8 narrowWidth{ 7 };
    SW_EXPECT_FALSE( commandManager.tryGetArgument( sw::CommandLineArgument::WIDTH, narrowWidth ) );
    SW_EXPECT_EQUAL( uint8{ 7 }, narrowWidth );
    uint16 width{ 0 };
    SW_EXPECT_TRUE( commandManager.tryGetArgument( sw::CommandLineArgument::WIDTH, width ) );
    SW_EXPECT_EQUAL( uint16{ 300 }, width );

    uint32 unsignedOffset{ 7 };
    SW_EXPECT_FALSE( commandManager.tryGetArgument( kLayerOffset, unsignedOffset ) );
    int16 offset{ 0 };
    SW_EXPECT_TRUE( commandManager.tryGetArgument( kLayerOffset, offset ) );
    SW_EXPECT_EQUAL( int16{ -1 }, offset );
}

/** @brief 범위 표(`SW_ARGUMENT_RANGE`) 밖의 값은 `parse` 가 거절하고 양 끝 값은 받는다. `-workers` 는 1 ~ 64 다. */
SW_TEST_CASE( CommandLineTest, RangeRowRefusesValueOutsideMinMax )
{
    const sw::CommandLineArgumentRange range = sw::CommandLine::getArgumentRange( sw::CommandLineArgument::WORKERS );
    SW_REQUIRE_EQUAL( 1, range._minValue );
    SW_REQUIRE_EQUAL( 64, range._maxValue );

    for ( const utf8* pRefused : { "-workers=0", "-workers=65" } )
    {
        sw::CommandLine commandManager;
        commandManager.initialize();
        utf8* argv[] = { const_cast<utf8*>( "App.exe" ), const_cast<utf8*>( pRefused ) };
        commandManager.parse( 2, argv, sw::test::TestRunner::makeScratchPath( "base" ) );
        SW_EXPECT_EQUAL( size_t( 1 ), commandManager.getParseErrors().size() );
        SW_EXPECT_FALSE( commandManager.isArgumentProvided( sw::CommandLineArgument::WORKERS ) );
    }

    sw::CommandLine commandManager;
    commandManager.initialize();
    utf8* argv[] = { const_cast<utf8*>( "App.exe" ), const_cast<utf8*>( "-workers=64" ) };
    commandManager.parse( 2, argv, sw::test::TestRunner::makeScratchPath( "base" ) );
    SW_REQUIRE_TRUE( commandManager.getParseErrors().empty() );
    int32 workerCount{ 0 };
    SW_EXPECT_TRUE( commandManager.tryGetArgument( sw::CommandLineArgument::WORKERS, workerCount ) );
    SW_EXPECT_EQUAL( 64, workerCount );
}

/**
 * @brief 열거자 이름은 명령줄 키가 아니다 — 인자마다 철자는 표에 적은 하나다
 * @details 열거자 이름까지 키로 받으면 같은 인자에 철자가 둘씩 생긴다(`-WIDTH` · `-W`, `-LANGUAGE` · `-lang`). 문서 · 스크립트가
 *          서로 다른 철자를 쓰기 시작하면 어느 쪽이 원본인지 알 수 없다.
 */
SW_TEST_CASE( CommandLineTest, EnumeratorNameIsNotACommandLineKey )
{
    sw::CommandLine commandManager;
    commandManager.initialize();

    utf8* argv[] = {
        const_cast<utf8*>( "TestApp.exe" ),
        const_cast<utf8*>( "-WIDTH=800" ),
        const_cast<utf8*>( "-LANGUAGE=ko_kr" ),
        const_cast<utf8*>( "-language=ko_kr" ),
        const_cast<utf8*>( "-VSYNC" ),
        const_cast<utf8*>( "-LAYER_TEST_FLAG" ),
        const_cast<utf8*>( "-LayerTestFlag" ),
    };
    commandManager.parse( 7, argv, sw::test::TestRunner::makeScratchPath( "base" ) );
    SW_EXPECT_EQUAL( size_t( 6 ), commandManager.getParseErrors().size() ); // 프로그램 이름 밖의 여섯 모두 모르는 이름이다

    SW_EXPECT_FALSE( commandManager.isArgumentProvided( sw::CommandLineArgument::WIDTH ) );
    SW_EXPECT_FALSE( commandManager.isArgumentProvided( sw::CommandLineArgument::LANGUAGE ) );
    SW_EXPECT_FALSE( commandManager.isArgumentProvided( sw::CommandLineArgument::VSYNC ) );
    SW_EXPECT_FALSE( commandManager.isArgumentProvided( kLayerFlag ) );

    utf8* spellingArgv[] = {
        const_cast<utf8*>( "TestApp.exe" ),
        const_cast<utf8*>( "-W=800" ),
        const_cast<utf8*>( "-lang=ko_kr" ),
        const_cast<utf8*>( "-vsync" ),
        const_cast<utf8*>( "-layer-test-flag" ),
        const_cast<utf8*>( "--layer-test-check" ),
    };
    commandManager.parse( 6, spellingArgv, sw::test::TestRunner::makeScratchPath( "base" ) );

    int32 width{ 0 };
    SW_EXPECT_TRUE( commandManager.tryGetArgument( sw::CommandLineArgument::WIDTH, width ) );
    SW_EXPECT_EQUAL( 800, width );
    sw::string language;
    SW_EXPECT_TRUE( commandManager.tryGetArgument( sw::CommandLineArgument::LANGUAGE, language ) );
    SW_EXPECT_EQUAL( sw::string( "ko_kr" ), language );
    SW_EXPECT_TRUE( commandManager.isArgumentProvided( sw::CommandLineArgument::VSYNC ) );
    SW_EXPECT_TRUE( commandManager.isArgumentProvided( kLayerFlag ) );
    SW_EXPECT_TRUE( commandManager.isArgumentProvided( kLayerCheck ) );
}

/** @brief `readText` · `isTextGiven` 은 빈 글(`-key=`)을 적지 않은 것과 같게 본다. `tryGetArgument` 는 빈 글도 읽는다. */
SW_TEST_CASE( CommandLineTest, EmptyTextCountsAsNotGiven )
{
    sw::CommandLine commandManager;
    commandManager.initialize();
    utf8* argv[] = { const_cast<utf8*>( "TestApp.exe" ), const_cast<utf8*>( "-lang=" ) };
    commandManager.parse( 2, argv, sw::test::TestRunner::makeScratchPath( "base" ) );
    SW_REQUIRE_TRUE( commandManager.getParseErrors().empty() );

    sw::string language;
    SW_EXPECT_TRUE( commandManager.tryGetArgument( sw::CommandLineArgument::LANGUAGE, language ) );
    SW_EXPECT_FALSE( commandManager.readText( sw::CommandLineArgument::LANGUAGE, language ) );
    SW_EXPECT_FALSE( commandManager.isTextGiven( sw::CommandLineArgument::LANGUAGE ) );

    utf8* givenArgv[] = { const_cast<utf8*>( "TestApp.exe" ), const_cast<utf8*>( "-lang=ko_kr" ) };
    commandManager.parse( 2, givenArgv, sw::test::TestRunner::makeScratchPath( "base" ) );
    SW_EXPECT_TRUE( commandManager.readText( sw::CommandLineArgument::LANGUAGE, language ) );
    SW_EXPECT_EQUAL( sw::string( "ko_kr" ), language );
    SW_EXPECT_TRUE( commandManager.isTextGiven( sw::CommandLineArgument::LANGUAGE ) );
}

/**
 * @brief 없는 인자는 false
 */
SW_TEST_CASE( CommandLineTest, GetArgumentNotFoundReturnsFalse )
{
    sw::CommandLine commandManager;
    commandManager.initialize();

    sw::string cookedDir;
    bool       bHasCookedDir = commandManager.tryGetArgument( kLayerPath, cookedDir );
    SW_EXPECT_FALSE( bHasCookedDir );
}

/**
 * @brief 여러 낱말 인자는 하이픈 철자 하나만 받는다 — 하이픈 없는 철자는 등록되지 않은 키다
 */
SW_TEST_CASE( CommandLineTest, MultiWordArgumentAcceptsOnlyHyphenatedSpelling )
{
    sw::CommandLine commandManager;
    commandManager.initialize();

    utf8* argv[] = {
        const_cast<utf8*>( "TestApp.exe" ),
        const_cast<utf8*>( "--layertestflag" ),
        const_cast<utf8*>( "--layertestcheck" ),
        const_cast<utf8*>( "--layertestdir=out" ),
        const_cast<utf8*>( "-IP=127.0.0.1" ),
        const_cast<utf8*>( "-PORT=7777" ),
    };
    commandManager.parse( 6, argv, sw::test::TestRunner::makeScratchPath( "base" ) );
    SW_EXPECT_EQUAL( size_t( 5 ), commandManager.getParseErrors().size() );

    SW_EXPECT_FALSE( commandManager.isArgumentProvided( kLayerFlag ) );
    SW_EXPECT_FALSE( commandManager.isArgumentProvided( kLayerCheck ) );
    SW_EXPECT_FALSE( commandManager.isArgumentProvided( kLayerPath ) );
    SW_EXPECT_FALSE( commandManager.isArgumentProvided( "IP" ) );
    SW_EXPECT_FALSE( commandManager.isArgumentProvided( "PORT" ) );

    utf8* hyphenArgv[] = {
        const_cast<utf8*>( "TestApp.exe" ),
        const_cast<utf8*>( "--layer-test-flag" ),
        const_cast<utf8*>( "--layer-test-dir=out" ),
        const_cast<utf8*>( "--layer-test-check" ),
    };
    commandManager.parse( 4, hyphenArgv, sw::test::TestRunner::makeScratchPath( "base" ) );

    bool bFlag{ false };
    SW_EXPECT_TRUE( commandManager.tryGetArgument( kLayerFlag, bFlag ) );
    SW_EXPECT_TRUE( bFlag );
    sw::string cookedDir;
    SW_EXPECT_TRUE( commandManager.tryGetArgument( kLayerPath, cookedDir ) );
    // 디스크 경로 인자는 받을 때 기준 폴더 아래 절대 경로로 푼다.
    const sw::optional<sw::AbsolutePath> expectedCookedDir = sw::AbsolutePath::tryResolve( "out", sw::test::TestRunner::makeScratchPath( "base" ) );
    SW_REQUIRE_TRUE( expectedCookedDir.has_value() );
    SW_EXPECT_EQUAL( expectedCookedDir->str(), cookedDir );
    SW_EXPECT_TRUE( commandManager.isArgumentProvided( kLayerCheck ) );
}

/**
 * @brief 문자열 키와 UTF-16 파싱
 */
SW_TEST_CASE( CommandLineTest, StringKeyAndUTF16Parse )
{
    sw::CommandLine commandManager;
    commandManager.initialize();

    utf16* wargv[] = {
        const_cast<utf16*>( L"TestApp.exe" ),
        const_cast<utf16*>( L"W=2560" ),
    };
    sw::CommandLineTestAccess::parse( commandManager, 2, wargv, sw::test::TestRunner::makeScratchPath( "base" ) );

    int32 width{ 0 };
    bool  bHasWidth = commandManager.tryGetArgument( sw::string_view( "W" ), width );
    SW_EXPECT_TRUE( bHasWidth );
    SW_EXPECT_EQUAL( 2560, width );
}

/**
 * @brief RHI 백엔드 CLI 플래그는 백엔드마다 철자 하나다(`dx11` · `dx12` · `vk` · `gl`) — 옛 철자(`vulkan`)는 아무것도 켜지 않는다
 */
SW_TEST_CASE( CommandLineTest, RHIBackendCommandLineFlags )
{
    {
        sw::CommandLine commandManager;
        commandManager.initialize();
        utf8* argv[] = {
            const_cast<utf8*>( "TestApp.exe" ),
            const_cast<utf8*>( "vk" ),
        };
        commandManager.parse( 2, argv, sw::test::TestRunner::makeScratchPath( "base" ) );

        bool bVk{ false };
        SW_EXPECT_TRUE( commandManager.tryGetArgument( sw::CommandLineArgument::VULKAN, bVk ) );
        SW_EXPECT_TRUE( bVk );
    }

    {
        sw::CommandLine commandManager;
        commandManager.initialize();
        utf8* argv[] = {
            const_cast<utf8*>( "TestApp.exe" ),
            const_cast<utf8*>( "vulkan" ),
        };
        commandManager.parse( 2, argv, sw::test::TestRunner::makeScratchPath( "base" ) );
        SW_EXPECT_EQUAL( size_t( 1 ), commandManager.getParseErrors().size() );

        bool       bVk{ false };
        const bool bProvided = commandManager.tryGetArgument( sw::CommandLineArgument::VULKAN, bVk );
        SW_EXPECT_FALSE_MSG( bProvided && bVk, "the old spelling 'vulkan' still selects Vulkan" );
    }

    {
        sw::CommandLine commandManager;
        commandManager.initialize();
        utf8* argv[] = {
            const_cast<utf8*>( "TestApp.exe" ),
            const_cast<utf8*>( "dx11" ),
        };
        commandManager.parse( 2, argv, sw::test::TestRunner::makeScratchPath( "base" ) );

        bool bDx11{ false };
        SW_EXPECT_TRUE( commandManager.tryGetArgument( sw::CommandLineArgument::DIRECTX_11, bDx11 ) );
        SW_EXPECT_TRUE( bDx11 );
    }

    {
        sw::CommandLine commandManager;
        commandManager.initialize();
        utf8* argv[] = {
            const_cast<utf8*>( "TestApp.exe" ),
            const_cast<utf8*>( "gl" ),
        };
        commandManager.parse( 2, argv, sw::test::TestRunner::makeScratchPath( "base" ) );

        bool bGl{ false };
        SW_EXPECT_TRUE( commandManager.tryGetArgument( sw::CommandLineArgument::OPENGL, bGl ) );
        SW_EXPECT_TRUE( bGl );
    }
}

/**
 * @brief 커스텀 인자 등록 및 복합 파싱 검증
 */
SW_TEST_CASE( CommandLineTest, ComplexPrefixAndCustomArguments )
{
    sw::CommandLine commandManager;
    commandManager.initialize();

    // 커스텀 인자 등록
    commandManager.addArgument<sw::string>( { "custom_level", "CL" }, sw::string( "DefaultLevel" ) );
    commandManager.addArgument<bool>( { "enable_profiler" }, false );

    utf8* argv[] = {
        const_cast<utf8*>( "App.exe" ),
        const_cast<utf8*>( "H=1080" ),
        const_cast<utf8*>( "custom_level=DesertStage" ),
        const_cast<utf8*>( "enable_profiler" ),
    };
    commandManager.parse( 4, argv, sw::test::TestRunner::makeScratchPath( "base" ) );

    int32 height{ 0 };
    SW_EXPECT_TRUE( commandManager.tryGetArgument( sw::CommandLineArgument::HEIGHT, height ) );
    SW_EXPECT_EQUAL( 1080, height );

    sw::string customLevel;
    SW_EXPECT_TRUE( commandManager.tryGetArgument( sw::string_view( "custom_level" ), customLevel ) );
    SW_EXPECT_EQUAL( sw::string( "DesertStage" ), customLevel );

    bool bEnableProfiler{ false };
    SW_EXPECT_TRUE( commandManager.tryGetArgument( sw::string_view( "enable_profiler" ), bEnableProfiler ) );
    SW_EXPECT_TRUE( bEnableProfiler );
}

/**
 * @brief 주지 않은 단독 플래그를 "주었다" 로 읽지 않는다
 * @details 주지 않은 인자에도 true 를 돌려주면(옛 "기본값으로 true" 칸) 반환값만으로는 어느 백엔드를 고르라는 것인지 알 수 없다 — 그 칸은 지웠다.
 */
SW_TEST_CASE( CommandLineTest, UnprovidedFlagIsNotReadable )
{
    sw::CommandLine commandManager;
    commandManager.initialize();

    utf8* argv[] = {
        const_cast<utf8*>( "App.exe" ),
        const_cast<utf8*>( "dx12" ),
    };
    commandManager.parse( 2, argv, sw::test::TestRunner::makeScratchPath( "base" ) );

    bool bFlag{ true };
    SW_EXPECT_FALSE( commandManager.tryGetArgument( sw::CommandLineArgument::DIRECTX_11, bFlag ) );
    SW_EXPECT_FALSE( commandManager.tryGetArgument( sw::CommandLineArgument::VULKAN, bFlag ) );
    SW_EXPECT_FALSE( commandManager.tryGetArgument( sw::CommandLineArgument::OPENGL, bFlag ) );
    SW_EXPECT_FALSE( commandManager.tryGetArgument( kLayerFlag, bFlag ) );
    SW_EXPECT_FALSE( commandManager.tryGetArgument( sw::CommandLineArgument::VSYNC, bFlag ) );

    // 준 것만 읽힌다.
    bool bDx12{ false };
    SW_EXPECT_TRUE( commandManager.tryGetArgument( sw::CommandLineArgument::DIRECTX_12, bDx12 ) );
    SW_EXPECT_TRUE( bDx12 );

    // 단독 플래그에 한해 두 질문의 답이 같다.
    SW_EXPECT_TRUE( commandManager.isArgumentProvided( sw::CommandLineArgument::DIRECTX_12 ) );
    SW_EXPECT_FALSE( commandManager.isArgumentProvided( sw::CommandLineArgument::DIRECTX_11 ) );
}

/** @brief `isFlagGiven` 은 켜서 적은 bool 인자만 참이다 — 적지 않았거나 `=false` 로 적었거나 bool 인자가 아니면 거짓. */
SW_TEST_CASE( CommandLineTest, IsFlagGivenNeedsAnEnabledBooleanArgument )
{
    sw::CommandLine commandManager;
    commandManager.initialize();

    utf8* argv[] = {
        const_cast<utf8*>( "App.exe" ),
        const_cast<utf8*>( "-dx12" ),
        const_cast<utf8*>( "-vsync=false" ),
        const_cast<utf8*>( "-W=640" ),
    };
    commandManager.parse( 4, argv, sw::test::TestRunner::makeScratchPath( "base" ) );
    SW_REQUIRE_TRUE( commandManager.getParseErrors().empty() );

    SW_EXPECT_TRUE( commandManager.isFlagGiven( sw::CommandLineArgument::DIRECTX_12 ) );
    SW_EXPECT_TRUE( commandManager.isFlagGiven( "dx12" ) );
    SW_EXPECT_FALSE( commandManager.isFlagGiven( sw::CommandLineArgument::DIRECTX_11 ) );
    SW_EXPECT_FALSE( commandManager.isFlagGiven( sw::CommandLineArgument::VSYNC ) );
    SW_EXPECT_FALSE( commandManager.isFlagGiven( sw::CommandLineArgument::WIDTH ) );
}

/**
 * @brief "실제로 적혔는가" 와 "값을 읽을 수 있는가" 는 다르다
 * @details 명령줄 표에는 기본값이 없다(기본값은 설정이 가진다, 셋째 칸은 형식 견본) — 안 적은 인자는 읽기가 false 이고 값을 건드리지 않는다.
 *          "설정 파일 기본값보다 커맨드라인이 우선" 은 `isArgumentProvided` 로 판단한다. 다르게 판단하면 설정 파일의 기본 백엔드가
 *          `-gv_rhiBackend` 를 조용히 덮어, 네 백엔드를 검증했다고 믿은 것이 전부 한 백엔드가 된다.
 */
SW_TEST_CASE( CommandLineTest, ProvidedIsNotTheSameAsReadable )
{
    sw::CommandLine commandManager;
    commandManager.initialize();
    commandManager.addArgument<int32>( { "given_value" }, 7 );
    commandManager.addArgument<int32>( { "omitted_value" }, 7 );

    utf8* argv[] = {
        const_cast<utf8*>( "App.exe" ),
        const_cast<utf8*>( "given_value=3" ),
    };
    commandManager.parse( 2, argv, sw::test::TestRunner::makeScratchPath( "base" ) );

    // 적은 것만 읽히고, 안 적은 것은 값을 건드리지 않는다.
    int32 given{ 0 };
    int32 omitted{ -1 };
    SW_EXPECT_TRUE( commandManager.tryGetArgument( sw::string_view( "given_value" ), given ) );
    SW_EXPECT_FALSE( commandManager.tryGetArgument( sw::string_view( "omitted_value" ), omitted ) );
    SW_EXPECT_EQUAL( 3, given );
    SW_EXPECT_EQUAL( -1, omitted );

    SW_EXPECT_TRUE_MSG( commandManager.isArgumentProvided( "given_value" ), "적은 인자를 안 적었다고 한다" );
    SW_EXPECT_TRUE_MSG( commandManager.isArgumentProvided( "omitted_value" ) == false,
                        "안 적은 인자를 적었다고 한다 — 설정 기본값이 커맨드라인을 덮는 판단이 여기서 갈린다" );
    SW_EXPECT_TRUE_MSG( commandManager.isArgumentProvided( "no_such_argument" ) == false, "없는 인자를 적었다고 한다" );
}

/**
 * @brief 열거형 조회와 문자열 조회가 같은 인자를 가리킨다
 * @details 열거형 조회는 이름을 만들지 않고 `_listArgument` 를 열거값으로 바로 인덱싱한다.
 *          그 근거는 ArgumentList.xxx 한 줄이 열거 멤버와 원소를 같은 순서로 만든다는 것뿐이므로,
 *          두 경로가 같은 답을 내는지 여기서 못박는다. `Count` 는 어느 인자도 아니다.
 */
SW_TEST_CASE( CommandLineTest, EnumLookupMatchesStringLookup )
{
    sw::CommandLine commandManager;
    commandManager.initialize();

    utf8* argv[] = {
        const_cast<utf8*>( "App.exe" ),
        const_cast<utf8*>( "-H=1440" ),
        const_cast<utf8*>( "-lang=ko" ),
    };
    commandManager.parse( 3, argv, sw::test::TestRunner::makeScratchPath( "base" ) );

    int32 heightByEnum{ 0 };
    int32 heightByName{ 0 };
    SW_EXPECT_TRUE( commandManager.tryGetArgument( sw::CommandLineArgument::HEIGHT, heightByEnum ) );
    SW_EXPECT_TRUE( commandManager.tryGetArgument( sw::string_view( "H" ), heightByName ) );
    SW_EXPECT_EQUAL( 1440, heightByEnum );
    SW_EXPECT_EQUAL( heightByName, heightByEnum );

    sw::string langByEnum;
    sw::string langByName;
    SW_EXPECT_TRUE( commandManager.tryGetArgument( sw::CommandLineArgument::LANGUAGE, langByEnum ) );
    SW_EXPECT_TRUE( commandManager.tryGetArgument( sw::string_view( "lang" ), langByName ) );
    SW_EXPECT_EQUAL( sw::string( "ko" ), langByEnum );
    SW_EXPECT_EQUAL( langByName, langByEnum );

    SW_EXPECT_TRUE( commandManager.isArgumentProvided( sw::CommandLineArgument::HEIGHT ) );
    SW_EXPECT_TRUE( commandManager.isArgumentProvided( sw::CommandLineArgument::WIDTH ) == false );

    // Count 는 인자가 아니다 — 인덱싱이 범위를 넘지 않고 false 로 돌아와야 한다.
    int32 none{ -1 };
    SW_EXPECT_FALSE( commandManager.tryGetArgument( sw::CommandLineArgument::Count, none ) );
    SW_EXPECT_TRUE( commandManager.isArgumentProvided( sw::CommandLineArgument::Count ) == false );
}

/**
 * @brief 값을 빠뜨린 비-bool 인자는 조용히 무시되지 않는다
 * @details 값 없이 적을 수 있는 것은 bool 뿐이고(`ArgumentRecord::isFlagArgument`), 나머지는 경고를 남기고 무시되므로
 *          적지 않은 것으로 남는다. "값 없이 적어도 되는가" 를 타입과 따로 정하면 값을 빠뜨린 `-gv_benchMeshes` 가
 *          int32 자리에 bool `true` 를 밀어 넣어 경고 한 줄 없이 스위치가 아무 일도 안 한다.
 */
SW_TEST_CASE( CommandLineTest, ValuelessNonBooleanArgumentKeepsItsType )
{
    sw::CommandLine commandManager;
    commandManager.initialize();
    commandManager.addArgument<int32>( { "gv_benchMeshes" }, 200 );
    commandManager.addArgument<sw::string>( { "gv_startupScene" }, sw::string( "default" ) );
    commandManager.addArgument<float32>( { "gv_lightRadius" }, 4.5f );

    utf8* argv[] = {
        const_cast<utf8*>( "App.exe" ),
        const_cast<utf8*>( "-gv_benchMeshes" ),  // 값을 빠뜨린다
        const_cast<utf8*>( "-gv_startupScene" ), //
        const_cast<utf8*>( "-gv_lightRadius" ),  //
    };
    commandManager.parse( 4, argv, sw::test::TestRunner::makeScratchPath( "base" ) );
    SW_EXPECT_EQUAL( size_t( 3 ), commandManager.getParseErrors().size() ); // 값 없는 비-bool 인자는 거절 이유를 남기고 무시한다

    // 값이 없었으므로 적히지 않은 것으로 남는다 — 표에는 기본값이 없고(기본값은 설정이 가진다, 셋째 칸은 형식 견본) 읽기는 false 이며 값을 건드리지 않는다.
    int32 meshCount{ -1 };
    SW_EXPECT_FALSE( commandManager.tryGetArgument( sw::string_view( "gv_benchMeshes" ), meshCount ) );
    SW_EXPECT_EQUAL( -1, meshCount );

    sw::string sceneName{ "untouched" };
    SW_EXPECT_FALSE( commandManager.tryGetArgument( sw::string_view( "gv_startupScene" ), sceneName ) );
    SW_EXPECT_EQUAL( sw::string( "untouched" ), sceneName );

    float32 radius{ -1.0f };
    SW_EXPECT_FALSE( commandManager.tryGetArgument( sw::string_view( "gv_lightRadius" ), radius ) );
    SW_EXPECT_TRUE( radius < 0.0f );

    SW_EXPECT_TRUE_MSG( commandManager.isArgumentProvided( "gv_benchMeshes" ) == false,
                        "값 없이 적은 int 인자를 '주었다' 로 셌습니다" );

    // 값을 제대로 준 같은 인자는 당연히 읽힌다 — 위가 "그냥 다 무시" 가 아님을 못박는다.
    sw::CommandLine withValue;
    withValue.initialize();
    withValue.addArgument<int32>( { "gv_benchMeshes" }, 200 );
    utf8* argvWithValue[] = {
        const_cast<utf8*>( "App.exe" ),
        const_cast<utf8*>( "-gv_benchMeshes=512" ),
    };
    withValue.parse( 2, argvWithValue, sw::test::TestRunner::makeScratchPath( "base" ) );

    int32 givenCount{ 0 };
    SW_EXPECT_TRUE( withValue.tryGetArgument( sw::string_view( "gv_benchMeshes" ), givenCount ) );
    SW_EXPECT_EQUAL( 512, givenCount );
    SW_EXPECT_TRUE( withValue.isArgumentProvided( "gv_benchMeshes" ) );
}

/**
 * @brief bool 인자는 값이 있어도 없어도 읽힌다
 * @details 위 검사가 "값 없는 인자를 전부 막는다" 로 과하게 굳는 것을 막는다 — 단독 플래그는
 *          엔진 전체가 쓰는 형식이다(`-dx12`, 층 인자 `-layer-test-flag`).
 */
SW_TEST_CASE( CommandLineTest, BooleanArgumentAcceptsBothForms )
{
    sw::CommandLine commandManager;
    commandManager.initialize();

    utf8* argv[] = {
        const_cast<utf8*>( "App.exe" ),
        const_cast<utf8*>( "-layer-test-flag" ), // 단독 플래그
        const_cast<utf8*>( "-vsync=0" ),         // 명시적 false
    };
    commandManager.parse( 3, argv, sw::test::TestRunner::makeScratchPath( "base" ) );

    bool bLayerFlag{ false };
    SW_EXPECT_TRUE( commandManager.tryGetArgument( kLayerFlag, bLayerFlag ) );
    SW_EXPECT_TRUE( bLayerFlag );

    bool bVsync{ true };
    SW_EXPECT_TRUE( commandManager.tryGetArgument( sw::CommandLineArgument::VSYNC, bVsync ) );
    SW_EXPECT_FALSE( bVsync );
    SW_EXPECT_TRUE_MSG( commandManager.isArgumentProvided( sw::CommandLineArgument::VSYNC ),
                        "`-vsync=0` 은 '적지 않은 것' 이 아니라 'false 로 적은 것' 이다" );
}

/**
 * @brief initialize 는 앞서 넣은 인자에 밀려나지 않는다
 * @details 열거형 조회는 `_listArgument` 를 열거값으로 바로 인덱싱한다. 그 앞에 커스텀 인자가
 *          하나라도 들어가 있으면 표 전체가 한 칸씩 밀려 `tryGetArgument(WIDTH)` 가 **그 커스텀 인자를
 *          읽는다.** 줄마다 걸린 assert 는 Debug 에서만 산다 — Shipping 에서는 아무 말 없이 다른 인자의
 *          값이 나온다. 그래서 initialize 가 표를 먼저 비운다.
 *
 *          비우기를 빼면 이 검사는 Debug 에서 assert 로 멈추고 Shipping 에서 아래 단언이 진다.
 */
SW_TEST_CASE( CommandLineTest, InitializeIsNotShiftedByEarlierArguments )
{
    sw::CommandLine commandManager;
    commandManager.addArgument<int32>( { "early_custom" }, 99 );
    commandManager.initialize();

    // 비우지 않았다면 0 번 자리가 early_custom 이고 표 전체가 한 칸씩 밀려, 열거값 인덱싱이 다른 인자를 읽는다.
    int32 width{ -1 };
    SW_EXPECT_TRUE_MSG( commandManager.tryGetArgument( sw::CommandLineArgument::WIDTH, width ) == false,
                        "적지 않은 WIDTH 가 읽힙니다 — 열거값 인덱싱이 다른 인자를 가리킵니다" );
    SW_EXPECT_EQUAL( -1, width );

    // 비우기의 대가: 먼저 넣은 커스텀 인자는 함께 사라진다. 문서가 약속한 그대로인지 못박는다.
    int32 custom{ -1 };
    SW_EXPECT_FALSE( commandManager.tryGetArgument( sw::string_view( "early_custom" ), custom ) );

    // 표가 제자리이므로 평소의 파싱이 그대로 된다.
    utf8* argv[] = {
        const_cast<utf8*>( "App.exe" ),
        const_cast<utf8*>( "-W=1920" ),
        const_cast<utf8*>( "-dx12" ),
    };
    commandManager.parse( 3, argv, sw::test::TestRunner::makeScratchPath( "base" ) );

    SW_EXPECT_TRUE( commandManager.tryGetArgument( sw::CommandLineArgument::WIDTH, width ) );
    SW_EXPECT_EQUAL( 1920, width );

    bool bDx12{ false };
    SW_EXPECT_TRUE( commandManager.tryGetArgument( sw::CommandLineArgument::DIRECTX_12, bDx12 ) );
    SW_EXPECT_TRUE( bDx12 );
}

/**
 * @brief 엔진 전 플래그 읽기(`isFlagGivenBeforeParse`, 교착 탐지 `-deadlock-detection` 이 쓴다)는 명령줄 표가 서기 전에 읽는다 — 값 없이 적으면 켬, `=0` 이면 끔, 없으면 끔이다.
 * @details 코어 범위의 첫 서브시스템(`DiagnosticsSubsystem`)이 잠금 추적을 켜는지 이 판정으로 정한다. 하이픈 수는 `parse` 와 같이 가리지 않는다.
 */
SW_TEST_CASE( CommandLineTest, FlagIsReadBeforeParse )
{
    utf8* argvOn[] = { const_cast<utf8*>( "TestApp.exe" ), const_cast<utf8*>( "-W=800" ), const_cast<utf8*>( "-layer-test-flag" ) };
    SW_EXPECT_TRUE( sw::CommandLine::isFlagGivenBeforeParse( 3, argvOn, kLayerFlag ) );

    utf8* argvDash[] = { const_cast<utf8*>( "TestApp.exe" ), const_cast<utf8*>( "--layer-test-flag=true" ) };
    SW_EXPECT_TRUE( sw::CommandLine::isFlagGivenBeforeParse( 2, argvDash, kLayerFlag ) );

    utf8* argvOff[] = { const_cast<utf8*>( "TestApp.exe" ), const_cast<utf8*>( "-layer-test-flag=0" ) };
    SW_EXPECT_FALSE( sw::CommandLine::isFlagGivenBeforeParse( 2, argvOff, kLayerFlag ) );

    utf8* argvNone[] = { const_cast<utf8*>( "TestApp.exe" ), const_cast<utf8*>( "-layer-test-check" ) };
    SW_EXPECT_FALSE( sw::CommandLine::isFlagGivenBeforeParse( 2, argvNone, kLayerFlag ) );
}

/** @brief 엔진 전 값 읽기(`findValueBeforeParse`)는 플래그 읽기와 같은 찾기를 쓴다 — 철자 · 하이픈 · `=값`, 값 없이 적으면 빈 글. */
SW_TEST_CASE( CommandLineTest, ValueIsReadBeforeParse )
{
    utf8*                          argvValue[] = { const_cast<utf8*>( "TestApp.exe" ), const_cast<utf8*>( "-W=800" ), const_cast<utf8*>( " --layer-test-run=a/b.xml " ) };
    const sw::optional<sw::string> given       = sw::CommandLine::findValueBeforeParse( 3, argvValue, kLayerRun );
    SW_EXPECT_TRUE( given.has_value() );
    SW_EXPECT_TRUE( *given == "a/b.xml" );

    utf8*                          argvBare[] = { const_cast<utf8*>( "TestApp.exe" ), const_cast<utf8*>( "-layer-test-run" ) };
    const sw::optional<sw::string> bare       = sw::CommandLine::findValueBeforeParse( 2, argvBare, kLayerRun );
    SW_EXPECT_TRUE( bare.has_value() );
    SW_EXPECT_TRUE( bare->empty() );

    utf8* argvNone[] = { const_cast<utf8*>( "TestApp.exe" ), const_cast<utf8*>( "-layer-test-run-report=x" ) };
    SW_EXPECT_FALSE( sw::CommandLine::findValueBeforeParse( 2, argvNone, kLayerRun ).has_value() );
}

/**
 * @brief 인자 한 줄의 이름은 앞뒤 공백 · `=` 뒤 · 앞의 `-` 를 뗀 것이다 — `parse` 와 원본 인자를 거르는 쪽(자식 인자 · 재현 명령)이 같은 규칙을 쓴다.
 */
SW_TEST_CASE( CommandLineTest, ArgumentNameDropsHyphensAndValue )
{
    SW_EXPECT_TRUE( sw::CommandLine::getArgumentName( "-scenario=a/b.xml" ) == "scenario" );
    SW_EXPECT_TRUE( sw::CommandLine::getArgumentName( "--dx12" ) == "dx12" );
    SW_EXPECT_TRUE( sw::CommandLine::getArgumentName( "gv_x=1=2" ) == "gv_x" );
    SW_EXPECT_TRUE( sw::CommandLine::getArgumentName( " -W = 800 " ) == "W" );
    SW_EXPECT_TRUE( sw::CommandLine::getArgumentName( "" ).empty() );
}

/**
 * @brief 자동화 단계의 `<Launch>` 변수는 그 단계 동안 명령줄로 준 것과 같다 — 재시작의 사용자 설정 적용이 덮지 않는다. 다음 단계의 목록이 바꾼다.
 */
SW_TEST_CASE( CommandLineTest, StageGlobalVariablesCountAsProvided )
{
    sw::CommandLine commandManager;
    commandManager.initialize();
    SW_EXPECT_FALSE( commandManager.isGlobalVariableProvided( "gv_displayOutput" ) );

    commandManager.setStageGlobalVariables( { "gv_displayOutput" } );
    SW_EXPECT_TRUE( commandManager.isGlobalVariableProvided( "gv_displayOutput" ) );

    commandManager.setStageGlobalVariables( {} );
    SW_EXPECT_FALSE( commandManager.isGlobalVariableProvided( "gv_displayOutput" ) );
}

/**
 * @brief `initialize` 를 다시 부르면 앞 `parse` 의 보류 `gv_` 값과 단계 변수도 비운다 - 몇 번을 불러도 같은 표다.
 */
SW_TEST_CASE( CommandLineTest, InitializeClearsPendingAndStageGlobals )
{
    sw::CommandLine commandManager;
    commandManager.initialize();
    utf8* argv[] = {
        const_cast<utf8*>( "Tool.exe" ),
        const_cast<utf8*>( "-gv_notDeclaredYet=3" ),
    };
    commandManager.parse( 2, argv, sw::test::TestRunner::makeScratchPath( "base" ) );
    commandManager.setStageGlobalVariables( { "gv_displayOutput" } );
    sw::string pendingValue;
    SW_REQUIRE_TRUE( commandManager.tryGetPendingGlobalValue( "gv_notDeclaredYet", pendingValue ) );

    commandManager.initialize();
    SW_EXPECT_FALSE( commandManager.tryGetPendingGlobalValue( "gv_notDeclaredYet", pendingValue ) );
    SW_EXPECT_FALSE( commandManager.isGlobalVariableProvided( "gv_displayOutput" ) );
    SW_EXPECT_TRUE( commandManager.collectPendingGlobalNames().empty() );
}

/**
 * @brief 목록 인자는 되풀이한 값을 적은 순서대로 모은다 — 글 목록과 디스크 경로 목록(받을 때 절대화).
 */
SW_TEST_CASE( CommandLineTest, ListArgumentCollectsRepeatedValues )
{
    sw::CommandLine commandManager;
    commandManager.addArgument( { "define" }, sw::vector<sw::string>{} );
    commandManager.addArgument( { "input" }, sw::vector<sw::CommandLineDiskPath>{} );
    commandManager.addArgument( { "module" }, sw::string{} );

    utf8* argv[] = {
        const_cast<utf8*>( "Tool.exe" ),
        const_cast<utf8*>( "--define=A=1" ),
        const_cast<utf8*>( "--input=a.h" ),
        const_cast<utf8*>( "--define=B" ),
        const_cast<utf8*>( "--input=sub/b.h" ),
        const_cast<utf8*>( "--module=First" ),
        const_cast<utf8*>( "--module=Second" ),
    };
    commandManager.parse( 7, argv, sw::test::TestRunner::makeScratchPath( "base" ) );
    SW_REQUIRE_TRUE( commandManager.getParseErrors().empty() );

    sw::vector<sw::string> listDefine;
    SW_REQUIRE_TRUE( commandManager.tryGetArgument( "define", listDefine ) );
    SW_REQUIRE_TRUE( listDefine.size() == 2 );
    SW_EXPECT_TRUE( listDefine[0] == "A=1" );
    SW_EXPECT_TRUE( listDefine[1] == "B" );

    sw::vector<sw::AbsolutePath> listInput;
    SW_REQUIRE_TRUE( commandManager.tryGetArgument( "input", listInput ) );
    SW_REQUIRE_TRUE( listInput.size() == 2 );
    const sw::optional<sw::AbsolutePath> expectedSecond = sw::AbsolutePath::tryResolve( "sub/b.h", sw::test::TestRunner::makeScratchPath( "base" ) );
    SW_REQUIRE_TRUE( expectedSecond.has_value() );
    SW_EXPECT_EQUAL( expectedSecond->str(), listInput[1].str() );

    // 목록이 아닌 인자는 마지막 값이 남고, 목록을 낱값으로 꺼내지 못한다.
    sw::string moduleName;
    SW_EXPECT_TRUE( commandManager.tryGetArgument( "module", moduleName ) );
    SW_EXPECT_TRUE( moduleName == "Second" );
    sw::string single;
    SW_EXPECT_FALSE( commandManager.tryGetArgument( "define", single ) );
}

/**
 * @brief `JoinedOrSeparate` 인자는 `=` 없이 적으면 다음 인자를 값으로 가져간다(하이픈으로 시작해도). bool 인자와 `Joined` 인자는 가져가지 않는다.
 */
SW_TEST_CASE( CommandLineTest, SeparateValueTakesNextArgument )
{
    sw::CommandLine commandManager;
    commandManager.addArgument( { "target-arg" }, sw::vector<sw::string>{}, sw::CommandLineValueForm::JoinedOrSeparate );
    commandManager.addArgument( { "module" }, sw::string{}, sw::CommandLineValueForm::JoinedOrSeparate );
    commandManager.addArgument( { "module-local" }, false, sw::CommandLineValueForm::JoinedOrSeparate );
    commandManager.addArgument( { "joined" }, sw::string{} );

    utf8* argv[] = {
        const_cast<utf8*>( "Tool.exe" ),
        const_cast<utf8*>( "--target-arg" ),
        const_cast<utf8*>( "-DSW_TAG=\"Tool\"" ),
        const_cast<utf8*>( "--module-local" ),
        const_cast<utf8*>( "--module" ),
        const_cast<utf8*>( "Game" ),
        const_cast<utf8*>( "--target-arg=--target=x86_64" ),
    };
    commandManager.parse( 7, argv, sw::test::TestRunner::makeScratchPath( "base" ) );
    SW_REQUIRE_TRUE( commandManager.getParseErrors().empty() );

    sw::vector<sw::string> listTargetArgument;
    SW_REQUIRE_TRUE( commandManager.tryGetArgument( "target-arg", listTargetArgument ) );
    SW_REQUIRE_TRUE( listTargetArgument.size() == 2 );
    SW_EXPECT_TRUE( listTargetArgument[0] == "-DSW_TAG=\"Tool\"" );
    SW_EXPECT_TRUE( listTargetArgument[1] == "--target=x86_64" );
    sw::string moduleName;
    SW_EXPECT_TRUE( commandManager.tryGetArgument( "module", moduleName ) );
    SW_EXPECT_TRUE( moduleName == "Game" );
    SW_EXPECT_TRUE( commandManager.isArgumentProvided( "module-local" ) );

    // `Joined` 는 다음 인자를 가져가지 않는다(값 빠짐 오류 + 다음 글은 모르는 인자). 끝의 `JoinedOrSeparate` 키는 값이 없다.
    sw::CommandLine strict;
    strict.addArgument( { "joined" }, sw::string{} );
    strict.addArgument( { "module" }, sw::string{}, sw::CommandLineValueForm::JoinedOrSeparate );
    utf8* strictArgv[] = {
        const_cast<utf8*>( "Tool.exe" ),
        const_cast<utf8*>( "--joined" ),
        const_cast<utf8*>( "value" ),
        const_cast<utf8*>( "--module" ),
    };
    strict.parse( 4, strictArgv, sw::test::TestRunner::makeScratchPath( "base" ) );
    SW_EXPECT_EQUAL( size_t( 3 ), strict.getParseErrors().size() );
    SW_EXPECT_FALSE( strict.isArgumentProvided( "joined" ) );
    SW_EXPECT_FALSE( strict.isArgumentProvided( "module" ) );
}

/**
 * @brief `@파일` 은 응답 파일이다 — 줄 하나가 인자 하나(공백 · 따옴표는 그대로), 빈 줄과 줄 끝 `\r` 은 버리고, 줄 전체를 감싼 따옴표만 뗀다.
 *        파일 끝의 키는 명령줄의 다음 인자를 값으로 가져가고, 원본 인자에는 `@파일` 대신 그 안의 줄이 남는다(자식 프로세스에 넘길 인자를 거르는 쪽이 놓치지 않는다).
 */
SW_TEST_CASE( CommandLineTest, ResponseFileExpandsOneArgumentPerLine )
{
    // 읽는 함수는 파일 대신 글을 준다 — 이름이 `args.rsp` 인 것만 있다. 상대 경로 `@args.rsp` 는 기준 폴더 아래로 풀린다.
    const auto readResponseFile = []( const sw::AbsolutePath& filePath, sw::string& outText ) -> bool
    {
        if ( sw::StringUtil::endsWith( filePath.str(), "/args.rsp" ) == false )
            return false;
        outText = "--include\r\n"
                  "C:/Program Files/LLVM/include\r\n"
                  "\r\n"
                  "--target-arg\n"
                  "-DSW_TAG=\"Tool\"\n"
                  "--target-arg\n"
                  "\"-DQUOTED=\\\"a b\\\"\"\n"
                  "--module";
        return true;
    };

    sw::CommandLine commandManager;
    commandManager.setResponseFileReader( readResponseFile );
    commandManager.addArgument( { "include" }, sw::vector<sw::string>{}, sw::CommandLineValueForm::JoinedOrSeparate );
    commandManager.addArgument( { "target-arg" }, sw::vector<sw::string>{}, sw::CommandLineValueForm::JoinedOrSeparate );
    commandManager.addArgument( { "module" }, sw::string{}, sw::CommandLineValueForm::JoinedOrSeparate );

    const sw::string responseArgument{ "@args.rsp" };
    utf8*            argv[] = {
        const_cast<utf8*>( "Tool.exe" ),
        const_cast<utf8*>( responseArgument.c_str() ),
        const_cast<utf8*>( "Game" ),
    };
    commandManager.parse( 3, argv, sw::test::TestRunner::makeScratchPath( "base" ) );
    SW_REQUIRE_TRUE( commandManager.getParseErrors().empty() );

    sw::vector<sw::string> listInclude;
    SW_REQUIRE_TRUE( commandManager.tryGetArgument( "include", listInclude ) );
    SW_REQUIRE_TRUE( listInclude.size() == 1 );
    SW_EXPECT_TRUE( listInclude[0] == "C:/Program Files/LLVM/include" );
    sw::vector<sw::string> listTargetArgument;
    SW_REQUIRE_TRUE( commandManager.tryGetArgument( "target-arg", listTargetArgument ) );
    SW_REQUIRE_TRUE( listTargetArgument.size() == 2 );
    SW_EXPECT_TRUE( listTargetArgument[0] == "-DSW_TAG=\"Tool\"" );
    SW_EXPECT_TRUE( listTargetArgument[1] == "-DQUOTED=\"a b\"" );
    sw::string moduleName;
    SW_EXPECT_TRUE( commandManager.tryGetArgument( "module", moduleName ) );
    SW_EXPECT_TRUE( moduleName == "Game" );
    // 원본 인자는 파일 안의 줄 7 개와 `Game` 이다.
    SW_REQUIRE_TRUE( commandManager.getOriginalArguments().size() == 8 );
    SW_EXPECT_TRUE( commandManager.getOriginalArguments().front() == "--include" );
    SW_EXPECT_TRUE( commandManager.getOriginalArguments().back() == "Game" );

    // 읽는 함수가 없거나 못 읽은 응답 파일은 오류다.
    sw::CommandLine withoutReader;
    utf8*           missingArgv[] = { const_cast<utf8*>( "Tool.exe" ), const_cast<utf8*>( "@args.rsp" ) };
    withoutReader.parse( 2, missingArgv, sw::test::TestRunner::makeScratchPath( "base" ) );
    SW_EXPECT_EQUAL( size_t( 1 ), withoutReader.getParseErrors().size() );
    sw::CommandLine unreadable;
    unreadable.setResponseFileReader( readResponseFile );
    utf8* unreadableArgv[] = { const_cast<utf8*>( "Tool.exe" ), const_cast<utf8*>( "@other.rsp" ) };
    unreadable.parse( 2, unreadableArgv, sw::test::TestRunner::makeScratchPath( "base" ) );
    SW_EXPECT_EQUAL( size_t( 1 ), unreadable.getParseErrors().size() );
}

/**
 * @brief 층이 올린 인자는 철자로 등록되어 핸들(`CommandLineOption`)로 읽힌다 — 값 형식은 등록자의 견본이 정하고, 안 적은 인자는 읽기가 false 다.
 */
SW_TEST_CASE( CommandLineTest, LayerOptionIsReadByHandle )
{
    sw::CommandLine commandManager;
    commandManager.initialize();

    bool bFlag{ true };
    SW_EXPECT_FALSE( commandManager.tryGetArgument( kLayerFlag, bFlag ) );
    SW_EXPECT_FALSE( commandManager.isFlagGiven( kLayerFlag ) );
    SW_EXPECT_FALSE( commandManager.isArgumentProvided( kLayerFlag ) );

    utf8* argv[] = {
        const_cast<utf8*>( "App.exe" ),
        const_cast<utf8*>( "-layer-test-flag" ),
        const_cast<utf8*>( "-layer-test-dir=out" ),
        const_cast<utf8*>( "-layer-test-run=a.xml" ),
    };
    commandManager.parse( 4, argv, sw::test::TestRunner::makeScratchPath( "base" ) );
    SW_REQUIRE_TRUE( commandManager.getParseErrors().empty() );

    SW_EXPECT_TRUE( commandManager.isFlagGiven( kLayerFlag ) );
    SW_EXPECT_TRUE( commandManager.isArgumentProvided( kLayerFlag ) );
    SW_EXPECT_FALSE( commandManager.isFlagGiven( kLayerCheck ) );

    sw::AbsolutePath outPath;
    SW_EXPECT_TRUE( commandManager.tryGetArgument( kLayerPath, outPath ) );
    const sw::optional<sw::AbsolutePath> expectedPath = sw::AbsolutePath::tryResolve( "out", sw::test::TestRunner::makeScratchPath( "base" ) );
    SW_REQUIRE_TRUE( expectedPath.has_value() );
    SW_EXPECT_EQUAL( expectedPath->str(), outPath.str() );

    sw::string runText;
    SW_EXPECT_TRUE( commandManager.readText( kLayerRun, runText ) );
    SW_EXPECT_EQUAL( sw::string( "a.xml" ), runText );
    SW_EXPECT_TRUE( commandManager.isTextGiven( kLayerRun ) );
}

/** @brief 층 인자의 범위(`CommandLineOption` 의 Min · Max)는 `parse` 가 거절하고 양 끝 값은 받는다. */
SW_TEST_CASE( CommandLineTest, LayerOptionRangeRefusesValueOutsideMinMax )
{
    for ( const utf8* pRefused : { "-layer-test-offset=-2", "-layer-test-offset=101" } )
    {
        sw::CommandLine commandManager;
        commandManager.initialize();
        utf8* argv[] = { const_cast<utf8*>( "App.exe" ), const_cast<utf8*>( pRefused ) };
        commandManager.parse( 2, argv, sw::test::TestRunner::makeScratchPath( "base" ) );
        SW_EXPECT_EQUAL( size_t( 1 ), commandManager.getParseErrors().size() );
        SW_EXPECT_FALSE( commandManager.isArgumentProvided( kLayerOffset ) );
    }

    for ( const utf8* pAccepted : { "-layer-test-offset=-1", "-layer-test-offset=100" } )
    {
        sw::CommandLine commandManager;
        commandManager.initialize();
        utf8* argv[] = { const_cast<utf8*>( "App.exe" ), const_cast<utf8*>( pAccepted ) };
        commandManager.parse( 2, argv, sw::test::TestRunner::makeScratchPath( "base" ) );
        SW_EXPECT_TRUE( commandManager.getParseErrors().empty() );
        SW_EXPECT_TRUE( commandManager.isArgumentProvided( kLayerOffset ) );
    }
}

/**
 * @brief `CommandLineTextRule::NonEmpty` 인자는 빈 값을 `parse` 가 거절하고, 규칙 없는 글 인자는 빈 값을 그대로 받는다.
 * @details 적지 않은 것이 "전부" 를 뜻하는 인자(`-cook-dlc`)가 빈 셸 변수로 범위를 조용히 넓히던 결함이다.
 */
SW_TEST_CASE( CommandLineTest, NonEmptyTextRefusesAnEmptyValue )
{
    sw::CommandLine refused;
    refused.initialize();
    utf8* refusedArgv[] = { const_cast<utf8*>( "App.exe" ), const_cast<utf8*>( "-layer-test-scope=" ) };
    refused.parse( 2, refusedArgv, sw::test::TestRunner::makeScratchPath( "base" ) );
    SW_EXPECT_EQUAL( size_t( 1 ), refused.getParseErrors().size() );
    SW_EXPECT_FALSE( refused.isArgumentProvided( kLayerScope ) );

    sw::CommandLine accepted;
    accepted.initialize();
    utf8* acceptedArgv[] = { const_cast<utf8*>( "App.exe" ), const_cast<utf8*>( "-layer-test-scope=a" ), const_cast<utf8*>( "-layer-test-run=" ) };
    accepted.parse( 3, acceptedArgv, sw::test::TestRunner::makeScratchPath( "base" ) );
    SW_EXPECT_TRUE( accepted.getParseErrors().empty() );
    sw::string scope;
    SW_EXPECT_TRUE( accepted.readText( kLayerScope, scope ) );
    SW_EXPECT_EQUAL( sw::string( "a" ), scope );
    SW_EXPECT_FALSE( accepted.isTextGiven( kLayerRun ) );
}

/**
 * @brief `RunMode::Unattended` 인자는 적으면 자동화 실행이 된다(`isAutomatedRun`) — 핵심은 개발 인자(`-scenario`)의 이름을 모르고도 같은 판정을 한다.
 */
SW_TEST_CASE( CommandLineTest, UnattendedRunModeMakesAutomatedRun )
{
    sw::CommandLine plain;
    plain.initialize();
    utf8* plainArgv[] = { const_cast<utf8*>( "App.exe" ), const_cast<utf8*>( "-layer-test-flag" ) };
    plain.parse( 2, plainArgv, sw::test::TestRunner::makeScratchPath( "base" ) );
    SW_EXPECT_FALSE( plain.isAutomatedRun() );

    sw::CommandLine typeRun;
    typeRun.initialize();
    utf8* typeRunArgv[] = { const_cast<utf8*>( "App.exe" ), const_cast<utf8*>( "-layer-test-run=a.xml" ) };
    typeRun.parse( 2, typeRunArgv, sw::test::TestRunner::makeScratchPath( "base" ) );
    SW_EXPECT_TRUE( typeRun.isAutomatedRun() );

    sw::CommandLine unattended;
    unattended.initialize();
    utf8* unattendedArgv[] = { const_cast<utf8*>( "App.exe" ), const_cast<utf8*>( "-unattended" ) };
    unattended.parse( 2, unattendedArgv, sw::test::TestRunner::makeScratchPath( "base" ) );
    SW_EXPECT_TRUE( unattended.isAutomatedRun() );
}

/**
 * @brief 도움말은 층이 올린 인자도 철자순으로 찍고, `initialize` 를 다시 불러도 같은 표다(사슬은 읽기만 한다).
 * @details 정적 초기화 순서는 이미지마다 달라 사슬의 순서가 정해져 있지 않다 — 찍는 순서를 철자로 고정해야 `-help` 글이 빌드마다 같다.
 */
SW_TEST_CASE( CommandLineTest, UsageListsLayerArgumentsSortedAndInitializeIsRepeatable )
{
    sw::CommandLine commandManager;
    commandManager.initialize();
    const sw::string first = commandManager.makeUsageText();
    commandManager.initialize();
    SW_EXPECT_EQUAL( first, commandManager.makeUsageText() );

    const size_t check  = first.find( "-layer-test-check" );
    const size_t path   = first.find( "-layer-test-dir=<path>" );
    const size_t flag   = first.find( "-layer-test-flag" );
    const size_t offset = first.find( "-layer-test-offset=<int>" );
    const size_t run    = first.find( "-layer-test-run=<text>" );
    SW_REQUIRE_TRUE( check != sw::string::npos && path != sw::string::npos && flag != sw::string::npos && offset != sw::string::npos && run != sw::string::npos );
    SW_EXPECT_TRUE( check < path && path < flag && flag < offset && offset < run );
    SW_EXPECT_TRUE( sw::StringUtil::contains( first, "-unattended" ) ); // 핵심 표의 인자는 그대로 있다
}

// LoadBot 오류 경로는 `initialize` 전에 도움말을 찍는다. 빈 표에서 범위 밖을 읽지 않고 인자 줄 없이 머리 · 꼬리만 낸다.
SW_TEST_CASE( CommandLineTest, UsageTextBeforeInitializeHasNoArgumentLines )
{
    const sw::CommandLine commandManager;
    const sw::string      usage = commandManager.makeUsageText();
    SW_EXPECT_TRUE( sw::StringUtil::startsWith( usage, "Usage:" ) );
    SW_EXPECT_TRUE( sw::StringUtil::contains( usage, "-gv_<name>" ) );
    SW_EXPECT_FALSE( sw::StringUtil::contains( usage, "-unattended" ) );
}

/**
 * @brief [CommandLineTest] 출력 인자에 이름만 주면 `<폴더>` 아래이고, 폴더가 든 경로와 입력 인자는 기동 폴더 기준이다
 * @details 변이: 이름만 받은 값을 기동 폴더에 풀면 첫 단언, 폴더가 든 값까지 산출물 폴더로 보내면 둘째, 입력 인자를 보내면 셋째가 진다.
 */
SW_TEST_CASE( CommandLineTest, BareOutputNameGoesUnderSaved )
{
    const sw::AbsolutePath base  = sw::test::TestRunner::makeScratchPath( "cwd" );
    const sw::AbsolutePath saved = sw::test::TestRunner::makeScratchPath( "Output" );

    sw::CommandLine commandManager;
    commandManager.addArgument( { "out-bare" }, sw::CommandLineDiskPath::makeOutput( "Logs" ) );
    commandManager.addArgument( { "out-folder" }, sw::CommandLineDiskPath::makeOutput( "Logs" ) );
    commandManager.addArgument( { "in" }, sw::CommandLineDiskPath{} );

    utf8  arrArgument[][32] = { "app", "-out-bare=dbg.log", "-out-folder=build/dbg.log", "-in=slot.bin" };
    utf8* arrPointer[]      = { arrArgument[0], arrArgument[1], arrArgument[2], arrArgument[3] };
    commandManager.parse( 4, arrPointer, base, saved );

    sw::AbsolutePath path;
    SW_REQUIRE_TRUE( commandManager.tryGetArgument( "out-bare", path ) );
    SW_EXPECT_TRUE( path == saved.join( "Logs/dbg.log" ) );
    SW_REQUIRE_TRUE( commandManager.tryGetArgument( "out-folder", path ) );
    SW_EXPECT_TRUE( path == base.join( "build/dbg.log" ) );
    SW_REQUIRE_TRUE( commandManager.tryGetArgument( "in", path ) );
    SW_EXPECT_TRUE( path == base.join( "slot.bin" ) );
}

SW_TEST_FILE_END()
