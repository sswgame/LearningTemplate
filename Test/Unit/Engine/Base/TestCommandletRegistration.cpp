// CommandletTest — 헤드리스 작업 고르기(`CommandletRegistration::selectAndRun`): 우선순위가 앞선 하나만 돌고, 이 호스트에서 돌지 않는 작업이 청해지면 아무것도 돌리지 않는다(nogpu).
#include "pch.h"

#include "Core/CommandLine/CommandLine.h"

#include "Engine/Base/CommandletRegistration.h"
#include "Engine/Base/Subsystem/EngineScopeUtil.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestCommandletRegistration )

using namespace sw;

namespace
{
    /** @struct CommandletRegistrationTestAccess @brief `CommandletRegistration` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CommandletRegistrationTestAccess
    {
        static constexpr const utf8* kFindRequiredContentIn = "findRequiredContentIn";

        static constexpr const utf8* kSelectAndRun = "selectAndRun";

        static CommandletSelection selectAndRun( span<const CommandletRegistration* const> listRegistration, CommandletRegistration::Context& context, CommandletLeakBaseline leakBaseline ) { return test::ReflectedMethod<CommandletSelection( span<const CommandletRegistration* const>, CommandletRegistration::Context&, CommandletLeakBaseline )>::callStatic<CommandletRegistration>( kSelectAndRun, listRegistration, context, leakBaseline ); }
        static CommandletContent   findRequiredContent( span<const CommandletRegistration* const> listRegistration, const CommandLine& commandLine ) { return test::ReflectedMethod<CommandletContent( span<const CommandletRegistration* const>, const CommandLine& )>::callStatic<CommandletRegistration>( kFindRequiredContentIn, listRegistration, commandLine ); }
    };

    struct CommandletTestUtil
    {
        /** @brief 표의 함수는 맨 함수 포인터라 청함 · 실행 기록을 정적 칸에 둔다(케이스마다 `reset`). */
        static inline bool   s_bFirstRequested  = false;
        static inline bool   s_bSecondRequested = false;
        static inline uint32 s_firstRunCount    = 0;
        static inline uint32 s_secondRunCount   = 0;

        static void reset( bool bFirst, bool bSecond )
        {
            s_bFirstRequested  = bFirst;
            s_bSecondRequested = bSecond;
            s_firstRunCount    = 0;
            s_secondRunCount   = 0;
        }

        static bool isFirstRequested( const CommandLine& /*commandLine*/ ) { return s_bFirstRequested; }
        static bool isSecondRequested( const CommandLine& /*commandLine*/ ) { return s_bSecondRequested; }
        static bool runFirst( CommandletRegistration::Context& /*context*/ )
        {
            ++s_firstRunCount;
            return true;
        }
        static bool runSecondAndFail( CommandletRegistration::Context& /*context*/ )
        {
            ++s_secondRunCount;
            return false;
        }
    };
} // namespace

/**
 * @brief [CommandletTest] 둘이 청해지면 우선순위가 앞선 하나만 돈다 — 본문이 false 면 상태가 실패이고 헤드리스로 들어갔다
 */
SW_TEST_CASE( CommandletTest, OnlyTheFirstRequestedTaskRuns )
{
    using Util = CommandletTestUtil;
    const CommandletRegistration        first{ "First", 10, SubsystemHostMask::All, ModuleOpenMode::Direct, CommandletContent::Any, &Util::isFirstRequested, &Util::runFirst };
    const CommandletRegistration        second{ "Second", 20, SubsystemHostMask::All, ModuleOpenMode::Direct, CommandletContent::Any, &Util::isSecondRequested, &Util::runSecondAndFail };
    const CommandletRegistration* const arrTask[] = { &first, &second };
    CommandLine                         commandLine;

    Util::reset( true, true );
    CommandletState                 bothState;
    CommandletRegistration::Context bothContext{ commandLine, bothState, EngineSubsystemHost::kClient };
    SW_EXPECT_TRUE( CommandletRegistrationTestAccess::selectAndRun( arrTask, bothContext, CommandletLeakBaseline::Keep ) == CommandletSelection::Ran );
    SW_EXPECT_EQUAL( 1u, Util::s_firstRunCount );
    SW_EXPECT_EQUAL( 0u, Util::s_secondRunCount );
    SW_EXPECT_TRUE( bothState.isHeadless() );
    SW_EXPECT_FALSE( bothState._bFailed );

    Util::reset( false, true );
    CommandletState                 secondState;
    CommandletRegistration::Context secondContext{ commandLine, secondState, EngineSubsystemHost::kClient };
    SW_EXPECT_TRUE( CommandletRegistrationTestAccess::selectAndRun( arrTask, secondContext, CommandletLeakBaseline::Keep ) == CommandletSelection::Ran );
    SW_EXPECT_EQUAL( 1u, Util::s_secondRunCount );
    SW_EXPECT_TRUE( secondState._bFailed );

    Util::reset( false, false );
    CommandletState                 noneState;
    CommandletRegistration::Context noneContext{ commandLine, noneState, EngineSubsystemHost::kClient };
    SW_EXPECT_TRUE( CommandletRegistrationTestAccess::selectAndRun( arrTask, noneContext, CommandletLeakBaseline::Keep ) == CommandletSelection::NotRequested );
    SW_EXPECT_FALSE( noneState.isHeadless() );
}

/**
 * @brief [CommandletTest] 클라이언트 전용 작업이 서버에 청해지면 앞선 작업도 돌리지 않고 실패한다 — 조용히 넘기지 않는다
 * @details 변이: 호스트 검사를 고른 작업에만 하면 앞선 `First` 가 돌아 실행 수 단언이 진다.
 */
SW_TEST_CASE( CommandletTest, WrongHostTaskRejectsTheWholeRequest )
{
    using Util = CommandletTestUtil;
    const CommandletRegistration        first{ "First", 10, SubsystemHostMask::All, ModuleOpenMode::Direct, CommandletContent::Any, &Util::isFirstRequested, &Util::runFirst };
    const CommandletRegistration        clientOnly{ "ClientOnly", 20, EngineSubsystemHost::kClient, ModuleOpenMode::Direct, CommandletContent::Any, &Util::isSecondRequested, &Util::runSecondAndFail };
    const CommandletRegistration* const arrTask[] = { &first, &clientOnly };
    CommandLine                         commandLine;

    Util::reset( true, true );
    CommandletState                 serverState;
    CommandletRegistration::Context serverContext{ commandLine, serverState, EngineSubsystemHost::kServer };
    SW_EXPECT_LOG( "Headless.CommandletWrongHost" );
    SW_EXPECT_TRUE( CommandletRegistrationTestAccess::selectAndRun( arrTask, serverContext, CommandletLeakBaseline::Keep ) == CommandletSelection::Rejected );
    SW_EXPECT_EQUAL( 0u, Util::s_firstRunCount );
    SW_EXPECT_EQUAL( 0u, Util::s_secondRunCount );
    SW_EXPECT_TRUE( serverState._bFailed );
    SW_EXPECT_TRUE( serverState.isHeadless() );

    Util::reset( true, true );
    CommandletState                 clientState;
    CommandletRegistration::Context clientContext{ commandLine, clientState, EngineSubsystemHost::kClient };
    SW_EXPECT_TRUE( CommandletRegistrationTestAccess::selectAndRun( arrTask, clientContext, CommandletLeakBaseline::Keep ) == CommandletSelection::Ran );
    SW_EXPECT_EQUAL( 1u, Util::s_firstRunCount );
}

/**
 * @brief [CommandletTest] 청해진 작업 가운데 하나라도 소스를 읽으면 소스가 필요하다 — 고른 하나만 보지 않는다
 * @details 변이: 우선순위가 앞선 작업의 값만 보면 첫 경우가 `Any` 가 되어 쿠킹본 정책에서 소스 작업(에디터 모듈 작업)이 돈다.
 */
SW_TEST_CASE( CommandletTest, AnyRequestedSourceTaskRequiresSourceContent )
{
    using Util = CommandletTestUtil;
    const CommandletRegistration        first{ "First", 10, SubsystemHostMask::All, ModuleOpenMode::Direct, CommandletContent::Any, &Util::isFirstRequested, &Util::runFirst };
    const CommandletRegistration        sourceTask{ "SourceTask", 20, SubsystemHostMask::All, ModuleOpenMode::Direct, CommandletContent::Source, &Util::isSecondRequested, &Util::runSecondAndFail };
    const CommandletRegistration* const arrTask[] = { &first, &sourceTask };
    CommandLine                         commandLine;

    Util::reset( true, true );
    SW_EXPECT_TRUE( CommandletRegistrationTestAccess::findRequiredContent( arrTask, commandLine ) == CommandletContent::Source );
    Util::reset( true, false );
    SW_EXPECT_TRUE( CommandletRegistrationTestAccess::findRequiredContent( arrTask, commandLine ) == CommandletContent::Any );
    Util::reset( false, false );
    SW_EXPECT_TRUE( CommandletRegistrationTestAccess::findRequiredContent( arrTask, commandLine ) == CommandletContent::Any );
}

SW_TEST_FILE_END()
