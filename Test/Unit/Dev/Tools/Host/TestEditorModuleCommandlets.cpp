#include "pch.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/Path/AbsolutePath.h"

#include "Dev/Tools/Host/EditorModuleHeadlessSession.h"

#include "Engine/Base/CommandletRegistration.h"
#include "Engine/Base/Subsystem/EngineScopeUtil.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestEditorModuleCommandlets )

using namespace sw;

namespace
{
    /** @struct EditorModuleCommandletTestAccess @brief `EditorModuleCommandlet` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorModuleCommandletTestAccess
    {
        static constexpr const utf8* kRunTable = "runTable";

        static bool runTable( span<const EditorModuleCommandlet> listTask, const CommandLine& commandLine, EditorModuleHeadlessSession& editorModule ) { return test::ReflectedMethod<bool( span<const EditorModuleCommandlet>, const CommandLine&, EditorModuleHeadlessSession& )>::callStatic<EditorModuleCommandlet>( kRunTable, listTask, commandLine, editorModule ); }
    };

    struct EditorModuleCommandletsTestUtil
    {
        /** @brief 표의 함수는 맨 함수 포인터라 불린 수를 정적 칸에 센다(케이스마다 `reset`). */
        static inline uint32 s_runCount = 0;

        static void reset() { s_runCount = 0; }

        template <bool kRequested>
        static bool isRequested( const CommandLine& /*commandLine*/ )
        {
            return kRequested;
        }

        template <bool kSucceeded>
        static bool countAndReturn( const CommandLine& /*commandLine*/, EditorModuleHeadlessSession& /*editorModule*/ )
        {
            ++s_runCount;
            return kSucceeded;
        }
    };
} // namespace

/** @brief [EditorModuleCommandletsTest] 실패한 작업이 있어도 뒤의 작업을 돌리고, 끝에 실패로 답한다 */
SW_TEST_CASE( EditorModuleCommandletsTest, FailureRunsTheRestAndFails )
{
    using Util                                  = EditorModuleCommandletsTestUtil;
    constexpr EditorModuleCommandlet kArrTask[] = {
        {&Util::isRequested<true>,       SubsystemHostMask::All, &Util::countAndReturn<false>},
        {&Util::isRequested<true>, EngineSubsystemHost::kClient,  &Util::countAndReturn<true>},
    };

    Util::reset();
    CommandLine                 commandLine;
    EditorModuleHeadlessSession editorModule; // 모듈을 찾는 작업이 없으면 아무것도 올리지 않는다
    SW_EXPECT_FALSE( EditorModuleCommandletTestAccess::runTable( kArrTask, commandLine, editorModule ) );
    SW_EXPECT_EQUAL( 2u, Util::s_runCount );
}

/** @brief [EditorModuleCommandletsTest] 청해지지 않은 줄은 돌리지 않는다 — 청해졌는가와 실행이 같은 줄에서 나온다 */
SW_TEST_CASE( EditorModuleCommandletsTest, RunsOnlyRequestedRows )
{
    using Util                                  = EditorModuleCommandletsTestUtil;
    constexpr EditorModuleCommandlet kArrTask[] = {
        {&Util::isRequested<false>,       SubsystemHostMask::All, &Util::countAndReturn<false>},
        { &Util::isRequested<true>,       SubsystemHostMask::All,  &Util::countAndReturn<true>},
        {&Util::isRequested<false>, EngineSubsystemHost::kClient, &Util::countAndReturn<false>},
    };

    Util::reset();
    CommandLine                 commandLine;
    EditorModuleHeadlessSession editorModule;
    SW_EXPECT_TRUE( EditorModuleCommandletTestAccess::runTable( kArrTask, commandLine, editorModule ) );
    SW_EXPECT_EQUAL( 1u, Util::s_runCount );
}

/** @brief [EditorModuleCommandletsTest] 빈 표는 아무것도 부르지 않고 성공이다 */
SW_TEST_CASE( EditorModuleCommandletsTest, EmptyTableSucceeds )
{
    CommandLine                 commandLine;
    EditorModuleHeadlessSession editorModule;
    SW_EXPECT_TRUE( EditorModuleCommandletTestAccess::runTable( {}, commandLine, editorModule ) );
}

/**
 * @brief [EditorModuleCommandletsTest] 원본 임포트 · 대조 · 글 수집은 소스를 읽는 작업으로 등록돼 쿠킹본 정책(`-cooked-content`)과 함께 기동하지 않는다
 * @details 변이: 에디터 모듈 작업 줄을 `Any` 로 두면 `--import-models -cooked-content` 가 쿠킹본 정책으로 서고 원본 `raw/…` 를 읽지 못한다(첫 단언이 진다).
 */
SW_TEST_CASE( EditorModuleCommandletsTest, EditorToolsRequireSourceContent )
{
    const AbsolutePath baseFolder     = test::TestRunner::makeScratchPath( "base" );
    const auto         computeContent = [&baseFolder]( const utf8* pArgument )
    {
        CommandLine commandLine;
        commandLine.initialize();
        utf8* argv[] = { const_cast<utf8*>( "TestApp.exe" ), const_cast<utf8*>( pArgument ) };
        commandLine.parse( pArgument != nullptr ? 2 : 1, argv, baseFolder );
        return CommandletRegistration::findRequiredContent( commandLine );
    };
    SW_EXPECT_TRUE( computeContent( "--import-models" ) == CommandletContent::Source );
    SW_EXPECT_TRUE( computeContent( "--check-textures" ) == CommandletContent::Source );
    SW_EXPECT_TRUE( computeContent( "--gather-text" ) == CommandletContent::Source );
    SW_EXPECT_TRUE( computeContent( "--cook-all" ) == CommandletContent::Source );
    SW_EXPECT_TRUE( computeContent( "--test" ) == CommandletContent::Any );
    SW_EXPECT_TRUE( computeContent( nullptr ) == CommandletContent::Any );
}

/**
 * @brief [EditorModuleCommandletsTest] 쓰는 실행과 대조만 하는 실행을 함께 청하면 모듈을 올리기 전에 실패로 답한다(글 수집 · 원본 임포트)
 * @details 변이: 둘 다 주면 대조가 이겨 수집 · 임포트가 말없이 빠졌다 — 실행은 성공하고 표는 낡은 채 남는다.
 */
SW_TEST_CASE( EditorModuleCommandletsTest, WriteAndCheckTogetherAreRejected )
{
    SW_EXPECT_LOG( "App.GatherAndCheckTextTogether" );
    SW_EXPECT_LOG( "App.ImportAndCheckTogether" );
    const AbsolutePath baseFolder = test::TestRunner::makeScratchPath( "base" );
    const auto         runBoth    = [&baseFolder]( const utf8* pWrite, const utf8* pCheck )
    {
        CommandLine commandLine;
        commandLine.initialize();
        utf8* argv[] = { const_cast<utf8*>( "TestApp.exe" ), const_cast<utf8*>( pWrite ), const_cast<utf8*>( pCheck ) };
        commandLine.parse( 3, argv, baseFolder );
        return EditorModuleCommandlet::runRequested( commandLine );
    };
    SW_EXPECT_FALSE( runBoth( "--gather-text", "--check-text" ) );
    SW_EXPECT_FALSE( runBoth( "--import-models", "--check-models" ) );
}

SW_TEST_FILE_END()
