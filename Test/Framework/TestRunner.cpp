#include "pch.h"

#include "Framework/TestRunner.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/CharUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/SourcePathUtil.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/StructRows.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Diagnostics/CrashHandler.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Process/Process.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Serialization/JSONWriter.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/Time/Deadline.h"
#include "Core/Time/Clock.h"
#include "Core/Time/MonotonicClock.h"

#include "sw/config/AutomationReportKeys.gen.h"
#include "sw/config/ProcessExitCodes.gen.h"

#include "Framework/LogCheck.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/TestReportWriter.h"
#include "Framework/TestResultLine.h"
#include "Framework/TestStepContext.h"
#include "Framework/ThreadTestAccess.h"
#include "Unit/Core/Log/LogOnceTestAccess.h"
#include "Unit/Core/Module/DynamicLibraryTestAccess.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>

namespace sw::test
{
    namespace
    {
        /**
         * @brief 케이스 실패의 종류입니다 — 보고(판 4)의 `failureType` 와 종류별 수. 멤버마다 보고에 적는 이름을 들고, 첫 실패 줄의 종류가 그 케이스의 종류다.
         * @details 같은 "실패" 가 틀린 단언 · 단언 없음 · 선언하지 않은 로그 · 기준 파일 없음을 함께 담으면, 빌드 없이 쓴 테스트를 통합에서 고칠 때 줄마다 읽어 갈라야 했다.
         *          종류는 이 이름과 수의 줄을 고르는 데만 쓰여 서수 열거를 두지 않는다 — 종류를 더할 때 고치는 곳은 멤버 한 줄이다(CommonStructures 의 줄 구조체).
         *          멤버 기본값을 든 구조체의 `constexpr` 상수는 감싼 형식(`TestRunnerInternal`) 안에 둘 수 없어 밖에 둔다.
         */
        struct TestFailureTypes
        {
            const utf8* _pAssertion{ "Assertion" };
            const utf8* _pNoAssertion{ "NoAssertion" };
            const utf8* _pUndeclaredLog{ "UndeclaredLog" };
            const utf8* _pExpectedLogMissing{ "ExpectedLogMissing" };
            const utf8* _pSnapshotMissing{ "SnapshotMissing" };
            const utf8* _pSnapshotDiffers{ "SnapshotDiffers" };
            const utf8* _pStateLeak{ "StateLeak" };
            const utf8* _pTimeout{ "Timeout" };
            const utf8* _pCrash{ "Crash" };
        };
        constexpr TestFailureTypes kTestFailureTypes{};
        using TestFailureTypeRows = StructRows<TestFailureTypes, const utf8*>;

        struct TestRunnerInternal
        {
            /** @brief 실패 종류 하나입니다(`TestFailureTypes` 의 멤버를 가리킨다). */
            using TestFailureType = const utf8* TestFailureTypes::*;

            /**
             * @brief 거르개가 보는 케이스 파일 경로입니다. 소스 뿌리 아래면 `/` + 모듈 경로(`Test/Unit/Editor/Panels/<파일>` 이면 `/Editor/Panels/<파일>`), 밖(`Test/Framework/…`)이면 저장소 루트 기준 경로 그대로다. 구분자는 `/` 다.
             * @details `Test/Unit/<경로>/` 의 테스트를 모듈 폴더 글(`/Editor/` · `Source/Game/Framework/Kits/<키트>/`)로 고른다(판정은 `SourcePathUtil::findModuleRelativePath`).
             */
            static string toFilterPath( const utf8* pFile )
            {
                string path{ pFile };
                std::replace( path.begin(), path.end(), '\\', '/' );
                const char* pModule = SourcePathUtil::findModuleRelativePath( path.c_str() );
                if ( pModule == nullptr )
                    return path;
                string modulePath{ "/" };
                modulePath.append( pModule );
                return modulePath;
            }

            /** @brief 거르개의 폴더 글입니다. 앞의 `Source/` · `Test/Unit/` 는 `/` 로 바꿔 모듈 경로 앞에 맞춘다(`toFilterPath` 와 같은 꼴). */
            static string toFilterFolder( string_view folder )
            {
                for ( const string_view root : { string_view( "Source/" ), string_view( "Test/Unit/" ) } )
                {
                    if ( folder.compare( 0, root.size(), root ) == 0 )
                    {
                        string moduleFolder{ "/" };
                        moduleFolder.append( folder.substr( root.size() ) );
                        return moduleFolder;
                    }
                }
                return string( folder );
            }

            /** @brief @p pFile(정의한 파일)이 @p folder(쉼표로 여럿) 가운데 하나에 들었으면 true 입니다. 폴더가 비면 늘 true 입니다. */
            static bool isInSourceFolder( const utf8* pFile, const string& folder )
            {
                if ( folder.empty() )
                    return true;
                if ( pFile == nullptr )
                    return false;
                const string path = toFilterPath( pFile );
                for ( const string_view one : StringUtil::split( folder, ",", { ._bTrim = true, ._bDropEmpty = true } ) )
                {
                    if ( path.find( toFilterFolder( one ) ) != string::npos )
                        return true;
                }
                return false;
            }

            static const utf8* getFailureTypeName( TestFailureType type ) { return kTestFailureTypes.*type; }

            /** @brief 일부러 내는 로그 하나의 선언과 나온 횟수입니다. */
            struct ExpectedLog
            {
                string          _id;
                source_location _location;
                uint32          _seenCount;
                bool            _bDeclaredAfterLog; ///< 선언 전에 같은 id 가 이미 나왔다(끝의 "never appeared" 에 까닭을 붙인다)
            };

            /** @brief 지금 도는 케이스의 기록입니다. 로그 리스너는 다른 스레드에서도 오므로 `_mutex` 로 지킨다. */
            struct CaseState
            {
                mutex                       _mutex;
                const TestCaseRegistration* _pCase{ nullptr };
                vector<ExpectedLog>         _listExpectedLog;
                vector<string>              _listUndeclaredLogID; ///< 케이스 안에서 선언 없이 나온 id 를 겹치지 않게 모은다. 늦은 `SW_EXPECT_LOG` 를 알아보는 데 쓴다
                vector<string>              _listFailure;
                TestFailureType             _firstFailureType{ &TestFailureTypes::_pAssertion }; ///< 첫 실패 줄의 종류(`_listFailure` 가 비면 뜻이 없다)
                vector<string>              _listUpdatedSnapshot;
                string                      _skipReason; ///< `SW_TEST_SKIP` 의 까닭과 자리(`파일(줄)`) — 비면 건너뛰지 않았다
                AbsolutePath                _scratchFolder;
                string                      _childArgument;               ///< 자식 역할로 띄워졌을 때 `--test-child-arg` 의 값
                uint32                      _declaredErrorLineCount{ 0 }; ///< 실행 전체에서 선언과 맞은 Error 줄 수(`kDeclaredErrorLinesPrefix` 줄로 알린다)
                bool                        _bIsolatedRun{ false };       ///< 격리 케이스의 자식 프로세스로 띄워졌다(`--test-isolated-case`)
                uint32                      _assertionCount{ 0 };
                BaselineWriteMode           _snapshotWriteMode{ BaselineWriteMode::Off };
                MemoryProfiler*             _pMemoryProfiler{ nullptr }; ///< 실행을 건 쪽이 넘긴 프로파일러(`TestRunner::findRunMemoryProfiler`)
                TestStepContext*            _pStepContext{ nullptr };    ///< 도는 단계형 케이스의 컨텍스트(`TestStepContext::findRunningStepContext`). 단계형 케이스가 아니면 nullptr
                bool                        _bActive{ SW_FALSE };
            };

            /**
             * @brief 케이스 등록표입니다. 정적 초기화(모듈 이미지 로드)에서 채우고 내릴 때 뺀다 — 함수 안 정적이다(초기화 순서).
             * @details 등록은 등록자가 든 구독이 소유한다. 풀리면 `releaseCase` 가 잠금을 잡고 뺀다.
             */
            struct Registry
            {
                mutex                                        _mutex;
                RegistrationList<const TestCaseRegistration> _registration{ RegistrationOrder::Insertion, TextCase::Exact,
                                                                            SW_DELEGATE_METHOD( RegistrationList<const TestCaseRegistration>::ReleaseFunction, &Registry::releaseCase, this ) };

                /** @brief 케이스 등록자의 구독 해제입니다. 잠금을 잡고 그 케이스를 뺀다. */
                void releaseCase( const TestCaseRegistration* pRegistration )
                {
                    scoped_lock<mutex> lock{ _mutex };
                    (void)_registration.remove( pRegistration ); // 이미 빠진 케이스면 할 일이 없다
                }
            };

            static Registry& getRegistry()
            {
                static Registry s_registry;
                return s_registry;
            }

            /// @brief 지금 도는 실행의 케이스 상태입니다(`ActiveRunState` 가 건다). 실행 밖에서는 nullptr 이다.
            static inline atomic<CaseState*> s_pActiveState{ nullptr };

            /**
             * @brief 실행 하나가 소유하는 케이스 상태입니다 — 실행이 끝나면 함께 사라진다.
             * @details 예전에는 함수 안 static 이라 실행 밖(시나리오의 로그 경로)에서도 만들어지고, 실행 뒤에도 남아 종료 누수 보고에 찍혔다(MSVC Debug 컨테이너 프록시까지).
             */
            /** @brief 지금 도는 케이스가 `SW_EXPECT_LOG` 로 적은 id 이면 true 입니다. 시나리오 안에서 단위 테스트를 돌릴 때(에디터 자체 테스트 `<EditorSelfTest>`) 로그 게이트가 묻는다(`test::TestRunner::isExpectedLog`). */
            static bool isExpectedByActiveCase( const utf8* pLogID )
            {
                CaseState* const pState = s_pActiveState.load( std::memory_order_acquire );
                if ( pLogID == nullptr || pState == nullptr )
                    return false;
                CaseState&         state = *pState;
                scoped_lock<mutex> lock{ state._mutex };
                return state._bActive && ContainerUtil::containsIf( state._listExpectedLog, [&]( const ExpectedLog& expected )
                { return expected._id == pLogID; } );
            }

            struct ActiveRunState
            {
                CaseState _state;
                ActiveRunState()
                {
                    s_pActiveState.store( &_state, std::memory_order_release );
                }
                ~ActiveRunState()
                {
                    s_pActiveState.store( nullptr, std::memory_order_release );
                }
                ActiveRunState( const ActiveRunState& )            = delete;
                ActiveRunState& operator=( const ActiveRunState& ) = delete;
            };

            /** @brief 지금 실행의 케이스 상태입니다. 테스트 API(`SW_EXPECT_*` · `TestRunner::expectLog` …)는 실행 안에서만 부른다. */
            static CaseState& getState()
            {
                CaseState* const pState = s_pActiveState.load( std::memory_order_acquire );
                SW_ASSERT( pState != nullptr && "test API used outside TestRunner::run" );
                return *pState;
            }

            /** @brief 본문 한 번을 호스트 프레임 디스패처로 호스트 프레임에 맡깁니다. 디스패처가 없으면 바로 부른다. 호스트가 끝나 부르지 못했으면 false 입니다. */
            static bool callOnHost( const Delegate<bool( TestStep, const TestHostCall& )>& hostFrameDispatcher, TestStep wait, const TestHostCall& call )
            {
                if ( hostFrameDispatcher.isBound() )
                    return hostFrameDispatcher( wait, call );
                call.invoke();
                return true;
            }

            /** @brief 보통 케이스의 본문을 부릅니다(`TestHostCall` 의 함수 — @p pContext 는 등록 줄). */
            static void invokePlainBody( void* pContext )
            {
                const TestCaseRegistration& testCase = *static_cast<const TestCaseRegistration*>( pContext );
                if ( testCase._pfnRunIndexed != nullptr )
                    testCase._pfnRunIndexed( testCase._index );
                else
                    testCase._pfnRun();
            }

            /** @brief 단계형 케이스 한 단계의 호출과 그 결과입니다. */
            struct StepCall
            {
                const TestCaseRegistration* _pCase;
                TestStepContext*            _pContext;
                TestStep                    _result;
            };

            /** @brief 한 단계를 부르고 단계를 넘깁니다. 마지막 단계면 프로브 상태를 여기서(호스트 스레드에서) 놓는다 — 프로브 소멸자가 되돌리는 콜백 · 등록은 호스트 쪽 것이다. */
            static void invokeStep( void* pContext )
            {
                StepCall& stepCall = *static_cast<StepCall*>( pContext );
                stepCall._result   = stepCall._pCase->_pfnRunStepped( *stepCall._pContext );
                stepCall._pContext->advanceStep();
                if ( stepCall._result == TestStep::Done || stepCall._pContext->getStepIndex() >= kMaxTestStepCount )
                    stepCall._pContext->clearTestState();
            }

            /**
             * @brief 케이스 본문을 돌립니다. 단계형 케이스는 `Done` 까지 단계마다 부르고 단계 사이 프레임은 호스트 프레임 디스패처가 돌린다. 쓴 단계 수를 돌려줍니다(보통 케이스는 0).
             * @details 단계형 케이스는 상한(`kMaxTestStepCount`) 안에 끝났는지를 단언 하나로 센다. 프레임만 밀고 조건을 따로 적지 않은 케이스도 "끝났다" 를 판정받는다.
             */
            static uint32 runBody( const TestCaseRegistration& testCase, const Delegate<bool( TestStep, const TestHostCall& )>& hostFrameDispatcher )
            {
                if ( testCase._pfnRunStepped == nullptr )
                {
                    const TestHostCall call{ &invokePlainBody, const_cast<TestCaseRegistration*>( &testCase ) };
                    if ( callOnHost( hostFrameDispatcher, TestStep::Continue, call ) == false )
                        (void)TestRunner::checkCondition( false, "the host stopped before the case ran", testCase._location );
                    return 0;
                }

                TestStepContext context{ testCase._location };
                CaseState&      state = getState();
                {
                    scoped_lock<mutex> lock{ state._mutex };
                    state._pStepContext = &context;
                }
                StepCall           stepCall{ &testCase, &context, TestStep::Continue };
                const TestHostCall call{ &invokeStep, &stepCall };
                bool               bHostAlive = true;
                TestStep           wait       = TestStep::Continue;
                while ( true )
                {
                    if ( callOnHost( hostFrameDispatcher, wait, call ) == false )
                    {
                        bHostAlive = false;
                        break;
                    }
                    if ( stepCall._result == TestStep::Done || context.getStepIndex() >= kMaxTestStepCount )
                        break;
                    wait = stepCall._result;
                }
                {
                    scoped_lock<mutex> lock{ state._mutex };
                    state._pStepContext = nullptr;
                }
                if ( bHostAlive == false )
                    (void)TestRunner::checkCondition( false, "the host stopped before the stepped case finished", testCase._location );
                else
                    (void)TestRunner::checkCondition( stepCall._result == TestStep::Done, "the stepped case finished within kMaxTestStepCount steps", testCase._location );
                return context.getStepIndex();
            }

            static void writeLine( string_view text )
            {
                (void)Process::writeStandardOutput( text );
                (void)Process::writeStandardOutput( "\n" );
            }

            /**
             * @brief 소스 자리를 가리키는 줄 `파일:줄: <error · note>: 글` 입니다. 스크립트(`Scripts/common/command_output.py` 의 `Problem`)와 VS Code 의 문제 찾기가 이 꼴을 읽는다.
             * @details 구분자는 `/` 로 맞춘다(Windows 의 소스 경로에는 `\` 가 섞인다).
             */
            static string makeProblemLine( const utf8* pFile, int64 line, const utf8* pSeverity, string_view message )
            {
                string path{ pFile };
                std::replace( path.begin(), path.end(), '\\', '/' );
                StringBuilder<constant::buffer::kMax1024> textBuilder;
                textBuilder.appendFormat( "%#:%#: %#: %#", path, line, pSeverity, message );
                return textBuilder.toString();
            }

            /** @brief `makeProblemLine` 의 실패 줄입니다. */
            static string makeFailureLine( source_location location, string_view message ) { return makeProblemLine( location.file_name(), location.line(), "error", message ); }

            /** @brief 실패 하나를 종류 @p type 와 함께 적고 첫 줄 끝에 케이스 이름 ` [이름]` 을 붙여 바로 찍습니다(잠금을 잡은 채 부르지 않는다 — 표준 출력은 잠금 밖). */
            static void addFailure( string text, TestFailureType type )
            {
                const size_t                              firstLineLength = MathUtil::min( text.find( '\n' ), text.size() );
                StringBuilder<constant::buffer::kMax1024> shownBuilder;
                shownBuilder.append( string_view{ text }.substr( 0, firstLineLength ) );
                {
                    CaseState&         state = getState();
                    scoped_lock<mutex> lock{ state._mutex };
                    if ( state._pCase != nullptr )
                        shownBuilder.appendFormat( " [%#]", state._pCase->_pName );
                    shownBuilder.append( string_view{ text }.substr( firstLineLength ) );
                    if ( state._listFailure.empty() )
                        state._firstFailureType = type;
                    state._listFailure.push_back( std::move( text ) );
                }
                writeLine( shownBuilder.view() );
            }

            /** @brief 자리 @p location 의 실패 하나를 종류 @p type 로 적습니다. */
            static void reportFailureOfType( source_location location, string_view message, TestFailureType type )
            {
                addFailure( makeFailureLine( location, message ), type );
            }

            /** @brief 실행의 마지막 표준 출력 줄 `TEST_RESULT=<결과> run=… failed=… skipped=…` 입니다(`TestResultLine`). */
            static void formatResultLine( utf8 ( &arrBuffer )[constant::buffer::kMax256], const utf8* pResult, uint32 ranCount, uint32 failedCount, uint32 skippedCount ) noexcept
            {
                TestResultLine::format( arrBuffer, constant::buffer::kMax256, TestResultLine::Type::Test, pResult, {
                                                                                                                       {    "run",     ranCount},
                                                                                                                       { "failed",  failedCount},
                                                                                                                       {"skipped", skippedCount}
                } );
            }

            static void writeResultLine( const utf8* pResult, uint32 ranCount, uint32 failedCount, uint32 skippedCount )
            {
                utf8 arrBuffer[constant::buffer::kMax256];
                formatResultLine( arrBuffer, pResult, ranCount, failedCount, skippedCount );
                writeLine( arrBuffer );
            }

            /** @brief 거르개의 쉼표로 가른 패턴마다 @p visit( 패턴, 빼기인지 )를 부릅니다(빈 패턴은 건너뛴다). */
            template <typename Visit>
            static void forEachPattern( string_view filter, Visit&& visit )
            {
                StringUtil::forEachToken( filter, ",", [&]( const string_view pattern )
                {
                    if ( pattern.front() == '-' )
                        visit( pattern.substr( 1 ), true );
                    else
                        visit( pattern, false );
                } );
            }

            /** @brief 케이스 이름 패턴에 올 수 있는 글자인지입니다 — 이름 글자 · `.` · `*` · `?` · `/`. */
            static bool isNamePatternCharacter( utf8 character )
            {
                return CharUtil::isIdentifierChar( character ) || CharUtil::isAnyOf( character, ".*?/" );
            }

            /**
             * @brief 케이스 동안 남은 로그를 봅니다. 선언한 id 는 수준과 상관없이 세고(설계가 정보 로그로 정한 사실도 기대할 수 있게),
             *        선언하지 않은 Warning · Error 는 실패로 적는다. 판정은 시나리오와 같은 `LogCheck` 다(케이스에는 `<AllowLog>` 같은 허용이 없다).
             */
            static void onLogWritten( const LogEntry& entry )
            {
                if ( LogCheck::isCheckedLevel( entry._level ) == false && entry._pID == nullptr )
                    return;
                CaseState& state = getState();
                string     failure;
                {
                    scoped_lock<mutex> lock{ state._mutex };
                    if ( state._bActive == false )
                        return;
                    // 같은 id 를 여러 번 선언하면 선언마다 한 번씩 채운다 - 아직 못 본 선언이 먼저, 다 보았으면 첫 선언이 더 센다.
                    ExpectedLog* pMatch = nullptr;
                    for ( ExpectedLog& expected : state._listExpectedLog )
                    {
                        if ( entry._pID == nullptr || expected._id != entry._pID )
                            continue;
                        if ( pMatch == nullptr )
                            pMatch = &expected;
                        if ( expected._seenCount == 0 )
                        {
                            pMatch = &expected;
                            break;
                        }
                    }
                    if ( pMatch != nullptr )
                    {
                        ++pMatch->_seenCount;
                        if ( entry._level == LogLevel::Error )
                            ++state._declaredErrorLineCount;
                        return;
                    }
                    // id 마다 처음 한 번만 담아, 같은 로그가 되풀이돼도 할당이 늘지 않는다.
                    if ( entry._pID != nullptr )
                        VectorUtil::addUnique( state._listUndeclaredLogID, string_view{ entry._pID } );
                    const string_view id = entry._pID != nullptr ? string_view{ entry._pID } : string_view{};
                    if ( LogCheck::isFailure( LogCheck::classify( entry._level, id, false, false ) ) == false )
                        return;
                    StringBuilder<constant::buffer::kMax1024> failureBuilder;
                    failureBuilder.appendFormat( "unexpected %# log", entry._level == LogLevel::Error ? "Error" : "Warning" );
                    if ( entry._pID != nullptr )
                        failureBuilder.appendFormat( " [id:%#]", entry._pID );
                    else
                        failureBuilder.append( " (no id - give it one to declare it with SW_EXPECT_LOG)" );
                    failureBuilder.appendFormat( ": %#", entry._message );
                    // 붙일 글을 그대로 낸다 — 이 로그가 케이스가 밟는 새 길의 사실이면 이 한 줄을 케이스에 붙인다.
                    if ( entry._pID != nullptr && state._pCase != nullptr )
                        failureBuilder.appendFormat( " - if it is expected, add SW_EXPECT_LOG( \"%#\" ) to %#(%#)", entry._pID, state._pCase->_location.file_name(), state._pCase->_location.line() );
                    failure = makeProblemLine( entry._file.c_str(), entry._line, "error", failureBuilder.view() );
                }
                addFailure( std::move( failure ), &TestFailureTypes::_pUndeclaredLog );
            }

            /**
             * @brief 케이스 시한 감시입니다. 실행기가 케이스마다 기한을 넣고, 감시 스레드가 넘긴 것을 보면 이름을 찍고 프로세스를 끝낸다.
             * @details 멈춘 케이스(무한 루프 · 교착)는 그 스레드에서 되살릴 수 없다 — 이름도 없이 CTest 시한(600 초)에 죽는 대신 바로 어느 케이스인지 남긴다.
             *          디버거가 붙어 있으면 끈다(중단점에 선 것을 멈춤으로 보지 않는다).
             */
            struct Watchdog
            {
                atomic<int64>       _deadlineNanoseconds{ 0 }; ///< 0 이면 보는 케이스가 없다
                atomic<int64>       _timeoutMilliseconds{ 0 };
                atomic<const utf8*> _pCaseName{ nullptr };
                atomic<uint32>      _ranCount{ 0 }; ///< 지금 실행이 끝낸 케이스 수 — 시한에 끝낼 때 끝 줄(`TEST_RESULT=TIMEOUT`)에 적는다
                atomic<uint32>      _failedCount{ 0 };
                atomic<uint32>      _skippedCount{ 0 };
            };

            static Watchdog& getWatchdog()
            {
                static Watchdog s_watchdog;
                return s_watchdog;
            }

            static void watchCaseDeadline( const StopToken& stopToken )
            {
                Watchdog& watchdog = getWatchdog();
                while ( stopToken.isStopRequested() == false )
                {
                    MonotonicClock::sleep( Duration::fromMilliseconds( 100 ) );
                    const int64 deadline = watchdog._deadlineNanoseconds.load( std::memory_order_acquire );
                    if ( deadline == 0 || MonotonicClock::now() < MonotonicNanoseconds{ deadline } )
                        continue;
                    // 할당 · 잠금 없이 바로 쓴다 — 멈춘 케이스가 잠금을 쥐고 있을 수 있다.
                    const utf8* pName = watchdog._pCaseName.load( std::memory_order_acquire );
                    utf8        arrTimeoutTail[constant::buffer::kMax256];
                    (void)std::snprintf( arrTimeoutTail, sizeof( arrTimeoutTail ), " did not finish within %lld ms - the run stops here (a stuck case cannot be resumed; raise ._timeout if it is just slow)",
                                         static_cast<long long>( watchdog._timeoutMilliseconds.load() ) );
                    (void)Process::writeStandardOutput( "\n[ TIMEOUT  ] " );
                    (void)Process::writeStandardOutput( pName != nullptr ? pName : "(unknown)" );
                    writeLine( arrTimeoutTail );
                    // 끝 줄 — 멈춘 케이스도 돈 것으로 센다.
                    utf8 arrResultLine[constant::buffer::kMax256];
                    formatResultLine( arrResultLine, "TIMEOUT", watchdog._ranCount.load() + 1, watchdog._failedCount.load() + 1, watchdog._skippedCount.load() );
                    writeLine( arrResultLine );
                    Logger::flushGlobalForCrash();
                    Process::exitImmediately( static_cast<int32>( ProcessExitCode::TimedOut ) );
                }
            }

            /** @brief 스냅숏 · 쓰기 폴더 이름에 쓰는 케이스 이름 — 매개변수 케이스의 `/` 를 `.` 으로(`Suite.Name/2` → `Suite.Name.2`). */
            static string toFileName( string_view caseName )
            {
                string name( caseName );
                std::replace( name.begin(), name.end(), '/', '.' );
                return name;
            }

            static uint32 pickSeed( uint32 requested )
            {
                if ( requested != 0 )
                    return requested;
                const uint32 fromClock = static_cast<uint32>( MonotonicClock::now().count() ) | 1u; // XorShift 는 0 상태에서 멈춘다
                return fromClock;
            }

            /** @brief @p roleName 의 자식 역할 등록 줄입니다. 없으면 nullptr 입니다. */
            [[nodiscard]] static const TestCaseRegistration* findChildRole( string_view roleName );
            /** @brief 자식이 여는 모듈 인자입니다 — 그 케이스가 등록된 이미지의 이름(`_location.file_name()` 은 그 이미지의 글자다). 자식은 그 모듈과 의존만 연다(`--test-child-module`). */
            [[nodiscard]] static string makeChildModuleArgument( const TestCaseRegistration& testCase );
            /** @brief 이 실행 파일을 @p listArgument 로 자식으로 띄워 끝까지 기다립니다. 시한을 넘기면 죽이고 `_bTimedOut` 이다. 띄우지 못하면 실패로 적는다(케이스 안에서만 부른다). */
            static void launchSelf( vector<string> listArgument, Duration timeout, ChildRunResult& outResult );
            /** @brief 격리 케이스(`._bIsolated`) 하나를 자식에서 돌리고 결과를 지금 케이스에 적습니다. 자식이 0 이 아닌 종료 코드면 출력 꼬리와 함께 실패다. */
            static void runIsolated( const TestCaseRegistration& testCase, Duration timeout );
        };

        /**
         * @brief 케이스를 올리고 그 등록을 소유하는 구독을 돌려줍니다. 겹친 이름은 등록자가 올리는 중이라 두 자리(먼저 오른 케이스의 등록자 자리와 이 등록자 자리)를
         *        찍고 정적 등록 거절로 센다. 시작 단계(`run`)가 로드 오류로 멈춘다.
         */
        Subscription subscribeTestCase( const TestCaseRegistration* pRegistration )
        {
            TestRunnerInternal::Registry& registry = TestRunnerInternal::getRegistry();
            const ScopedDeferredLog       deferredLog; // 잠금보다 먼저 — 거절 로그는 놓은 뒤에 쓴다
            scoped_lock<mutex>            lock{ registry._mutex };
            return registry._registration.subscribe( pRegistration, "Test case", pRegistration->_pName );
        }
    } // namespace

    TestCaseAutoRegister::TestCaseAutoRegister( const TestCaseRegistration* pRegistration ) noexcept
        : StaticAutoRegister<const TestCaseRegistration*>{ pRegistration, &subscribeTestCase, pRegistration->_location }
    {
    }

    TestCaseEachAutoRegister::TestCaseEachAutoRegister( const utf8* pBaseName, size_t count, TestIndexedFunction pfnRun, TestParamNameFunction pfnName, source_location location,
                                                        const TestCaseParams& params ) noexcept
    {
        _listName.reserve( count );
        _listRegistration.reserve( count ); // 크기를 먼저 정한다 — 등록표가 원소의 주소를 쥔다
        for ( size_t index = 0; index < count; ++index )
        {
            // 안정 이름(`_pTestName`)이 있으면 그것 — 배열 순서가 바뀌어도 이름이 같은 입력을 가리킨다. 비면 등록표가 이름 없는 줄로 거절한다.
            const utf8* const pParamName = pfnName != nullptr ? pfnName( index ) : nullptr;
            if ( pfnName != nullptr && pfnName( 0 ) != nullptr )
            {
                StringBuilder<constant::buffer::kMax256> textBuilder2;
                textBuilder2.appendFormat( "%#/%#", string( pBaseName ), string( pParamName != nullptr ? pParamName : "" ) );
                _listName.push_back( textBuilder2.toString() );
            }
            else
            {
                StringBuilder<constant::buffer::kMax256> textBuilder;
                textBuilder.appendFormat( "%#/%#", string( pBaseName ), index );
                _listName.push_back( textBuilder.toString() );
            }
        }
        for ( size_t index = 0; index < count; ++index )
        {
            _listRegistration.push_back( TestCaseRegistration{ _listName[index].c_str(), nullptr, location, params, pfnRun, index } );
        }
        for ( const TestCaseRegistration& registration : _listRegistration )
        {
            _listAutoRegister.push_back( make_unique<TestCaseAutoRegister>( &registration ) );
        }
    }

    TestCaseEachAutoRegister::~TestCaseEachAutoRegister()
    {
        _listAutoRegister.clear(); // 등록표에서 먼저 뺀 뒤 이름 · 등록 줄을 놓는다
    }

    void TestRunner::reportFailure( string_view message, source_location location )
    {
        TestRunnerInternal::reportFailureOfType( location, message, &TestFailureTypes::_pAssertion );
    }

    void TestRunner::sleepBeforeRetry()
    {
        MonotonicClock::sleep( Duration::fromMilliseconds( 1 ) );
    }

    void TestRunner::countAssertion()
    {
        TestRunnerInternal::CaseState& state = TestRunnerInternal::getState();
        scoped_lock<mutex>             lock{ state._mutex };
        ++state._assertionCount;
    }

    bool TestRunner::hasFailedOrSkipped()
    {
        TestRunnerInternal::CaseState& state = TestRunnerInternal::getState();
        scoped_lock<mutex>             lock{ state._mutex };
        return state._listFailure.empty() == false || state._skipReason.empty() == false;
    }

    void TestRunner::skipCase( string_view reason, source_location location )
    {
        if ( reason.empty() )
        {
            TestRunner::reportFailure( "SW_TEST_SKIP needs a reason - a skip without one cannot be told apart in the report", location );
            return;
        }
        StringBuilder<constant::buffer::kMax256> textBuilder;
        textBuilder.appendFormat( "%# (%#(%#))", string( reason ), string( location.file_name() ), location.line() );
        TestRunnerInternal::CaseState& state = TestRunnerInternal::getState();
        scoped_lock<mutex>             lock{ state._mutex };
        state._skipReason = textBuilder.toString();
    }

    void TestRunner::expectLog( const utf8* pLogID, source_location location )
    {
        TestRunnerInternal::CaseState& state = TestRunnerInternal::getState();
        bool                           bLate = false;
        {
            scoped_lock<mutex> lock{ state._mutex };
            ++state._assertionCount; // 선언 자체가 확인이다(끝까지 나오지 않으면 실패)
            // 선언은 그 뒤에 나온 로그만 센다. 이미 나온 id 면 "unexpected" 와 "never appeared" 가 함께 지는데 까닭이 안 보여 여기서 알린다.
            bLate = ContainerUtil::containsIf( state._listUndeclaredLogID, [&]( const string& id )
            { return id == pLogID; } );
            state._listExpectedLog.push_back( TestRunnerInternal::ExpectedLog{ string( pLogID ), location, 0, bLate } );
        }
        if ( bLate )
        {
            StringBuilder<constant::buffer::kMax512> noteBuilder;
            noteBuilder.appendFormat( "SW_EXPECT_LOG( \"%#\" ) comes after the log it expects - move it before the call that writes the log", pLogID );
            TestRunnerInternal::writeLine( TestRunnerInternal::makeProblemLine( location.file_name(), location.line(), "note", noteBuilder.view() ) );
        }
    }

    bool TestRunner::isExpectedLog( const utf8* pLogID )
    {
        return TestRunnerInternal::isExpectedByActiveCase( pLogID );
    }

    AbsolutePath TestRunner::makeScratchPath( string_view name )
    {
        TestRunnerInternal::CaseState& state = TestRunnerInternal::getState();
        AbsolutePath                   folder;
        {
            scoped_lock<mutex> lock{ state._mutex };
            folder = state._scratchFolder;
        }
        SW_ASSERT( folder.empty() == false && "makeScratchPath is only valid inside a running test case" );
        if ( FileUtil::ensureFolderExists( folder ).has_value() == false )
        {
            StringBuilder<constant::buffer::kMax1024> message;
            message.appendFormat( "could not create the scratch folder %#", folder.str() );
            TestRunner::reportFailure( message.view() );
        }
        return folder.join( name );
    }

    bool TestRunner::checkSnapshot( string_view name, string_view actual, source_location location )
    {
        TestRunner::countAssertion();
        TestRunnerInternal::CaseState& state = TestRunnerInternal::getState();
        string                         caseName;
        BaselineWriteMode              recording = BaselineWriteMode::Off;
        {
            scoped_lock<mutex> lock{ state._mutex };
            caseName  = state._pCase != nullptr ? state._pCase->_pName : "";
            recording = state._snapshotWriteMode;
        }
        StringBuilder<constant::buffer::kMax256> snapshotName;
        snapshotName.appendFormat( "%#.%#.txt", TestRunnerInternal::toFileName( caseName ), name );
        // `file_name()` 은 저장소 루트 기준 상대 경로다(cmake 의 -fmacro-prefix-map).
        const AbsolutePath path = ProcessRoots::get()._project.join( location.file_name() ).getParent().join( "Snapshots" ).join( snapshotName.view() );
        string             normalized( actual );
        VectorUtil::removeValue( normalized, '\r' );
        string     expected;
        const bool bHasSnapshot = FileUtil::readOptionalTextFile( path, expected ) == ReadResult::Read;
        VectorUtil::removeValue( expected, '\r' );
        if ( bHasSnapshot && expected == normalized )
            return true;
        // 없는 것만 쓰는 실행(`Missing`)은 있는 스냅숏을 덮지 않는다 — 다르면 아래에서 진다.
        const bool bWrite = recording == BaselineWriteMode::All || ( recording == BaselineWriteMode::Missing && bHasSnapshot == false );
        if ( bWrite )
        {
            const bool bWritten = FileUtil::writeFile( path, normalized ).has_value();
            if ( bWritten == false )
            {
                StringBuilder<constant::buffer::kMax1024> message;
                message.appendFormat( "could not write the snapshot %#", path.str() );
                TestRunner::reportFailure( message.view(), location );
                return false;
            }
            {
                scoped_lock<mutex> lock{ state._mutex };
                state._listUpdatedSnapshot.push_back( path.str() );
            }
            if ( recording == BaselineWriteMode::All )
                return true;
            // 처음 쓴 스냅숏은 아직 사람이 보지 않았다 — 지고 목록에 남아, 보고 커밋한 뒤 기록 없이 다시 돌려 통과해야 한다.
            StringBuilder<constant::buffer::kMax1024> message;
            message.appendFormat( "no snapshot yet: recorded %# - review it, commit it and run again without recording", path.str() );
            TestRunnerInternal::reportFailureOfType( location, message.view(), &TestFailureTypes::_pSnapshotMissing );
            return false;
        }
        StringBuilder<constant::buffer::kMax1024> message;
        message.appendFormat( "%#%# (run App --test --record-missing-snapshots for a new one, --update-snapshots to rewrite, and review the diff)",
                              bHasSnapshot ? "snapshot differs: " : "no snapshot yet: ", path.str() );
        TestRunnerInternal::reportFailureOfType( location, message.view(),
                                                 bHasSnapshot ? &TestFailureTypes::_pSnapshotDiffers : &TestFailureTypes::_pSnapshotMissing );
        return false;
    }

    bool TestRunner::checkNear( float64 expected, float64 actual, float64 tolerance, const utf8* pExpression, source_location location )
    {
        TestRunner::countAssertion();
        // NaN 은 어떤 비교도 거짓이라 `<=` 가 거짓 — 통과로 새지 않는다.
        if ( MathUtil::abs( expected - actual ) <= tolerance )
            return true;
        utf8 arrBuffer[constant::buffer::kMax1024];
        formatstring( arrBuffer, constant::buffer::kMax1024, "%# — expected %#, actual %#, tolerance %#", pExpression, expected, actual, tolerance );
        TestRunner::reportFailure( arrBuffer, location );
        return false;
    }

    string ChildRunResult::getOutputTail( uint32 lineCount ) const
    {
        size_t start = _output.size();
        for ( uint32 line = 0; line <= lineCount && start > 0; ++line )
        {
            const size_t newline = _output.rfind( '\n', start - 1 );
            if ( newline == string::npos )
            {
                start = 0;
                break;
            }
            start = newline;
        }
        // 종료 코드가 없으면 `TEST_RESULT` 없이 끝난 자식(크래시 · 시한)을 가르지 못한다.
        StringBuilder<constant::buffer::kMax128> head;
        if ( _exitCode.has_value() )
            head.appendFormat( "[child exit %#, timed out %#]\n", *_exitCode, _bTimedOut );
        else
            head.appendFormat( "[child exit unknown, launched %#, timed out %#]\n", _bLaunched, _bTimedOut );
        string tail{ head.view() };
        tail += _output.substr( start );
        return tail;
    }

    ChildRunResult ChildRunResult::runChildRole( string_view roleName, string_view argument, Duration timeout )
    {
        ChildRunResult                    result;
        const TestCaseRegistration* const pRole = TestRunnerInternal::findChildRole( roleName );
        if ( pRole == nullptr )
        {
            StringBuilder<constant::buffer::kMax256> message;
            message.appendFormat( "no child role named %# is registered (declare it with SW_TEST_CHILD_ROLE)", roleName );
            TestRunner::reportFailure( message.view() );
            return result;
        }
        // 자식의 로그 파일은 이 케이스의 쓰기 폴더에 둔다 — 자식마다 `Logs` 에 파일이 쌓이지 않게.
        StringBuilder<constant::buffer::kMax256> roleArgument;
        roleArgument.appendFormat( "-test-child-role=%#", roleName );
        StringBuilder<constant::buffer::kMax256> logFileName;
        logFileName.appendFormat( "%#.child.log", TestRunnerInternal::toFileName( roleName ) );
        StringBuilder<constant::buffer::kMax1024> logFileArgument;
        logFileArgument.appendFormat( "-log-file=%#", TestRunner::makeScratchPath( logFileName.view() ).str() );
        vector<string> listArgument{ "-test", roleArgument.toString(), "-unattended", logFileArgument.toString(), TestRunnerInternal::makeChildModuleArgument( *pRole ) };
        if ( argument.empty() == false )
        {
            StringBuilder<constant::buffer::kMax1024> childArgument;
            childArgument.appendFormat( "-test-child-arg=%#", argument );
            listArgument.push_back( childArgument.toString() );
        }
        TestRunnerInternal::launchSelf( std::move( listArgument ), timeout, result );
        return result;
    }

    const TestCaseRegistration* TestRunnerInternal::findChildRole( string_view roleName )
    {
        Registry&          registry = getRegistry();
        scoped_lock<mutex> lock{ registry._mutex };
        for ( const TestCaseRegistration* pCase : registry._registration.getItems() )
        {
            if ( pCase->_bChildRole && roleName == pCase->_pName )
                return pCase;
        }
        return nullptr;
    }

    bool TestRunner::isCoreChildRole( string_view roleName )
    {
        const TestCaseRegistration* const pRole = TestRunnerInternal::findChildRole( roleName );
        if ( pRole == nullptr )
            return false;
        static constexpr string_view kCoreFolder = "/Core/";
        return TestRunnerInternal::toFilterPath( pRole->_location.file_name() ).compare( 0, kCoreFolder.size(), kCoreFolder ) == 0; // 앞머리로 본다 — Engine 에도 Core 폴더가 있다
    }

    string TestRunnerInternal::makeChildModuleArgument( const TestCaseRegistration& testCase )
    {
        StringBuilder<constant::buffer::kMax256> argument;
        argument.appendFormat( "-test-child-module=%#", sw::DynamicLibraryTestAccess::findImageNameContaining( testCase._location.file_name() ) );
        return argument.toString();
    }

    void TestRunnerInternal::launchSelf( vector<string> listArgument, Duration timeout, ChildRunResult& outResult )
    {
        ChildRunResult&        result  = outResult;
        const Process::Command command = Process::Command::at( FileUtil::getExecutablePath(), std::move( listArgument ) );
        Process::Params        params;
        params._workingFolder = FileUtil::getCurrentPath().str();
        Process process;
        result._bLaunched = process.launch( command, params );
        if ( result._bLaunched == false )
        {
            StringBuilder<constant::buffer::kMax1024> message;
            message.appendFormat( "could not launch the child %#", command.toCommandLine() );
            TestRunner::reportFailure( message.view() );
            return;
        }
        // 출력을 읽는 이 스레드는 자식이 말없이 멈추면 깨지 않는다 — 감시 스레드가 시한에 죽인다(`terminate` 는 다른 스레드가 읽는 중에도 안전한 계약).
        atomic<bool>   bTimedOut{ false };
        const Deadline deadline = Deadline::after( ClockReference::realTime(), timeout );
        thread         watchThread( ThreadTestAccess::getKey(), "TestWatchdog", [&process, &bTimedOut, deadline]( const StopToken& stopToken )
        {
            while ( stopToken.isStopRequested() == false )
            {
                if ( deadline.isExpired() )
                {
                    bTimedOut.store( true, std::memory_order_release );
                    (void)process.terminate( 1 );
                    return;
                }
                MonotonicClock::sleep( Duration::fromMilliseconds( 20 ) );
            }
        } );
        string         line;
        while ( process.readOutputLine( line ) )
        {
            result._output += line;
            result._output.push_back( '\n' );
        }
        const expected<int32> waited = process.waitForExit();
        if ( waited.has_value() )
        {
            result._exitCode = *waited;
        }
        else
        {
            StringBuilder<constant::buffer::kMax512> waitError;
            waitError.appendFormat( "[test runner] could not wait for the child: %#\n", waited.error() );
            result._output += waitError.view();
        }
        watchThread       = thread{};                                    // 정지를 요청하고 합류한다
        result._bTimedOut = bTimedOut.load( std::memory_order_acquire ); // 실패로 적지 않는다 — 시한에 죽이는 것을 보는 케이스도 있다. 죽은 자식은 종료 코드가 0 이 아니다
    }

    void TestRunnerInternal::runIsolated( const TestCaseRegistration& testCase, Duration timeout )
    {
        // 자식은 이 케이스 하나만 같은 판정 규칙으로 돈다(`--test-isolated-case`). 크래시 · 교착 · 강제 종료는 종료 코드로 이 케이스의 실패가 되고 부모 실행은 이어진다.
        StringBuilder<constant::buffer::kMax256> caseArgument;
        caseArgument.appendFormat( "-test-isolated-case=%#", testCase._pName );
        StringBuilder<constant::buffer::kMax256> logFileName;
        logFileName.appendFormat( "%#.isolated.log", toFileName( testCase._pName ) );
        StringBuilder<constant::buffer::kMax1024> logFileArgument;
        logFileArgument.appendFormat( "-log-file=%#", TestRunner::makeScratchPath( logFileName.view() ).str() );
        vector<string> listArgument{ "-test", caseArgument.toString(), "-unattended", logFileArgument.toString(), makeChildModuleArgument( testCase ) };
        // 스냅숏 기록 범위를 자식에 넘긴다 — 넘기지 않으면 격리 케이스의 스냅숏은 기록 실행에서도 쓰이지 않고 진다.
        BaselineWriteMode recording = BaselineWriteMode::Off;
        {
            CaseState&         state = getState();
            scoped_lock<mutex> lock{ state._mutex };
            recording = state._snapshotWriteMode;
        }
        if ( recording == BaselineWriteMode::Missing )
            listArgument.push_back( "-record-missing-snapshots" );
        else if ( recording == BaselineWriteMode::All )
            listArgument.push_back( "-update-snapshots" );
        ChildRunResult child;
        launchSelf( std::move( listArgument ), timeout, child );
        TestRunner::countAssertion();
        if ( child._bLaunched == false )
            return; // 띄우지 못한 까닭은 위에서 적었다
        if ( child._exitCode.has_value() && *child._exitCode == 0 )
            return;
        StringBuilder<constant::buffer::kMax256> textBuilder;
        textBuilder.appendFormat( "the isolated case %# (", child._bTimedOut ? "timed out and was killed" : "failed" );
        if ( child._exitCode.has_value() )
            textBuilder.appendFormat( "exit code %#", *child._exitCode );
        else
            textBuilder.append( "not waited for" );
        textBuilder.appendFormat( ") - child output:\n%#", child.getOutputTail( 20 ) );
        // 자식이 끝 줄(`TEST_RESULT=`)까지 갔으면 판정으로 진 것이고, 못 갔으면 죽은 것이다.
        const bool            bReachedResultLine = TestResultLine::findLast( child._output ).empty() == false;
        const TestFailureType type               = child._bTimedOut   ? &TestFailureTypes::_pTimeout
                                                 : bReachedResultLine ? &TestFailureTypes::_pAssertion
                                                                      : &TestFailureTypes::_pCrash;
        reportFailureOfType( testCase._location, textBuilder.toString(), type );
    }

    bool TestRunner::isRunningIsolated()
    {
        TestRunnerInternal::CaseState& state = TestRunnerInternal::getState();
        scoped_lock<mutex>             lock{ state._mutex };
        return state._bIsolatedRun;
    }

    MemoryProfiler* TestRunner::findRunMemoryProfiler()
    {
        TestRunnerInternal::CaseState& state = TestRunnerInternal::getState();
        scoped_lock<mutex>             lock{ state._mutex };
        return state._pMemoryProfiler;
    }

    string TestRunner::getChildRoleArgument()
    {
        TestRunnerInternal::CaseState& state      = TestRunnerInternal::getState();
        bool                           bChildRole = false;
        string                         argument;
        {
            scoped_lock<mutex> lock{ state._mutex };
            bChildRole = state._pCase != nullptr && state._pCase->_bChildRole;
            argument   = state._childArgument;
        }
        if ( bChildRole == false )
            TestRunner::reportFailure( "getChildRoleArgument is only valid inside a child role (SW_TEST_CHILD_ROLE)" );
        return argument;
    }

    bool TestRunner::checkConditionWithMessage( bool bPassed, const utf8* pExpression, string_view message, source_location location )
    {
        TestRunner::countAssertion();
        if ( bPassed == false )
        {
            StringBuilder<constant::buffer::kMax1024> failure;
            failure.appendFormat( "%# — %#", pExpression, message );
            TestRunner::reportFailure( failure.view(), location );
        }
        return bPassed;
    }

    bool TestRunner::checkCondition( bool bPassed, const utf8* pExpression, source_location location )
    {
        TestRunner::countAssertion();
        if ( bPassed == false )
            TestRunner::reportFailure( pExpression, location );
        return bPassed;
    }

    string TestRunner::findFilterError( string_view filter )
    {
        string error;
        TestRunnerInternal::forEachPattern( filter, [&error]( string_view pattern, [[maybe_unused]] bool bExclude )
        {
            if ( error.empty() == false )
                return;
            const bool bTag      = pattern.size() >= 2 && pattern.front() == '[' && pattern.back() == ']';
            const auto isAllowed = [bTag]( utf8 character )
            { return bTag ? TestRunnerInternal::isNamePatternCharacter( character ) || character == '-' : TestRunnerInternal::isNamePatternCharacter( character ); };
            const string_view body = bTag ? pattern.substr( 1, pattern.size() - 2 ) : pattern;
            if ( body.empty() || VectorUtil::allOf( body, isAllowed ) == false )
            {
                StringBuilder<constant::buffer::kMax256> errorBuilder;
                errorBuilder.appendFormat( "--test-filter: '%#' is not a case pattern (name characters . * ? / or [tag], a leading - excludes) - separate patterns with a comma", pattern );
                error = errorBuilder.toString();
            }
        } );
        return error;
    }

    vector<string> TestRunner::findUnmatchedPatterns( string_view filter )
    {
        vector<string>                listUnmatched;
        TestRunnerInternal::Registry& registry = TestRunnerInternal::getRegistry();
        scoped_lock<mutex>            lock{ registry._mutex };
        TestRunnerInternal::forEachPattern( filter, [&]( string_view pattern, bool bExclude )
        {
            if ( bExclude )
                return; // 빼기 패턴은 맞는 케이스가 없어도 된다(뺄 것이 없을 뿐이다)
            const vector<const TestCaseRegistration*>& listCase = registry._registration.getItems();
            const bool                                 bMatched = ContainerUtil::containsIf( listCase, [pattern]( const TestCaseRegistration* pCase )
            { return pCase->_bChildRole == false && matchesFilter( pattern, pCase->_pName, pCase->_params._pTags ); } );
            if ( bMatched == false )
                listUnmatched.emplace_back( pattern );
        } );
        return listUnmatched;
    }

    bool TestRunner::matchesFilter( string_view filter, string_view name, string_view tags )
    {
        const auto matchesPattern = [name, tags]( string_view pattern )
        {
            const bool bTagPattern = pattern.size() >= 2 && pattern.front() == '[' && pattern.back() == ']';
            if ( bTagPattern )
            {
                const string_view tag = pattern.substr( 1, pattern.size() - 2 );
                for ( const string_view word : StringUtil::split( tags, " ", { ._bTrim = true, ._bDropEmpty = true } ) )
                {
                    if ( word == tag )
                        return true;
                }
                return false;
            }
            return StringUtil::matchesWildcard( pattern, name );
        };
        // 쉼표로 가른 패턴 — 앞에 `-` 가 붙은 것은 빼기다. 더하기 패턴이 하나도 없으면 모두를 더한 것으로 본다.
        bool bIncluded    = false;
        bool bExcluded    = false;
        bool bHasPositive = false;
        TestRunnerInternal::forEachPattern( filter, [&]( string_view pattern, bool bExclude )
        {
            if ( bExclude )
            {
                bExcluded = bExcluded || matchesPattern( pattern );
                return;
            }
            bHasPositive = true;
            bIncluded    = bIncluded || matchesPattern( pattern );
        } );
        if ( bExcluded )
            return false;
        return bHasPositive ? bIncluded : true;
    }

    bool TestRunner::parseShard( string_view text, uint32& outIndex, uint32& outCount )
    {
        const size_t slash    = text.find( '/' );
        int64        index    = -1;
        int64        count    = 0;
        const bool   bParsed  = slash != string_view::npos && StringUtil::parseInt64( text.substr( 0, slash ), index ) && StringUtil::parseInt64( text.substr( slash + 1 ), count );
        const bool   bInRange = bParsed && count >= 1 && 0 <= index && index < count;
        if ( bInRange == false )
            return false;
        outIndex = static_cast<uint32>( index );
        outCount = static_cast<uint32>( count );
        return true;
    }

    uint32 TestRunner::getShardOf( string_view name, uint32 shardCount )
    {
        const uint32 hash = Hash::compute<HashAlgorithm::FNV1a32>( name, TextCase::Exact );
        return shardCount <= 1 ? 0 : hash % shardCount;
    }

    vector<string> TestRunner::collectCaseNamesOutside( std::initializer_list<string_view> listFolder )
    {
        vector<string>                listName;
        TestRunnerInternal::Registry& registry = TestRunnerInternal::getRegistry();
        {
            scoped_lock<mutex> lock{ registry._mutex };
            for ( const TestCaseRegistration* pCase : registry._registration.getItems() )
            {
                const string file      = TestRunnerInternal::toFilterPath( pCase->_location.file_name() );
                const bool   bExcluded = ContainerUtil::containsIf( listFolder, [&file]( string_view folder )
                { return file.find( TestRunnerInternal::toFilterFolder( folder ) ) != string::npos; } );
                if ( pCase->_bChildRole == false && bExcluded == false )
                    listName.emplace_back( pCase->_pName );
            }
        }
        VectorUtil::sort( listName );
        return listName;
    }

    vector<string> TestRunner::collectMatchingCaseNames( string_view filter, string_view sourceFolder )
    {
        vector<string>                listName;
        const string                  folder{ sourceFolder };
        TestRunnerInternal::Registry& registry = TestRunnerInternal::getRegistry();
        {
            scoped_lock<mutex> lock{ registry._mutex };
            for ( const TestCaseRegistration* pCase : registry._registration.getItems() )
            {
                const bool bListed = pCase->_bChildRole == false && matchesFilter( filter, pCase->_pName, pCase->_params._pTags ) && TestRunnerInternal::isInSourceFolder( pCase->_location.file_name(), folder );
                if ( bListed )
                    listName.emplace_back( pCase->_pName );
            }
        }
        VectorUtil::sort( listName );
        return listName;
    }

    vector<string> TestRunner::collectCaseNames()
    {
        vector<string>                listName;
        TestRunnerInternal::Registry& registry = TestRunnerInternal::getRegistry();
        {
            scoped_lock<mutex> lock{ registry._mutex };
            for ( const TestCaseRegistration* pCase : registry._registration.getItems() )
            {
                if ( pCase->_bChildRole == false )
                    listName.emplace_back( pCase->_pName );
            }
        }
        VectorUtil::sort( listName );
        return listName;
    }

    bool TestRunner::run( const TestRunParams& params, vector<string>* pOutListFailure )
    {
        using Internal          = TestRunnerInternal;
        const bool bChildRun    = params._childRole.empty() == false;
        const bool bIsolatedRun = params._isolatedCase.empty() == false; // 부모가 격리 케이스 하나를 돌리라고 띄운 자식
        // 시작 때 겹친 정적 등록(케이스 · 감시 값 · 단계 …)이 있으면 돌지 않는다 — 뒤의 등록이 조용히 빠진 채 도는 실행은 통과해도 그 등록을 본 적이 없다.
        const vector<string> listRejected = RegistrationListBase::collectRejectedStaticRegistrations();
        if ( listRejected.empty() == false )
        {
            for ( const string& line : listRejected )
            {
                StringBuilder<constant::buffer::kMax512> output;
                output.appendFormat( "[ LOAD ERROR ] %#", line );
                Internal::writeLine( output.view() );
            }
            Internal::writeLine( "[ LOAD ERROR ] a static registration was rejected at startup - rename one of the two (both sites are above)" );
            Internal::writeResultLine( "LOAD_ERROR", 0, 0, 0 );
            return false;
        }
        // 거르개 문법 — 쉼표 밖의 구분자(`:` · `;` · 공백)는 "맞는 케이스 없음" 과 같은 길로 새지 않고 인자 오류다.
        const bool   bFiltered   = bChildRun == false && bIsolatedRun == false;
        const string filterError = bFiltered ? findFilterError( params._filter ) : string{};
        if ( filterError.empty() == false )
        {
            StringBuilder<constant::buffer::kMax512> output;
            output.appendFormat( "[ ARGUMENT ] %#", filterError );
            Internal::writeLine( output.view() );
            Internal::writeResultLine( "ARGUMENT_ERROR", 0, 0, 0 );
            return false;
        }
        // 더하기 패턴마다 등록된 케이스 하나는 맞아야 한다(샤드 · 폴더로 거르기 전) — `A.*,Typo.*` 가 A 만 돌고 통과하지 않게.
        const vector<string>                listUnmatched = bFiltered ? findUnmatchedPatterns( params._filter ) : vector<string>{};
        vector<const TestCaseRegistration*> listCase;
        {
            Internal::Registry& registry = Internal::getRegistry();
            scoped_lock<mutex>  lock{ registry._mutex };
            for ( const TestCaseRegistration* pCase : registry._registration.getItems() )
            {
                // 자식 실행은 그 역할 하나만, 평소 실행은 자식 역할을 빼고 고른다.
                const bool bSelected = bChildRun    ? ( pCase->_bChildRole && params._childRole == pCase->_pName )
                                     : bIsolatedRun ? ( pCase->_bChildRole == false && params._isolatedCase == pCase->_pName )
                                                    : ( pCase->_bChildRole == false && matchesFilter( params._filter, pCase->_pName, pCase->_params._pTags ) &&
                                                        getShardOf( pCase->_pName, params._shardCount ) == params._shardIndex &&
                                                        Internal::isInSourceFolder( pCase->_location.file_name(), params._sourceFolder ) );
                if ( bSelected )
                    listCase.push_back( pCase );
            }
        }
        if ( bChildRun && listCase.empty() )
        {
            StringBuilder<constant::buffer::kMax256> output;
            output.appendFormat( "[  NO TESTS ] no child role (SW_TEST_CHILD_ROLE) is named '%#'", params._childRole );
            Internal::writeLine( output.view() );
            Internal::writeResultLine( "NO_TESTS", 0, 0, 0 );
            return false;
        }
        if ( bIsolatedRun && listCase.empty() )
        {
            StringBuilder<constant::buffer::kMax256> output;
            output.appendFormat( "[  NO TESTS ] no case is named '%#' for --test-isolated-case", params._isolatedCase );
            Internal::writeLine( output.view() );
            Internal::writeResultLine( "NO_TESTS", 0, 0, 0 );
            return false;
        }
        // 이름 순으로 놓은 뒤 섞는다 — 등록 순서(링크 순서)에 기대지 않고, 씨앗이 같으면 어느 빌드에서나 같은 순서다.
        VectorUtil::sort( listCase, []( const TestCaseRegistration* pA, const TestCaseRegistration* pB )
        { return StringUtil::compare( pA->_pName, pB->_pName ) < 0; } );
        if ( params._bListOnly )
        {
            for ( const TestCaseRegistration* pCase : listCase )
            {
                Internal::writeLine( pCase->_pName );
            }
            return true;
        }
        for ( const string& pattern : listUnmatched )
        {
            StringBuilder<constant::buffer::kMax256> output;
            output.appendFormat( "[  NO TESTS ] the pattern '%#' matches no registered case - a typo runs nothing", pattern );
            Internal::writeLine( output.view() );
        }
        // 비활성 케이스는 돌지 않고 까닭과 함께 센다(지우지 않고 끈 자리가 보고에 남는다).
        vector<const TestCaseRegistration*> listDisabled;
        if ( params._bRunDisabled == false )
        {
            const auto isDisabled = []( const TestCaseRegistration* pCase )
            { return pCase->_params._pDisabledReason != nullptr; };
            std::copy_if( listCase.begin(), listCase.end(), std::back_inserter( listDisabled ), isDisabled );
            VectorUtil::removeIf( listCase, isDisabled );
        }
        for ( const TestCaseRegistration* pCase : listDisabled )
        {
            StringBuilder<constant::buffer::kMax256> output;
            output.appendFormat( "[ DISABLED ] %# - %#", pCase->_pName, pCase->_params._pDisabledReason );
            Internal::writeLine( output.view() );
        }
        // 빈 샤드는 실패가 아니다 — 케이스가 몫보다 적으면 빈 몫이 생긴다. 빈 거르개는 실패다.
        if ( listCase.empty() && params._shardCount <= 1 )
        {
            StringBuilder<constant::buffer::kMax256> output;
            output.appendFormat( "[  NO TESTS ] no case matches the filter '%#' - an empty run is not a pass", params._filter );
            Internal::writeLine( output.view() );
            Internal::writeResultLine( "NO_TESTS", 0, 0, 0 );
            return false;
        }

        const uint32 baseSeed = Internal::pickSeed( params._seed );
        // 쓰기 폴더는 이 실행만의 이름이다(`<프로세스 id>-<시작 시각 ns>`) — Windows 가 프로세스 id 를 다시 써도 옛 실행의 폴더를 이어 쓰지 않는다.
        // 미리 만들지 않는다: 케이스가 처음 쓸 때 만든다(`TestRunner::makeScratchPath`). 그래서 쓰기 폴더를 안 쓰고 끝나는 실행(일부러 멈추는 자식 프로세스)이 빈 폴더를 남기지 않는다.
        const optional<AbsolutePath> baseRoot = params._scratchRoot.empty() ? optional<AbsolutePath>{ ProcessRoots::get()._output.join( constant::path::kOutputFolders._pTest ) } : AbsolutePath::tryMake( params._scratchRoot );
        if ( baseRoot.has_value() == false )
        {
            Internal::writeLine( "[  ERROR   ] the scratch folder cannot be made absolute - no case runs" );
            Internal::writeResultLine( "FAILED", 0, 0, 0 );
            return false;
        }
        StringBuilder<constant::buffer::kMax64> runName;
        runName.appendFormat( "%#-%#", Process::getCurrentProcessID(), MonotonicClock::now().count() );
        const AbsolutePath                 scratchRoot = baseRoot->join( runName.view() );
        TestRunnerInternal::ActiveRunState runState; // 리스너보다 먼저 서고 늦게 사라진다
        Subscription                       logListener = Logger::registerGlobalListener( SW_DELEGATE_FUNCTION( LogWrittenDelegate, &Internal::onLogWritten ) );
        thread                             watchThread;
        if ( Process::isDebuggerPresent() == false )
            watchThread = thread( ThreadTestAccess::getKey(), "TestWatchdog", &Internal::watchCaseDeadline );
        const uint32 repeatCount  = ( bChildRun || bIsolatedRun ) ? 1u : MathUtil::max( params._repeatCount, 1u );
        uint32       failedCount  = 0;
        uint32       skippedCount = 0;
        uint32       ranCount     = 0;
        uint32       arrTypeCount[TestFailureTypeRows::kCount]{}; // 종류별 진 케이스 수(보고의 `failureTypes`, 자리는 `TestFailureTypes` 줄 번호)
        /** @brief 보고 항목 하나(케이스 한 번)입니다. 머리(수 · 시간)를 먼저 써야 해서 끝까지 모은다. */
        struct CaseRecord
        {
            const TestCaseRegistration* _pCase;
            vector<string>              _listFailure;
            string                      _skipReason;
            int64                       _milliseconds;
            uint32                      _round;
            Internal::TestFailureType   _failureType;
            uint8                       _bIsolated : 1;
            uint8                       _bPassed   : 1;
            uint8                       _bSkipped  : 1;
        };
        vector<CaseRecord>  listCaseRecord;
        Internal::Watchdog& runWatchdog = Internal::getWatchdog();
        runWatchdog._ranCount.store( 0, std::memory_order_relaxed );
        runWatchdog._failedCount.store( 0, std::memory_order_relaxed );
        runWatchdog._skippedCount.store( 0, std::memory_order_relaxed );
        vector<string>             listUpdatedSnapshot;
        const MonotonicNanoseconds runStart = MonotonicClock::now();
        utf8                       arrBuffer[constant::buffer::kMax1024];

        formatstring( arrBuffer, constant::buffer::kMax1024, "[==========] %# of %# registered case(s), seed %# (repeat with --test-seed=%#), %# round(s), shard %#/%#",
                      static_cast<uint32>( listCase.size() ), static_cast<uint32>( collectCaseNames().size() ), baseSeed, baseSeed, repeatCount, params._shardIndex,
                      params._shardCount );
        Internal::writeLine( arrBuffer );
        for ( uint32 roundIndex = 0; roundIndex < repeatCount; ++roundIndex )
        {
            vector<const TestCaseRegistration*> listRound = listCase;
            // std::shuffle 은 표준 라이브러리마다 순서가 달라 쓰지 않는다. 판마다 씨앗을 섞어 내므로 `씨앗 + 판` 이 0 이 되는 끝값에서도 수열이 멈추지 않는다.
            DeterministicRandom32 roundRandom{ DeterministicRandom32::deriveSeed( baseSeed, roundIndex ) };
            roundRandom.shuffle( listRound );
            fixed_string<constant::buffer::kMax16> roundFolder;
            formatstring( roundFolder, "%#", roundIndex );
            for ( const TestCaseRegistration* pCase : listRound )
            {
                TestRunnerInternal::CaseState& state = TestRunnerInternal::getState();
                {
                    scoped_lock<mutex> lock{ state._mutex };
                    state._pCase = pCase;
                    state._listExpectedLog.clear();
                    state._listUndeclaredLogID.clear();
                    state._listFailure.clear();
                    state._firstFailureType = &TestFailureTypes::_pAssertion;
                    state._listUpdatedSnapshot.clear();
                    state._skipReason.clear();
                    state._assertionCount    = 0;
                    state._snapshotWriteMode = params._snapshotWriteMode;
                    state._pMemoryProfiler   = params._pMemoryProfiler;
                    state._scratchFolder     = scratchRoot.join( Internal::toFileName( pCase->_pName ) ).join( roundFolder.view() );
                    state._childArgument     = params._childArgument;
                    state._bIsolatedRun      = bIsolatedRun;
                    state._bActive           = SW_TRUE;
                }
                sw::LogOnceTestAccess::clearClaims(); // 한 번만 알리는 로그(`LogOnce`)도 케이스마다 처음이다 — 앞 케이스 · 앞 회차가 알렸다고 기대 로그가 사라지지 않게
                formatstring( arrBuffer, constant::buffer::kMax1024, "%#%#", test::kCaseRunLinePrefix, pCase->_pName );
                Internal::writeLine( arrBuffer );
                if ( params._pCrashHandler != nullptr )
                    params._pCrashHandler->setContextValue( &sw::CrashContextKeys::_pTestCase, pCase->_pName ); // 크래시 보고에 어느 케이스였는지 남는다
                const Duration timeout  = pCase->_params._timeout > Duration::zero() ? pCase->_params._timeout : kDefaultCaseTimeout;
                const bool     bIsolate = pCase->_params._bIsolated && bIsolatedRun == false;
                // 격리 케이스의 부모는 자식 기동(Debug 에서 몇 초)까지 기다린다 — 자식 시한은 케이스 시한이고 부모 시한은 그 두 배에 기동 몫을 더한다.
                constexpr int64    kIsolatedTimeoutScale  = 2;
                constexpr Duration kChildStartupAllowance = Duration::fromSeconds( 60 );
                const Duration     parentTimeout          = bIsolate ? timeout * kIsolatedTimeoutScale + kChildStartupAllowance : timeout;
                if ( params._onCaseBegin.isBound() )
                    params._onCaseBegin();
                const int64                timeoutNanos = parentTimeout.toNanoseconds();
                const MonotonicNanoseconds caseStart    = MonotonicClock::now();
                Internal::Watchdog&        watchdog     = Internal::getWatchdog();
                watchdog._pCaseName.store( pCase->_pName, std::memory_order_release );
                watchdog._timeoutMilliseconds.store( timeoutNanos / constant::time::kNanosecondsPerMillisecond, std::memory_order_release );
                // 단계형 케이스는 벽시계 시한 대신 단계 수(`kMaxTestStepCount`)로 끊는다. 호스트가 멈추기를 기다리는 프레임은 길이를 어림할 수 없다.
                const bool bStepped = pCase->_pfnRunStepped != nullptr;
                watchdog._deadlineNanoseconds.store( bStepped ? 0 : ( caseStart + Duration::fromNanoseconds( timeoutNanos ) ).count(), std::memory_order_release ); // 원자 칸이라 정수로 둔다(0 = 보는 케이스 없음)
                uint32 stepCount = 0;
                if ( bIsolate )
                    Internal::runIsolated( *pCase, timeout );
                else
                    stepCount = Internal::runBody( *pCase, params._hostFrameDispatcher );
                vector<string> listLeak;
                if ( params._onCaseEnd.isBound() )
                    params._onCaseEnd( listLeak ); // 감시 · 로그 모으기 안이다 — 흘린 비동기 일의 로그 · 멈춤도 이 케이스의 것이다
                watchdog._deadlineNanoseconds.store( 0, std::memory_order_release );
                const int64 caseMilliseconds = ( MonotonicClock::now() - caseStart ).toMilliseconds();

                struct LateFailure
                {
                    string                    _text;
                    Internal::TestFailureType _type;
                };
                vector<LateFailure> listLateFailure;
                string              skipReason;
                {
                    scoped_lock<mutex> lock{ state._mutex };
                    state._bActive = SW_FALSE;
                    skipReason     = state._skipReason;
                    // 건너뛴 케이스는 돌지 않은 것이다 — 단언 0 건 · 나오지 않은 기대 로그를 묻지 않는다(건너뜀이 곧 판정이다).
                    if ( skipReason.empty() && state._assertionCount == 0 )
                        listLateFailure.push_back( LateFailure{ Internal::makeFailureLine( pCase->_location, "the case made no assertion - a case that checks nothing is not a pass" ), &TestFailureTypes::_pNoAssertion } );
                    for ( const TestRunnerInternal::ExpectedLog& expected : state._listExpectedLog )
                    {
                        if ( expected._seenCount == 0 && skipReason.empty() )
                        {
                            StringBuilder<constant::buffer::kMax512> textBuilder;
                            textBuilder.appendFormat( "expected log [id:%#] never appeared", expected._id );
                            if ( expected._bDeclaredAfterLog )
                                textBuilder.append( " after the declaration - the log came before SW_EXPECT_LOG, move the declaration before the call that writes the log" );
                            listLateFailure.push_back( LateFailure{ Internal::makeFailureLine( expected._location, textBuilder.view() ), &TestFailureTypes::_pExpectedLogMissing } );
                        }
                    }
                }
                for ( const string& leak : listLeak )
                {
                    StringBuilder<constant::buffer::kMax256> leakText;
                    leakText.appendFormat( "the case left process state behind - %#", leak );
                    listLateFailure.push_back( LateFailure{ Internal::makeFailureLine( pCase->_location, leakText.view() ), &TestFailureTypes::_pStateLeak } );
                }
                for ( LateFailure& failure : listLateFailure )
                {
                    Internal::addFailure( std::move( failure._text ), failure._type );
                }

                vector<string>            listFailure;
                Internal::TestFailureType failureType = &TestFailureTypes::_pAssertion;
                {
                    scoped_lock<mutex> lock{ state._mutex };
                    listFailure = state._listFailure;
                    failureType = state._firstFailureType;
                    listUpdatedSnapshot.insert( listUpdatedSnapshot.end(), state._listUpdatedSnapshot.begin(), state._listUpdatedSnapshot.end() );
                    state._pCase = nullptr;
                }
                // 건너뛰기 전에 진 단언이 있으면 실패다 — 건너뜀이 실패를 가리지 않는다.
                const bool bSkipped = skipReason.empty() == false && listFailure.empty();
                const bool bPassed  = listFailure.empty() && bSkipped == false;
                if ( params._onCaseResult.isBound() )
                    params._onCaseResult( TestRunParams::CaseResult{ pCase->_pName, listFailure.empty() ? string_view{} : string_view( listFailure.front() ), stepCount, bPassed, bSkipped } );
                for ( const string& failure : listFailure )
                {
                    if ( pOutListFailure != nullptr )
                    {
                        StringBuilder<constant::buffer::kMax1024> failureLine;
                        failureLine.appendFormat( "%#: %#", pCase->_pName, failure );
                        pOutListFailure->push_back( failureLine.toString() );
                    }
                }
                ++ranCount;
                if ( bSkipped )
                {
                    ++skippedCount;
                }
                else if ( bPassed == false )
                {
                    ++failedCount;
                    ++arrTypeCount[TestFailureTypeRows::getIndex( kTestFailureTypes, failureType )];
                }
                runWatchdog._ranCount.store( ranCount, std::memory_order_relaxed );
                runWatchdog._failedCount.store( failedCount, std::memory_order_relaxed );
                runWatchdog._skippedCount.store( skippedCount, std::memory_order_relaxed );
                if ( bSkipped )
                    formatstring( arrBuffer, constant::buffer::kMax1024, "%#%# (%# ms) - %#", test::kCaseSkippedLinePrefix, pCase->_pName, caseMilliseconds, skipReason.c_str() );
                else
                    formatstring( arrBuffer, constant::buffer::kMax1024, "%#%# (%# ms)", bPassed ? test::kCasePassedLinePrefix : test::kCaseFailedLinePrefix, pCase->_pName, caseMilliseconds );
                Internal::writeLine( arrBuffer );

                listCaseRecord.push_back( CaseRecord{ pCase, std::move( listFailure ), bSkipped ? std::move( skipReason ) : string{}, caseMilliseconds, roundIndex, failureType,
                                                      bIsolate ? SW_TRUE : SW_FALSE, bPassed ? SW_TRUE : SW_FALSE, bSkipped ? SW_TRUE : SW_FALSE } );
            }
        }
        logListener.reset();
        watchThread = thread{}; // 감시를 세우고 합류한다
        if ( params._pCrashHandler != nullptr )
            params._pCrashHandler->setContextValue( &sw::CrashContextKeys::_pTestCase, "" );

        const int64 runMilliseconds = ( MonotonicClock::now() - runStart ).toMilliseconds();
        formatstring( arrBuffer, constant::buffer::kMax1024, "[==========] %# case run(s) (%# ms), %# passed, %# failed, %# skipped, seed %#", ranCount, runMilliseconds,
                      ranCount - failedCount - skippedCount, failedCount, skippedCount, baseSeed );
        Internal::writeLine( arrBuffer );
        {
            TestRunnerInternal::CaseState& state = TestRunnerInternal::getState();
            scoped_lock<mutex>             lock{ state._mutex };
            formatstring( arrBuffer, constant::buffer::kMax1024, "%#%# error log line(s) declared with SW_EXPECT_LOG", test::kDeclaredErrorLinesPrefix, state._declaredErrorLineCount );
        }
        Internal::writeLine( arrBuffer );
        for ( const string& path : listUpdatedSnapshot )
        {
            formatstring( arrBuffer, constant::buffer::kMax1024, "[ SNAPSHOT ] updated %#", path );
            Internal::writeLine( arrBuffer );
        }

        // 모두 통과한 실행의 쓰기 폴더는 지운다 — 남기면 실행마다 쌓였다(`Test` 아래 수백 개). 실패한 실행은 들여다보도록 남기고 보고도 그 안에 쓴다(언리얼 자동화의 실패 산출물).
        // 보고 경로를 준 실행(`--test-report`)은 늘 그 경로에 쓴다.
        const bool bKeepScratch = failedCount > 0 || listUnmatched.empty() == false;
        if ( bKeepScratch == false && FileUtil::removeFolder( scratchRoot ).has_value() == false )
        {
            formatstring( arrBuffer, constant::buffer::kMax1024, "[ WARNING  ] the scratch folder could not be removed: %#", scratchRoot.str() );
            Internal::writeLine( arrBuffer );
        }
        const AbsolutePath reportPath = params._reportPath.empty() == false ? params._reportPath : bKeepScratch ? scratchRoot.join( "report.json" )
                                                                                                                : AbsolutePath{};
        if ( reportPath.empty() == false )
        {
            string                                  report;
            JSONWriter                              writer{ report, 2 };
            TestReportWriter                        reportWriter{ writer, &TestReportTypes::_pUnitTest };
            StringBuilder<constant::buffer::kMax64> shardText;
            shardText.appendFormat( "%#/%#", params._shardIndex, params._shardCount );
            writer.key( AutomationReportKey::kSeed );
            writer.valueUint( baseSeed );
            writer.key( AutomationReportKey::kFilter );
            writer.valueString( params._filter );
            writer.key( AutomationReportKey::kSelectedCount );
            writer.valueUint( listCase.size() );
            writer.key( AutomationReportKey::kRunCount );
            writer.valueUint( ranCount );
            writer.key( AutomationReportKey::kFailedCount );
            writer.valueUint( failedCount );
            writer.key( AutomationReportKey::kSkippedCount );
            writer.valueUint( skippedCount );
            writer.key( AutomationReportKey::kMilliseconds );
            writer.valueInt( runMilliseconds );
            writer.key( AutomationReportKey::kShard );
            writer.valueString( shardText.view() );
            writer.key( AutomationReportKey::kDisabled );
            writer.beginArray();
            for ( const TestCaseRegistration* pDisabled : listDisabled )
            {
                writer.beginObject();
                writer.key( AutomationReportKey::kName );
                writer.valueString( pDisabled->_pName );
                writer.key( AutomationReportKey::kReason );
                writer.valueString( pDisabled->_params._pDisabledReason );
                writer.endObject();
            }
            writer.endArray();
            writer.key( AutomationReportKey::kUnmatchedPatterns );
            writer.beginArray();
            for ( const string& pattern : listUnmatched )
            {
                writer.valueString( pattern );
            }
            writer.endArray();
            writer.key( AutomationReportKey::kFailureTypes );
            writer.beginObject();
            const span<const utf8* const> listTypeName = TestFailureTypeRows::view( kTestFailureTypes );
            for ( size_t typeIndex = 0; typeIndex < listTypeName.size(); ++typeIndex )
            {
                writer.key( listTypeName[typeIndex] );
                writer.valueUint( arrTypeCount[typeIndex] );
            }
            writer.endObject();
            writer.key( AutomationReportKey::kUpdatedSnapshots );
            writer.beginArray();
            for ( const string& path : listUpdatedSnapshot )
            {
                writer.valueString( path );
            }
            writer.endArray();
            reportWriter.beginItems();
            for ( const CaseRecord& record : listCaseRecord )
            {
                const bool bFailed = record._bPassed == SW_FALSE && record._bSkipped == SW_FALSE;
                reportWriter.beginItem( TestReportWriter::Item{ record._pCase->_pName, record._bSkipped ? "Skipped" : record._bPassed ? "Passed"
                                                                                                                                      : "Failed",
                                                                bFailed ? Internal::getFailureTypeName( record._failureType ) : "", record._skipReason,
                                                                static_cast<uint64>( record._milliseconds ), &record._listFailure } );
                writer.key( AutomationReportKey::kFile );
                writer.valueString( record._pCase->_location.file_name() );
                writer.key( AutomationReportKey::kLine );
                writer.valueInt( record._pCase->_location.line() );
                writer.key( AutomationReportKey::kRound );
                writer.valueUint( record._round );
                writer.key( AutomationReportKey::kIsolated );
                writer.valueBool( record._bIsolated != SW_FALSE );
                reportWriter.endItem();
            }
            reportWriter.finish();
            SW_ASSERT( writer.isComplete() );
            report += '\n';
            if ( FileUtil::writeFile( reportPath, report ).has_value() == false )
            {
                formatstring( arrBuffer, constant::buffer::kMax1024, "[  FAILED  ] could not write the test report %#", reportPath.str() );
                Internal::writeLine( arrBuffer );
                Internal::writeResultLine( "FAILED", ranCount, failedCount, skippedCount );
                return false;
            }
            formatstring( arrBuffer, constant::buffer::kMax1024, "[  REPORT  ] %#", reportPath.str() );
            Internal::writeLine( arrBuffer );
        }
        // 안 맞는 패턴은 돈 케이스가 모두 통과해도 실패다 — 끝 줄에 그 사실을 다시 적는다.
        for ( const string& pattern : listUnmatched )
        {
            formatstring( arrBuffer, constant::buffer::kMax1024, "[  FAILED  ] the pattern '%#' matched no registered case", pattern );
            Internal::writeLine( arrBuffer );
        }
        const bool bPassedRun = failedCount == 0 && listUnmatched.empty();
        Internal::writeResultLine( bPassedRun ? "PASSED" : "FAILED", ranCount, failedCount, skippedCount );
        return bPassedRun;
    }

    TestStepContext::TestStepContext( source_location location )
        : _listState{}
        , _location{ location }
        , _stepIndex{ 0 }
    {
    }

    bool TestStepContext::expect( bool bCondition, const utf8* pWhat )
    {
        StringBuilder<constant::buffer::kMax32> stepText;
        stepText.appendFormat( "step %#", _stepIndex );
        return TestRunner::checkConditionWithMessage( bCondition, pWhat != nullptr ? pWhat : "expectation failed", stepText.view(), _location );
    }

    TestStepContext* TestStepContext::findRunningStepContext()
    {
        TestRunnerInternal::CaseState* const pState = TestRunnerInternal::s_pActiveState.load( std::memory_order_acquire );
        if ( pState == nullptr )
            return nullptr;
        scoped_lock<mutex> lock{ pState->_mutex };
        return pState->_pStepContext;
    }
} // namespace sw::test
