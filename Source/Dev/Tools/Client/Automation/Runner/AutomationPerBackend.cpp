#include "pch.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationPerBackend.h"

#include "Core/Base/Duration.h"
#include "Core/Base/PlatformOSHeaders.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/Concurrency/thread.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/File/UserDataPath.h"
#include "Core/Math/MathUtil.h"
#include "Core/Process/Process.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Serialization/JSONWriter.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/IClock.h"
#include "Core/Time/MonotonicClock.h"
#include "Core/Time/WallClock.h"

#include "Dev/Engine/Automation/AutomationScenario.h"
#include "Dev/Engine/Automation/AutomationTimeLimits.h"
#include "Dev/Engine/Automation/AutomationWatchRegistration.h"
#include "Dev/Engine/Automation/AutomationWatchRegistry.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationExitCode.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationRunner.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationScenarioChain.h"
#include "Dev/Tools/Client/Automation/Scenario/AutomationUserDataRoot.h"
#include "Dev/Tools/DevToolsArguments.h"
#include "Dev/Tools/DevToolsThreadAccess.h"

#include "Engine/Base/PathRemoval.h"
#include "Engine/CoreSubsystems/EngineDevArguments.h"
#include "Engine/Graphics/RHI/RHIBackendInfo.h"
#include "Engine/Graphics/RHI/RHIInitResult.h"
#include "Engine/Serialization/JSON/JSONDocument.h"

#include "sw/config/AutomationReportKeys.gen.h"

#include "Framework/TestReportWriter.h"
#include "Framework/TestResultLine.h"

#if defined( SW_PLATFORM_WINDOWS )
    #include "Core/Base/Windows/ScopedWindowsHandle.h"
    #include "Core/String/fixed_string.h"
    #include "Core/String/formatString.h"

    #include <DbgHelp.h>
#elif defined( SW_PLATFORM_WEB )
// 웹은 자식이 없어 OS 헤더가 필요 없다
#elif defined( SW_PLATFORM_POSIX )
    #include <signal.h>
#else
    #error "Unsupported platform"
#endif

namespace sw
{
    namespace
    {
        struct AutomationPerBackendInternal
        {
            static constexpr uint32      kTileColumnCount  = 2;            ///< 자식 창 바둑판의 열 수 — 백엔드 넷이면 2×2
            static constexpr const utf8* kKillDumpFileName = "killed.dmp"; ///< 시한에 걸린 자식을 죽이기 전 덤프(자식의 실행 뿌리 아래 — `requestChildDump`)
            /** @brief 자식 로그가 자랐는지 다시 보는 간격입니다(`observeProgress`). 파일이 자란 것을 알리는 사건이 없어 표본으로 본다 — 정지 시한이 이만큼 늦게 걸릴 수 있다. */
            static constexpr Duration kProgressSampleInterval = Duration::fromSeconds( 1 );
            static_assert( kProgressSampleInterval * 2 <= ScopedProgressReport::kInterval, "로그 크기 표본 간격은 진행 줄 간격보다 훨씬 짧아야 한다" );

            /**
             * @brief 죽이기 전에 자식 @p child 의 모든 스레드 스택을 남깁니다 — 멈춘 자식을 시한으로 죽이는 부모가 부른다(언리얼 Gauntlet 의 시한 덤프 자리). 부르는 곳이 여기 하나라 Core 의 `Process` 가 아니라 이 개발 도구가 갖는다.
             * @details Windows 는 자식 핸들로 미니덤프(모든 스레드의 스택 · 스레드 정보)를 @p dumpPath 에 쓴다 — 쓰는 동안 자식의 스레드가 멈추고 다 쓰면 다시 돈다.
             *          POSIX 는 살아 있는 남의 프로세스를 할당 없이 덤프할 길이 없어 자식에게 SIGABRT 를 보내 자식의 크래시 처리기가 제 보고를 쓰게 하고, 끝나기를 잠깐 기다린다
             *          (@p dumpPath 는 쓰지 않는다). 웹은 자식이 없어 거절한다. 어느 쪽이든 자식을 죽이는 것은 부른 쪽의 `terminate` 다.
             * @return 남긴 자리(Windows 는 @p dumpPath, POSIX 는 자식의 크래시 보고)를 적은 글입니다. 띄우지 않았거나 쓰지 못하면 그 까닭입니다.
             */
            [[nodiscard]] static expected<string> requestChildDump( const Process& child, string_view dumpPath )
            {
#if defined( SW_PLATFORM_WINDOWS )
                const int32 processID = child.getProcessID();
                if ( child.getNativeHandle() == nullptr || processID <= 0 )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "the child process is not running - nothing to dump" } );
                const string path{ dumpPath };
                // 파일 층(`PlatformFileUtil`)을 거치지 않고 OS 에 바로 연다(구분자는 실행 파일 이름과 같은 규칙으로 바꾼다).
                string nativePath{ path };
                StringUtil::replaceChar( nativePath, '/', '\\' );
                ScopedWindowsHandle file{ CreateFileW( StringUtil::utf8ToUTF16( nativePath.c_str() ).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr ) };
                if ( file.isValid() == false )
                    return unexpected( Error{ ErrorKind::ExternalFailure, "could not create the dump file", path } );
                // 남의 프로세스라 스냅샷이 필요 없다(자기 덤프의 로더 교착은 덤프하는 스레드가 덤프되는 프로세스 안에 있을 때의 일이다 — `WindowsCrashHandler`).
                constexpr MINIDUMP_TYPE kDumpType = static_cast<MINIDUMP_TYPE>( MiniDumpWithThreadInfo | MiniDumpWithIndirectlyReferencedMemory );
                const BOOL              bWritten  = MiniDumpWriteDump( static_cast<HANDLE>( child.getNativeHandle() ), static_cast<DWORD>( processID ), file.get(), kDumpType, nullptr, nullptr, nullptr );
                const DWORD             dumpError = bWritten != FALSE ? ERROR_SUCCESS : GetLastError();
                file.reset(); // 돌려주기 전에 닫는다(부른 쪽이 그 경로를 바로 읽는다)
                if ( bWritten == FALSE )
                {
                    fixed_string<constant::buffer::kMax1024> detail;
                    detail.assignFormatTruncated( "%# (error %#)", path, static_cast<uint32>( dumpError ) );
                    return unexpected( Error{ ErrorKind::ExternalFailure, "MiniDumpWriteDump failed on the child process", detail.view() } );
                }
                return path;
#elif defined( SW_PLATFORM_WEB )
                (void)child;
                (void)dumpPath;
                return unexpected( Error{ ErrorKind::Unsupported, "the browser has no child processes to dump" } );
#elif defined( SW_PLATFORM_POSIX )
                (void)dumpPath; // 남의 프로세스를 할당 없이 덤프할 길이 없다 — 자식의 크래시 처리기가 제 보고를 쓴다
                // 크래시 처리기가 스택을 따라가고 보고를 쓰는 시간 — 넘으면 부른 쪽이 죽인다(보고는 반쯤일 수 있다).
                constexpr Duration kCrashReportWait = Duration::fromSeconds( 15 );
                const pid_t        childPid         = static_cast<pid_t>( child.getProcessID() );
                if ( childPid <= 0 )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "the child process is not running - nothing to dump" } );
                // 그룹이 아니라 자식 하나에만 보낸다 — 손자의 크래시 보고는 이 멈춤과 무관하다.
                if ( kill( childPid, SIGABRT ) != 0 )
                    return unexpected( Error{ ErrorKind::ExternalFailure, "kill(SIGABRT) failed on the child process" } );
                (void)Process::waitForAnyExit( { &child }, kCrashReportWait ); // 보고를 쓰고 끝나면 바로 깬다. 시한을 넘긴 자식은 부른 쪽이 죽인다
                return string( "the child's crash report (SIGABRT - see its CrashReports folder and log)" );
#else
    #error "Unsupported platform"
#endif
            }

            /** @brief `-scenario-backends` 를 거절하는 오류입니다. 받는 이름은 백엔드 기술자 표의 명령줄 이름이라 대상 끝에 그 목록을 붙인다(손으로 적은 목록이 `wgpu` 를 빠뜨렸다). */
            static Error makeBackendListError( const utf8* pMessage, string_view name )
            {
                Error error{ ErrorKind::InvalidArgument, pMessage, name };
                error.appendDetail( name.empty() ? "takes all | " : " - takes all | " );
                const utf8* pSeparator = "";
                for ( const RHIBackendInfo& info : RHIBackendInfoTable::kArrInfo )
                {
                    error.appendDetail( pSeparator ).appendDetail( info._pCommandLineName );
                    pSeparator = ",";
                }
                return error;
            }

            /**
             * @brief 판정이 백엔드에 달린 단계(종류 · 그 판정을 켜는 속성, 비면 늘) — 이것이 있는 시나리오는 백엔드마다 결과가 다를 수 있어 나눌 때도 모든 백엔드에서 돈다.
             *        그린 화소를 보는 단계와, GPU 수명 결함을 백엔드 검증 레이어(Vulkan)의 로그로만 드러내는 에디터 자체 테스트(`EditorSelfTest`)와,
             *        백엔드 사이에 같아야 하는 값을 남기는 `Record`(부모가 자식 보고의 `records[]` 를 견준다 — `findRecordMismatches`, 한 백엔드에서만 돌면 견줄 것이 없다)다.
             */
            struct BackendEvaluationStep
            {
                string_view _kind;
                string_view _attribute;
            };
            // `CaptureEditorUI` 는 그림이 렌더러에서 나온다고 적은 것(`everyBackend`)만이다 — 마젠타는 문턱을 적지 않아도 늘 0 으로 보고, 패널 · 글자 화면은 백엔드 하나에서 보면 된다
            // (UI 렌더러는 백엔드가 같이 쓰는 하나이고 `uicapture` 가 모든 백엔드에서 본다). 예전에는 마젠타 문턱을 적은 캡처가 이 뜻을 겸해, 기본값과 같은 "0" 을 베껴 적은 화면 40 개가 네 번씩 돌았다.
            static constexpr BackendEvaluationStep kArrBackendEvaluationStep[] = {
                {       "ExpectImage",             {}},
                {"ExpectImagesDiffer",             {}},
                {   "CaptureEditorUI", "everyBackend"},
                {    "EditorSelfTest",             {}},
                {            "Record",             {}}
            };
            /**
             * @brief 값이 렌더러 · 백엔드에서 나오는 감시 값의 이름 묶음입니다(`<묶음>.<값>`) — 그 값을 보는 단계(`Expect` · `WaitUntil` · `SkipUnless` …)가 있는 시나리오도 백엔드마다 다를 수 있다.
             *        렌더 품질 단(`RenderQuality.*`)은 설정 파일에서 온 값이라 들지 않는다.
             *        게임 · 물리 · UI 값은 CPU 에서만 정해지므로 백엔드 하나에서 보면 된다(같아야 하는 값은 `Record` 로 남긴다).
             */
            static constexpr string_view kArrBackendWatchGroup[] = { "RHI", "GPU", "Render", "RenderView", "VFX", "Texture", "Display", "Shader", "Window" };

            /** @brief 표에서 @p path 의 시나리오입니다. 읽지 못했거나 표에 없으면 nullptr 입니다. */
            static const AutomationScenario* findScenario( const AutomationScenarioTable& table, const string& path )
            {
                const auto itScenario = table.find( path );
                return itScenario != table.end() ? itScenario->second.get() : nullptr;
            }

            static bool isEvaluatedPerBackend( const AutomationStep& step )
            {
                if ( std::any_of( std::begin( kArrBackendEvaluationStep ), std::end( kArrBackendEvaluationStep ), [&step]( const BackendEvaluationStep& evaluation )
                { return step._kind == evaluation._kind && ( evaluation._attribute.empty() || step.findAttribute( evaluation._attribute ) != nullptr ); } ) )
                    return true;
                const string* pWatch = step.findAttribute( "watch" );
                if ( pWatch == nullptr )
                    return false;
                const string_view watch{ *pWatch };
                // 렌더 스레드 · GPU 가 낸다고 등록한 감시 값(`AutomationReadSource::Render`)은 묶음 표에 없어도 백엔드마다 돈다 — 새 렌더 감시 값이 표를 고치지 않아도 빠지지 않는다.
                // 표는 시뮬레이션으로 등록됐어도 값이 백엔드를 따르는 묶음(RHI · Display …)과 이 프로세스가 올리지 않은 모듈의 감시 값을 위한 것이다.
                const AutomationWatchRegistration* const pRegistration = AutomationWatchRegistry::find( watch );
                if ( pRegistration != nullptr && pRegistration->_source == AutomationReadSource::Render )
                    return true;
                return std::find( std::begin( kArrBackendWatchGroup ), std::end( kArrBackendWatchGroup ), watch.substr( 0, watch.find( '.' ) ) ) != std::end( kArrBackendWatchGroup );
            }

            /** @brief 자식 하나의 상태입니다. 출력 파이프는 스레드 하나가 끝까지 비운다 — 비우지 않으면 파이프가 찬 자식이 멈춘다. */
            struct Child
            {
                string          _backend{};
                AbsolutePath    _logPath{};
                AbsolutePath    _reportPath{};
                AbsolutePath    _runRoot{};     ///< 자식의 실행 뿌리(`<부모 실행 뿌리>/<백엔드>`) — 죽이기 전 덤프도 여기 쓴다
                ProcessCommand  _command{};     ///< 띄울 명령(슬롯이 비면 띄운다)
                ProcessParams   _params{};      ///< 자식의 환경(실행 뿌리 · 사용자 데이터 뿌리)
                Duration        _killTimeout{}; ///< 이 자식이 맡은 단계로 잰 프로세스 시한(`computeProcessKillTimeout`)
                Process         _process{};
                thread          _flushThread{};
                Deadline        _killDeadline  = Deadline::after( SystemMonotonicClock::get(), Duration::fromMilliseconds( 0 ) ); ///< 띄운 때부터 센 프로세스 시한(띄울 때 다시 정한다)
                Deadline        _stallDeadline = Deadline::after( SystemMonotonicClock::get(), Duration::fromMilliseconds( 0 ) ); ///< 로그가 마지막으로 자란 때부터 센 정지 시한(로그가 자랄 때마다 다시 정한다)
                uint64          _observedLogBytes{ 0 };                                                                           ///< 정지 감시가 마지막으로 본 자식 로그 크기
                optional<int32> _exitCode{};                                                                                      ///< 자식의 결과 — 끝났거나 · 띄우지 못했거나(Failed) · 맡은 시나리오가 없을 때(Skipped) 적는다. 아직 돌면 없다
                int64           _startedAtUnixMs{ 0 };                                                                            ///< 띄운 시각. 보고 없이 끝난 단계도 이 값으로 이력 열쇠(이름 · 백엔드 · 시각)를 갖는다
                int64           _finishedAtUnixMs{ 0 };                                                                           ///< 거둔 시각(부모 보고 항목의 `milliseconds`). 거두기 전에는 0
                bool            _bLaunched{ false };
                bool            _bPending{ false }; ///< 아직 띄우지 않았다(맡은 시나리오가 있다)
            };

            /** @brief 자식 로그가 자랐으면 정지 시한을 다시 정합니다 — 일하는 자식(빈 셰이더 캐시의 컴파일)은 죽이지 않고, 아무것도 남기지 않는 자식만 멈춘 것으로 본다. */
            static void observeProgress( Child& inoutChild )
            {
                FileStat logStat{};
                if ( FileUtil::getFileStat( inoutChild._logPath, logStat ) == false || logStat._sizeBytes == inoutChild._observedLogBytes )
                    return;
                inoutChild._observedLogBytes = logStat._sizeBytes;
                inoutChild._stallDeadline    = Deadline::after( SystemMonotonicClock::get(), AutomationTimeLimits::kProcessStall );
            }

            /** @brief 자식 종료 코드의 결과 이름입니다(보고 · 요약 줄). */
            static const utf8* describeExitCode( int32 exitCode )
            {
                const utf8* const pLabel = findProcessExitCodeLabel( exitCode );
                return pLabel != nullptr ? pLabel : "crashed"; // 표(ProcessExitCodes.json)에 없는 코드는 프로세스가 죽은 것이다
            }

            static bool isSkip( int32 exitCode ) { return exitCode == getAutomationExitStatus( AutomationResult::Skipped ) || exitCode == kRHIUnusableHereExitCode; }

            /** @brief 두 기록의 이름(프레임 · 감시 값)이 같은지입니다. */
            static bool isSameRecordName( const AutomationRecord& lhs, const AutomationRecord& rhs ) { return lhs._frame == rhs._frame && lhs._watch == rhs._watch; }

            /** @brief `records[]` 의 객체 하나를 읽습니다. 칸이 빠졌거나 형식이 다르면 false 다(옛 앱의 글 줄 포함). */
            [[nodiscard]] static bool readRecord( const JSONValue& value, AutomationRecord& outRecord )
            {
                return value.isObject() && value.readMember( AutomationReportKey::kFrame, Requirement::Required, outRecord._frame ) &&
                       value.readMember( AutomationReportKey::kWatch, Requirement::Required, outRecord._watch ) &&
                       value.readMember( AutomationReportKey::kValue, Requirement::Required, outRecord._value ) &&
                       value.readMember( AutomationReportKey::kMeasured, Requirement::Required, outRecord._bMeasured );
            }

            /** @brief 단계 보고 하나(테스트 보고 공통 형식, 종류 Scenario)의 판정 · 기록입니다(`readStageReport`). */
            struct StageReportResult
            {
                string                   _name{};
                string                   _kind{}; ///< 실패 종류 이름(통과 · 건너뜀이면 빈 글)
                string                   _reason{};
                vector<AutomationRecord> _listRecord{}; ///< 항목의 `records[]`(적은 순서)
                int32                    _exitCode{ 0 };
            };

            /**
             * @brief 자식이 쓴 단계 보고 하나를 읽습니다 — `run.exitCode` 와 항목 하나의 `name` · `failureKind` · `reason` · `records[]`. 파일이 없거나 형식이 다르면 그 까닭입니다.
             * @details 종류(`kind`)가 Scenario 가 아니거나 항목이 하나가 아니면 옛 앱이 쓴 보고다. 읽은 척하지 않고 다시 돌리라고 알린다.
             */
            [[nodiscard]] static expected<StageReportResult> readStageReport( const AbsolutePath& reportPath )
            {
                string text;
                if ( FileUtil::readTextFile( reportPath, text ).has_value() == false )
                    return unexpected( Error{ ErrorKind::NotFound, "could not read the stage report", reportPath.str() } );
                JSONDocument document;
                if ( document.parse( text, reportPath.str() ) == false )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "the stage report is not JSON", document.getLastError() } );
                const JSONValue root     = document.getRoot();
                const JSONValue items    = root.get( AutomationReportKey::kItems );
                const bool      bOneItem = items.isArray() && items.size() == 1;
                if ( root.get( AutomationReportKey::kKind ).asString() != TestReportWriter::getKindName( TestReportKind::Scenario ) || bOneItem == false )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "the stage report is not a scenario test report (an older app wrote it - run it again)", reportPath.str() } );
                int32           exitCode = 0;
                const bool      bExit    = root.get( AutomationReportKey::kRun ).readMember( AutomationReportKey::kExitCode, Requirement::Required, exitCode );
                const JSONValue item     = items.at( 0 );
                const JSONValue records  = item.get( AutomationReportKey::kRecords );
                if ( bExit == false || records.isArray() == false )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "the stage report has no run.exitCode or records[]", reportPath.str() } );
                StageReportResult runResult;
                runResult._exitCode = exitCode;
                runResult._name     = item.get( AutomationReportKey::kName ).asString();
                runResult._kind     = item.get( AutomationReportKey::kFailureKind ).asString();
                runResult._reason   = item.get( AutomationReportKey::kReason ).asString();
                runResult._listRecord.resize( records.size() );
                for ( size_t i = 0; i < records.size(); ++i )
                {
                    if ( readRecord( records.at( i ), runResult._listRecord[i] ) == false )
                        return unexpected( Error{ ErrorKind::InvalidArgument, "a records[] entry is not { frame, watch, value, measured } (an older app wrote it - run it again)", reportPath.str() } );
                }
                return runResult;
            }

            /** @brief 자식 하나가 맡은 체인의 단계 경로와 단계 보고(읽지 못했으면 그 까닭)입니다. 맡은 시나리오가 없는 자식은 비었다. */
            struct ChildStageReports
            {
                vector<string>                      _listPath;
                vector<expected<StageReportResult>> _listReport;
            };

            /** @brief 자식마다 단계 보고를 한 번 읽습니다(@p listScenarioList 는 자식 순서). 판정 모으기와 기록 대조가 같은 읽기를 쓴다. */
            static vector<ChildStageReports> readChildStageReports( const vector<string>& listScenarioList, const vector<unique_ptr<Child>>& listChild )
            {
                vector<ChildStageReports> listChildReports( listChild.size() );
                for ( size_t childIndex = 0; childIndex < listChild.size(); ++childIndex )
                {
                    const Child& child = *listChild[childIndex];
                    if ( child._reportPath.empty() )
                        continue; // 맡은 시나리오가 없다
                    ChildStageReports& reports = listChildReports[childIndex];
                    reports._listPath          = AutomationScenarioChain::splitList( listScenarioList[childIndex] );
                    for ( size_t stage = 0; stage < reports._listPath.size(); ++stage )
                    {
                        reports._listReport.push_back( readStageReport( AutomationScenarioChain::makeStageReportPath( child._reportPath, stage, reports._listPath.size() ) ) );
                    }
                }
                return listChildReports;
            }

            /** @brief 부모 요약의 재료입니다 — 진 단계 판정과 단계 수(돌아야 했던 · 진 · 보고가 없는). */
            struct FailureSummary
            {
                vector<AutomationStageFailure> _listStageFailure{};
                uint32                         _stageCount{ 0 };
                uint32                         _failedCount{ 0 };
                uint32                         _notRunCount{ 0 };
            };

            /**
             * @brief 자식마다 맡은 체인(@p listScenarioList, 자식 순서)의 단계 보고에서 진 단계의 판정을 모읍니다.
             * @details 보고가 없는 단계는 돌지 않은 것이다(앞 단계에서 멈춘 체인 · 크래시). 보고 없이 진 자식(크래시 · 죽임)은 그 종료 코드를 처음 돌지 못한 단계의 판정으로 적는다 —
             *          진 실행이 요약에서 빠지지 않게.
             */
            static FailureSummary collectStageFailures( const vector<ChildStageReports>& listChildReports, const vector<unique_ptr<Child>>& listChild )
            {
                FailureSummary summary;
                for ( size_t childIndex = 0; childIndex < listChild.size(); ++childIndex )
                {
                    const Child& child = *listChild[childIndex];
                    if ( child._reportPath.empty() )
                        continue; // 맡은 시나리오가 없다
                    const vector<string>& listPath         = listChildReports[childIndex]._listPath;
                    bool                  bReportedFailure = false;
                    size_t                firstMissing     = listPath.size();
                    for ( size_t stage = 0; stage < listPath.size(); ++stage )
                    {
                        ++summary._stageCount;
                        const expected<StageReportResult>& runResult = listChildReports[childIndex]._listReport[stage];
                        if ( runResult.has_value() == false )
                        {
                            ++summary._notRunCount;
                            firstMissing = MathUtil::min( firstMissing, stage );
                            continue;
                        }
                        if ( runResult->_exitCode == 0 || isSkip( runResult->_exitCode ) )
                            continue;
                        ++summary._failedCount;
                        bReportedFailure = true;
                        summary._listStageFailure.push_back( AutomationStageFailure{ runResult->_name.empty() ? listPath[stage] : runResult->_name, child._backend,
                                                                                     runResult->_kind.empty() ? string( describeExitCode( runResult->_exitCode ) ) : runResult->_kind, runResult->_reason } );
                    }
                    const bool bFailedWithoutReport = bReportedFailure == false && child._exitCode.has_value() && *child._exitCode != 0 && isSkip( *child._exitCode ) == false;
                    if ( bFailedWithoutReport )
                    {
                        ++summary._failedCount;
                        summary._listStageFailure.push_back( AutomationStageFailure{ firstMissing < listPath.size() ? listPath[firstMissing] : string( "(child)" ), child._backend,
                                                                                     describeExitCode( *child._exitCode ), "no stage report - the child log has the cause" } );
                    }
                }
                return summary;
            }

            /**
             * @brief 자식마다 맡은 체인(@p listScenarioList, 자식 순서)의 단계 보고를 읽어, 둘 이상의 백엔드에서 통과한 시나리오의 기록을 견줍니다. 문제마다 한 줄입니다.
             * @details 통과하지 않은 단계는 견주지 않는다(그 실패가 이미 실행을 진다). 통과한 자식(종료 0)의 보고를 읽지 못하면 그것도 문제다 — 견주지 못한 채 통과하지 않는다.
             */
            static vector<string> compareChildRecords( const vector<ChildStageReports>& listChildReports, const vector<unique_ptr<Child>>& listChild )
            {
                vector<std::pair<string, vector<AutomationBackendRecords>>> listScenarioRecords; // 시나리오 경로 · 그 시나리오가 통과한 백엔드의 기록(체인 순서)
                vector<string>                                              listProblem;
                for ( size_t childIndex = 0; childIndex < listChild.size(); ++childIndex )
                {
                    const Child& child = *listChild[childIndex];
                    // 맡은 시나리오가 있는 자식을 모두 센다. `_bLaunched` 는 거둘 때(`finishChild`) 꺼지므로 그것으로 고르면 모든 자식이 빠진다
                    if ( child._reportPath.empty() )
                        continue;
                    const vector<string>& listPath = listChildReports[childIndex]._listPath;
                    for ( size_t stage = 0; stage < listPath.size(); ++stage )
                    {
                        const expected<StageReportResult>& stageReport = listChildReports[childIndex]._listReport[stage];
                        if ( stageReport.has_value() == false )
                        {
                            if ( child._exitCode == 0 )
                            {
                                StringBuilder<constant::buffer::kMax512> textBuilder;
                                textBuilder.appendFormat( "%#: %# report unreadable - %#", listPath[stage], child._backend, stageReport.error() );
                                listProblem.push_back( string( textBuilder.view() ) );
                            }
                            continue;
                        }
                        if ( stageReport->_exitCode != 0 )
                            continue;
                        AutomationBackendRecords records{ child._backend, stageReport->_listRecord };
                        auto                     it = std::find_if( listScenarioRecords.begin(), listScenarioRecords.end(), [&]( const auto& entry )
                                            { return entry.first == listPath[stage]; } );
                        if ( it == listScenarioRecords.end() )
                            it = listScenarioRecords.emplace( listScenarioRecords.end(), listPath[stage], vector<AutomationBackendRecords>{} );
                        it->second.push_back( std::move( records ) );
                    }
                }
                for ( const auto& [path, listRecords] : listScenarioRecords )
                {
                    for ( const string& mismatch : AutomationPerBackend::findRecordMismatches( listRecords ) )
                    {
                        StringBuilder<constant::buffer::kMax256> problem;
                        problem.appendFormat( "%#: %#", path, mismatch );
                        listProblem.emplace_back( problem.view() );
                    }
                }
                return listProblem;
            }

            /**
             * @brief 부모 보고를 씁니다. 스크립트는 띄운 실행(백엔드 · 맡은 단계)을 보고 폴더 대신 이것에서 읽는다(`Scripts/verify/history_store.py` `read_parent_report`).
             * @details 백엔드마다 맡은 단계(`stages[]`: 경로 · 시나리오 이름, 이름을 못 읽었으면 경로)와 띄운 시각을 적어, 보고 없이 죽은 단계도 이름을 갖는다.
             */
            static void writeReport( const AutomationPerBackendParams& params, const AbsolutePath& reportPath, const vector<string>& listScenarioList,
                                     const vector<std::pair<string, string>>& listStageName, const vector<unique_ptr<Child>>& listChild, const vector<string>& listRecordMismatch,
                                     const vector<string>& listFailureLine, int32 exitCode )
            {
                string           json;
                JSONWriter       writer{ json, 2 };
                TestReportWriter report{ writer, TestReportKind::ScenarioParent };
                writer.key( AutomationReportKey::kScenario );
                writer.valueString( params._scenarioPath );
                writer.key( AutomationReportKey::kExitCode );
                writer.valueInt( exitCode );
                writer.key( AutomationReportKey::kRecordMismatches ); // 백엔드 사이에 다른 기록 · 읽지 못한 자식 보고(`compareChildRecords`)
                writer.beginArray();
                for ( const string& mismatch : listRecordMismatch )
                {
                    writer.valueString( mismatch );
                }
                writer.endArray();
                writer.key( AutomationReportKey::kStageFailures ); // 진 단계를 백엔드로 접은 요약(`foldFailures`)
                writer.beginArray();
                for ( const string& line : listFailureLine )
                {
                    writer.valueString( line );
                }
                writer.endArray();
                // 항목은 백엔드 자식 하나다 — 이름은 백엔드, 결과는 종료 코드의 이름(아직 돌면 unfinished), 시간은 띄운 때부터 거둔 때까지.
                report.beginItems();
                for ( size_t childIndex = 0; childIndex < listChild.size(); ++childIndex )
                {
                    const unique_ptr<Child>& pChild = listChild[childIndex];
                    report.beginItem( TestReportItem{ pChild->_backend, pChild->_exitCode.has_value() ? describeExitCode( *pChild->_exitCode ) : "unfinished", {}, {}, pChild->_finishedAtUnixMs > pChild->_startedAtUnixMs ? static_cast<uint64>( pChild->_finishedAtUnixMs - pChild->_startedAtUnixMs ) : 0u, nullptr } );
                    writer.key( AutomationReportKey::kStartedAtUnixMs );
                    writer.valueInt( pChild->_startedAtUnixMs );
                    writer.key( AutomationReportKey::kStages );
                    writer.beginArray();
                    for ( const string& path : AutomationScenarioChain::splitList( listScenarioList[childIndex] ) )
                    {
                        const auto it = std::find_if( listStageName.begin(), listStageName.end(), [&path]( const std::pair<string, string>& entry )
                        { return entry.first == path; } );
                        writer.beginObject();
                        writer.key( AutomationReportKey::kPath );
                        writer.valueString( path );
                        writer.key( AutomationReportKey::kName );
                        writer.valueString( it != listStageName.end() && it->second.empty() == false ? it->second : path );
                        writer.endObject();
                    }
                    writer.endArray();
                    writer.key( AutomationReportKey::kExitCode );
                    if ( pChild->_exitCode.has_value() )
                        writer.valueInt( *pChild->_exitCode );
                    else
                        writer.valueNull();
                    writer.key( AutomationReportKey::kLog );
                    writer.valueString( pChild->_logPath.str() );
                    writer.key( AutomationReportKey::kReport );
                    writer.valueString( pChild->_reportPath.str() );
                    report.endItem();
                }
                report.finish();
                SW_ASSERT( writer.isComplete() );
                json += '\n';
                if ( FileUtil::writeFile( reportPath, json ).has_value() == false )
                    SW_LOG_ERROR_ID( "ScenarioPerBackend.PerBackendCouldNot", "[Scenario] per-backend: could not write the report %#", reportPath.c_str() );
            }
        };
    } // namespace

    expected<vector<string>> AutomationPerBackend::parseBackendList( string_view text )
    {
        using Internal = AutomationPerBackendInternal;
        vector<string>            listBackend;
        const vector<string_view> listName = StringUtil::split( text, ",", { ._bTrim = true, ._bDropEmpty = true } );
        // 표 순서로 모은다 — 적은 순서와 무관하게 보고 · 종료 코드의 "첫 실패" 가 늘 같다.
        // `all` 은 이 플랫폼의 검증 백엔드다(`RHIAvailability::getScenarioBackends`, 쿠킹 표 `scenario_backends`, 리눅스는 vk · gl). 이름을 적은 백엔드는 그대로 띄우고, 못 돌면 자식이 건너뜀(77)으로 끝난다.
        const bool                   bAll         = listName.size() == 1 && listName[0] == "all";
        const span<const RHIBackend> listScenario = RHIAvailability::getScenarioBackends();
        for ( const RHIBackendInfo& info : RHIBackendInfoTable::kArrInfo )
        {
            const bool bSelected = bAll ? std::find( listScenario.begin(), listScenario.end(), info._backend ) != listScenario.end()
                                        : std::find( listName.begin(), listName.end(), string_view{ info._pCommandLineName } ) != listName.end();
            if ( bSelected )
                listBackend.emplace_back( info._pCommandLineName );
        }
        for ( const string_view name : listName )
        {
            const bool bKnown = name == "all" ? listName.size() == 1 : RHIBackendInfoTable::findByCommandLineName( name ) != nullptr;
            if ( bKnown == false || std::count( listName.begin(), listName.end(), name ) > 1 )
                return unexpected( Internal::makeBackendListError( "-scenario-backends takes each backend once, or all alone", name ) );
        }
        if ( listBackend.empty() )
            return unexpected( Internal::makeBackendListError( "-scenario-backends: no backend given", {} ) );
        return listBackend;
    }

    expected<AutomationBackendSplit> AutomationPerBackend::parseBackendSplit( string_view text )
    {
        if ( text == "independent" )
            return AutomationBackendSplit::Independent;
        if ( text == "all" )
            return AutomationBackendSplit::All;
        return unexpected( Error{ ErrorKind::InvalidArgument, "-scenario-backend-split takes independent | all", text } );
    }

    vector<string> AutomationPerBackend::filterPassThroughArguments( const vector<string>& listOriginalArgument )
    {
        static constexpr const utf8* kArrOwnedSpelling[] = { EngineDevArguments::kScenario._pSpelling,
                                                             DevToolsArguments::kScenarioBackends._pSpelling,
                                                             DevToolsArguments::kScenarioBackendSplit._pSpelling,
                                                             DevToolsArguments::kScenarioBackendSplitOffset._pSpelling,
                                                             DevToolsArguments::kScenarioBackendSlots._pSpelling,
                                                             DevToolsArguments::kScenarioReport._pSpelling,
                                                             CommandLine::getArgumentSpelling( CommandLineArgument::LOG_FILE ),
                                                             EngineDevArguments::kShaderRequestLog._pSpelling };
        vector<string>               listArgument;
        for ( const string& argument : listOriginalArgument )
        {
            const string_view key    = CommandLine::getArgumentName( argument );
            const bool        bOwned = std::any_of( std::begin( kArrOwnedSpelling ), std::end( kArrOwnedSpelling ), [key]( const utf8* pOwned )
                   { return key == pOwned; } ) ||
                                RHIBackendInfoTable::findByCommandLineName( key ) != nullptr;
            if ( bOwned == false )
                listArgument.push_back( argument );
        }
        return listArgument;
    }

    AutomationScenarioTable AutomationPerBackend::loadScenarios( string_view scenarioList )
    {
        AutomationScenarioTable table;
        for ( const string& path : AutomationScenarioChain::splitList( scenarioList ) )
        {
            if ( table.find( path ) != table.end() )
                continue;
            shared_ptr<AutomationScenario> pScenario = make_shared<AutomationScenario>();
            const bool                     bLoaded   = pScenario->loadFromPath( AssetID{ path } ).has_value();
            table.emplace( path, bLoaded ? shared_ptr<const AutomationScenario>{ std::move( pScenario ) } : nullptr );
        }
        return table;
    }

    vector<string> AutomationPerBackend::makeLaunchArguments( string_view scenarioList, const AutomationScenarioTable& table, const vector<string>& listGivenArgument )
    {
        vector<string>                  listArgument;
        const vector<string>            listPath  = AutomationScenarioChain::splitList( scenarioList );
        const AutomationScenario* const pScenario = listPath.empty() ? nullptr : AutomationPerBackendInternal::findScenario( table, listPath.front() );
        if ( pScenario == nullptr )
            return listArgument; // 읽지 못한 시나리오는 자식이 읽기 오류로 끝낸다
        for ( const AutomationAttribute& variable : pScenario->getTestParams()._listLaunchVariable )
        {
            if ( std::any_of( listGivenArgument.begin(), listGivenArgument.end(), [&variable]( const string& given )
            { return CommandLine::getArgumentName( given ) == string_view{ variable._name }; } ) )
                continue;
            StringBuilder<constant::buffer::kMax256> argument;
            argument.appendFormat( "-%#=%#", variable._name, variable._value );
            listArgument.push_back( string( argument.view() ) );
        }
        return listArgument;
    }

    Duration AutomationPerBackend::computeProcessKillTimeout( string_view scenarioList, const AutomationScenarioTable& table )
    {
        // 단계의 몫은 자식의 실행기와 같은 벽시계 상한(`AutomationRunner::computeWallLimit` — 백엔드 교체 · 사진 정착이 늘린다)에서 잰다: 상한이 기본보다 긴 만큼 이 시한도 길어 자식의 감시가 늘 먼저 닿는다.
        Duration killTimeout{};
        for ( const string& path : AutomationScenarioChain::splitList( scenarioList ) )
        {
            // 읽지 못한 시나리오는 자식이 읽기 오류로 끝낸다 — 기본 시한이면 된다
            const AutomationScenario* const pScenario = AutomationPerBackendInternal::findScenario( table, path );
            const Duration                  limit     = pScenario != nullptr ? AutomationRunner::computeWallLimit( *pScenario ) : Duration::zero();
            const Duration                  extra     = limit > AutomationTimeLimits::kDefaultWallTimeout ? limit - AutomationTimeLimits::kDefaultWallTimeout : Duration::zero();
            killTimeout += Duration::fromSeconds( AutomationTimeLimits::kProcessKillSeconds ) + extra;
        }
        return killTimeout;
    }

    vector<string> AutomationPerBackend::assignScenarios( const AutomationPerBackendParams& params, const AutomationScenarioTable& table )
    {
        using Internal = AutomationPerBackendInternal;
        vector<string> listScenarioList( params._listBackend.size() );
        size_t         nextBackend = static_cast<size_t>( MathUtil::max<int32>( 0, params._splitOffset ) );
        for ( const string& path : AutomationScenarioChain::splitList( params._scenarioPath ) )
        {
            const AutomationScenario* const pScenario   = Internal::findScenario( table, path );
            const bool                      bLoaded     = pScenario != nullptr;
            const bool                      bPerBackend = params._split == AutomationBackendSplit::Independent && bLoaded &&
                                     std::any_of( pScenario->getSteps().begin(), pScenario->getSteps().end(), &Internal::isEvaluatedPerBackend );
            const bool bSplit = params._split != AutomationBackendSplit::None && bLoaded && bPerBackend == false;
            for ( size_t i = 0; i < listScenarioList.size(); ++i )
            {
                if ( bSplit == false || i == nextBackend % listScenarioList.size() )
                {
                    if ( listScenarioList[i].empty() == false )
                        listScenarioList[i] += ',';
                    listScenarioList[i] += path;
                }
            }
            if ( bSplit )
                ++nextBackend;
        }
        return listScenarioList;
    }

    vector<string> AutomationPerBackend::foldFailures( const vector<AutomationStageFailure>& listStageFailure )
    {
        struct FoldedFailure
        {
            const AutomationStageFailure* _pFirst;
            string                        _backends;
        };
        vector<FoldedFailure> listFolded;
        for ( const AutomationStageFailure& runResult : listStageFailure )
        {
            auto it = std::find_if( listFolded.begin(), listFolded.end(), [&runResult]( const FoldedFailure& folded )
            { return folded._pFirst->_stage == runResult._stage && folded._pFirst->_kind == runResult._kind && folded._pFirst->_reason == runResult._reason; } );
            if ( it == listFolded.end() )
            {
                listFolded.push_back( FoldedFailure{ &runResult, runResult._backend } );
            }
            else
            {
                it->_backends += ',';
                it->_backends += runResult._backend;
            }
        }
        vector<string> listLine;
        for ( const FoldedFailure& folded : listFolded )
        {
            StringBuilder<constant::buffer::kMax256> line;
            line.appendFormat( "%#: %# %# - %#", folded._pFirst->_stage, folded._pFirst->_kind, folded._backends, folded._pFirst->_reason );
            listLine.emplace_back( line.view() );
        }
        return listLine;
    }

    string AutomationPerBackend::makeResultLine( int32 exitCode, uint32 stageCount, uint32 failedCount, uint32 notRunCount )
    {
        using Internal          = AutomationPerBackendInternal;
        const utf8* const pName = exitCode == 0                                                      ? "PASSED"
                                : Internal::isSkip( exitCode )                                       ? "SKIPPED"
                                : exitCode == getAutomationExitStatus( AutomationResult::TimedOut )  ? "TIMEOUT"
                                : exitCode == getAutomationExitStatus( AutomationResult::LoadError ) ? "LOAD_ERROR"
                                                                                                     : "FAILED";

        utf8 arrBuffer[constant::buffer::kMax256];
        test::TestResultLine::format( arrBuffer, constant::buffer::kMax256, test::TestResultKind::Scenario, pName, {
                                                                                                                       {"stages",  stageCount},
                                                                                                                       {"failed", failedCount},
                                                                                                                       {"notRun", notRunCount}
        } );
        return string( arrBuffer );
    }

    AbsolutePath AutomationPerBackend::insertBackendSuffix( const AbsolutePath& path, string_view backend )
    {
        StringBuilder<constant::buffer::kMax128> suffixBuilder;
        suffixBuilder.appendFormat( ".%#%#", backend, PathText::getExtension( path.str() ) );
        return path.removeExtension().appendSuffix( suffixBuilder.view() );
    }

    vector<string> AutomationPerBackend::findRecordMismatches( const vector<AutomationBackendRecords>& listRecords )
    {
        using Internal = AutomationPerBackendInternal;
        vector<string> listMismatch;
        if ( listRecords.size() < 2 )
            return listMismatch;
        size_t recordCount = 0;
        for ( const AutomationBackendRecords& records : listRecords )
        {
            recordCount = MathUtil::max( recordCount, records._listRecord.size() );
        }
        for ( size_t recordIndex = 0; recordIndex < recordCount; ++recordIndex )
        {
            const auto recordAt = [recordIndex]( const AutomationBackendRecords& records ) -> const AutomationRecord*
            {
                return recordIndex < records._listRecord.size() ? &records._listRecord[recordIndex] : nullptr;
            };
            const AutomationRecord* const pFirst = recordAt( listRecords.front() );
            if ( std::all_of( listRecords.begin(), listRecords.end(), [&]( const AutomationBackendRecords& records )
            {
                const AutomationRecord* const pRecord = recordAt( records );
                return pRecord == pFirst || ( pRecord != nullptr && pFirst != nullptr && *pRecord == *pFirst );
            } ) )
                continue;
            // 측정값은 이름만 견준다. 값은 백엔드마다 달라도 보고 · 이력에는 그대로 남는다
            const bool bSameMeasuredName = pFirst != nullptr && pFirst->_bMeasured &&
                                           std::all_of( listRecords.begin(), listRecords.end(), [&]( const AutomationBackendRecords& records )
            {
                const AutomationRecord* const pRecord = recordAt( records );
                return pRecord != nullptr && pRecord->_bMeasured && Internal::isSameRecordName( *pRecord, *pFirst );
            } );
            if ( bSameMeasuredName )
                continue;
            // 이름은 그 순번이 있는 첫 백엔드의 것이다 — 다른 백엔드의 값은 이름이 같을 때만 값으로 적는다.
            const AutomationRecord* pNamed = nullptr;
            for ( const AutomationBackendRecords& records : listRecords )
            {
                pNamed = recordAt( records );
                if ( pNamed != nullptr )
                    break;
            }
            SW_ASSERT( pNamed != nullptr ); // 이 순번은 어느 백엔드엔가 있다(recordCount)
            StringBuilder<constant::buffer::kMax256> message;
            message.appendFormat( "record #%# 'frame %# %#':", static_cast<uint64>( recordIndex + 1 ), pNamed->_frame, pNamed->_watch );
            for ( const AutomationBackendRecords& records : listRecords )
            {
                const AutomationRecord* const pRecord = recordAt( records );
                message.appendFormat( " %#=", records._backend );
                if ( pRecord == nullptr )
                    message.append( "(none)" );
                else if ( Internal::isSameRecordName( *pRecord, *pNamed ) )
                    message.append( pRecord->_value );
                else
                    message.appendFormat( "'frame %# %# = %#'", pRecord->_frame, pRecord->_watch, pRecord->_value );
            }
            listMismatch.emplace_back( message.view() );
        }
        return listMismatch;
    }

    int32 AutomationPerBackend::run( const AutomationPerBackendParams& params )
    {
        using Internal            = AutomationPerBackendInternal;
        const string scenarioStem = getAutomationScenarioStem( params._scenarioPath ); // x.scenario.xml → x(스크립트의 `ScenarioDeclaration.stem` 과 같은 규칙)
        // 실행마다 새 폴더다(`reserveUniquePath`) - 프로세스 id 는 Windows 가 다시 쓴다.
        StringBuilder<constant::buffer::kMax64> folderName;
        folderName.appendFormat( "per-backend-%#", Process::getCurrentProcessID() );
        const AbsolutePath defaultFolder = FileUtil::reserveUniquePath( makeAutomationOutputFolderPath().join( scenarioStem ).join( folderName.view() ), {}, FileEntryKind::Folder );

        // 넘겨받은 인자가 창 위치를 정했으면(손으로 돌린 실행) 그것을 따른다. 칸 간격(클라이언트 크기 + 틀 두께)은 자식 창이 스스로 정한다(`GenericWindow::createMainWindow`).
        const bool bTileWindows = std::none_of( params._listPassThroughArgument.begin(), params._listPassThroughArgument.end(), []( const string& argument )
        {
            const string_view key = CommandLine::getArgumentName( argument );
            return key == CommandLine::getArgumentSpelling( CommandLineArgument::WINDOW_X ) || key == EngineDevArguments::kWindowTile._pSpelling;
        } );
        // 나눌 때 배정의 시작점 — 주지 않았으면 UTC 날짜(일)로 정해 날마다 한 칸씩 돌린다. 백엔드와 무관하다고 본 시나리오도 나흘이면 모든 백엔드를 거친다.
        AutomationPerBackendParams assignParams = params;
        if ( params._split != AutomationBackendSplit::None && assignParams._splitOffset < 0 )
            assignParams._splitOffset = static_cast<int32>( ( WallClock::nowUnixMilliseconds().toSeconds() / constant::time::kSecondsPerDay ) % static_cast<int64>( MathUtil::max<size_t>( 1, params._listBackend.size() ) ) );
        if ( params._split != AutomationBackendSplit::None )
            SW_LOG_INFO_ID( "ScenarioPerBackend.PerBackendSplitOffset", "[Scenario] per-backend: split offset %# (rerun the same assignment with -scenario-backend-split-offset=%#)", assignParams._splitOffset, assignParams._splitOffset );
        const AutomationScenarioTable       scenarioTable    = loadScenarios( params._scenarioPath );
        const vector<string>                listScenarioList = assignScenarios( assignParams, scenarioTable );
        vector<unique_ptr<Internal::Child>> listChild;
        for ( const string& backend : params._listBackend )
        {
            unique_ptr<Internal::Child> pChild = make_unique<Internal::Child>();
            pChild->_backend                   = backend;
            const string& scenarioList         = listScenarioList[listChild.size()];
            if ( scenarioList.empty() )
            {
                pChild->_exitCode = getAutomationExitStatus( AutomationResult::Skipped ); // 나눈 목록이 백엔드 수보다 짧다 — 맡은 시나리오가 없다
                listChild.push_back( std::move( pChild ) );
                continue;
            }
            if ( params._logFilePath.empty() )
                pChild->_logPath = defaultFolder.join( backend ).appendSuffix( ".log" );
            else
                pChild->_logPath = insertBackendSuffix( params._logFilePath, backend );
            // 보고는 늘 받는다 — 부모가 단계 보고의 `records[]` 를 백엔드 사이에 견준다(`compareChildRecords`).
            if ( params._reportPath.empty() )
                pChild->_reportPath = defaultFolder.join( backend ).appendSuffix( ".json" );
            else
                pChild->_reportPath = insertBackendSuffix( params._reportPath, backend );
            // 앞 실행이 같은 경로에 남긴 단계 보고를 지운다 — 이번에 돌지 않은 단계의 낡은 기록을 견주지 않게. 없으면 지울 것이 없다(결과는 보지 않는다).
            const size_t         stageCountOfChild = AutomationScenarioChain::splitList( scenarioList ).size();
            vector<AbsolutePath> listStaleReport;
            for ( size_t stage = 0; stage < stageCountOfChild; ++stage )
            {
                listStaleReport.push_back( AutomationScenarioChain::makeStageReportPath( pChild->_reportPath, stage, stageCountOfChild ) );
            }
            vector<uint8> listReportRemoved;
            (void)engine::removePaths( listStaleReport, engine::PathRemoval::File, listReportRemoved );

            vector<string>                            listArgument;
            StringBuilder<constant::buffer::kMax1024> argument;
            argument.appendFormat( "-%#=%#", EngineDevArguments::kScenario._pSpelling, scenarioList );
            listArgument.emplace_back( argument.view() );
            argument.clear();
            argument.appendFormat( "-%#", backend );
            listArgument.emplace_back( argument.view() );
            argument.clear();
            argument.appendFormat( "-%#=%#", CommandLine::getArgumentSpelling( CommandLineArgument::LOG_FILE ), pChild->_logPath.str() );
            listArgument.emplace_back( argument.view() );
            argument.clear();
            argument.appendFormat( "-%#=%#", DevToolsArguments::kScenarioReport._pSpelling, pChild->_reportPath.str() );
            listArgument.emplace_back( argument.view() );
            if ( bTileWindows )
            {
                StringBuilder<constant::buffer::kMax256> textBuilder2;
                textBuilder2.appendFormat( "-%#=%#", EngineDevArguments::kWindowTile._pSpelling, listChild.size() );
                listArgument.push_back( string( textBuilder2.view() ) );
                StringBuilder<constant::buffer::kMax256> textBuilder;
                textBuilder.appendFormat( "-%#=%#", EngineDevArguments::kWindowTileColumns._pSpelling, Internal::kTileColumnCount );
                listArgument.push_back( string( textBuilder.view() ) );
            }
            if ( params._shaderRequestLogPath.empty() == false )
            {
                StringBuilder<constant::buffer::kMax256> requestLogArgument;
                requestLogArgument.appendFormat( "-%#=%#", EngineDevArguments::kShaderRequestLog._pSpelling, insertBackendSuffix( params._shaderRequestLogPath, backend ).str() );
                listArgument.push_back( string( requestLogArgument.view() ) );
            }
            listArgument.insert( listArgument.end(), params._listPassThroughArgument.begin(), params._listPassThroughArgument.end() );
            for ( string& launchArgument : makeLaunchArguments( scenarioList, scenarioTable, params._listPassThroughArgument ) )
            {
                listArgument.push_back( std::move( launchArgument ) );
            }

            pChild->_command     = params._executablePath.empty() ? ProcessCommand{} : ProcessCommand::at( params._executablePath, std::move( listArgument ) );
            pChild->_killTimeout = computeProcessKillTimeout( scenarioList, scenarioTable );
            // 자식마다 제 실행 뿌리(`<이 실행 뿌리>/<백엔드>`)를 준다. 사용자 데이터 · 에디터 상태 · 시나리오 사본이 그 아래라 자식끼리 한 폴더를 다투지 않는다
            // (한 폴더를 나눠 쓰면 한 자식이 다른 자식의 쓰는 중인 세이브 임시 파일을 잔재로 지운다). 그 폴더의 주인은 이 부모라 띄우기 전에 비운다.
            const AbsolutePath childRunRoot = ProcessRoots::get()._run.join( backend );
            (void)FileUtil::removeFolder( childRunRoot ); // 못 지우면 FileUtil 이 경고를 남긴다
            pChild->_runRoot = childRunRoot;
            pChild->_params._listEnvironment.push_back( ProcessEnvironmentEntry{ kRunRootVariable, childRunRoot.str() } );
            // 이 부모가 건 사용자 데이터 뿌리는 환경으로 물려 가므로 자식마다 덮는다. 비면(사람이 OS 폴더를 고름) 환경을 그대로 물려준다.
            if ( params._userDataRoot.empty() == false )
                pChild->_params._listEnvironment.push_back( ProcessEnvironmentEntry{ kUserDataRootVariable, AutomationUserDataRoot::makeRunUserDataRoot( childRunRoot ).str() } );
            pChild->_bPending = true;
            listChild.push_back( std::move( pChild ) );
        }

        // 프로세스 시한 — 자식 안의 감시(행 보고)가 먼저 닿고, 그래도 끝나지 않은 자식만 여기서 죽인다. 부모가 기다리기만 하면 멈춘 자식 하나에 CTest 시한이
        // 부모만 죽이고 자식은 고아로 남는다(Windows 는 부모가 죽어도 자식을 거두지 않는다).
        // 시한은 자식마다 제가 맡은 단계로 잰다(`computeProcessKillTimeout`, 자식을 지을 때 정했다) — 나누면 자식마다 맡은 목록이 달라 체인 전체의 합을 주면 한 단계를 맡은 자식이 멈춰도 체인 전체만큼 기다렸다.
        vector<std::pair<string, string>> listStageName; // 경로 · 시나리오 이름(부모 보고의 `stages[]`)
        for ( const string& path : AutomationScenarioChain::splitList( params._scenarioPath ) )
        {
            // 읽지 못한 시나리오는 이름이 비고 자식이 읽기 오류로 끝낸다
            const AutomationScenario* const pScenario = Internal::findScenario( scenarioTable, path );
            listStageName.emplace_back( path, pScenario != nullptr ? pScenario->getName() : string{} );
        }
        const size_t slotCount   = params._slotCount > 0 ? static_cast<size_t>( params._slotCount ) : listChild.size();
        const auto   launchChild = [&]( Internal::Child& child )
        {
            child._bPending         = false;
            child._killDeadline     = Deadline::after( SystemMonotonicClock::get(), child._killTimeout );
            child._stallDeadline    = Deadline::after( SystemMonotonicClock::get(), AutomationTimeLimits::kProcessStall );
            child._observedLogBytes = 0;
            child._startedAtUnixMs  = WallClock::nowUnixMilliseconds().count();
            child._bLaunched        = child._process.launch( child._command, child._params );
            if ( child._bLaunched == false )
            {
                // 명령줄 전체는 적지 않는다 — 넘겨받은 인자에 비밀(`-gv_…` 비밀 변수 · 토큰)이 들 수 있다. 실행 파일과 백엔드면 무엇을 띄우지 못했는지 안다.
                SW_LOG_ERROR_ID( "ScenarioPerBackend.PerBackendCouldNot2", "[Scenario] per-backend: could not launch %# for %#", params._executablePath.str(), child._backend.c_str() );
                child._exitCode = getAutomationExitStatus( AutomationResult::Failed ); // 띄우지 못한 자식은 결과가 실패다(숫자 -1 로 남겨 뒤에서 다시 바꾸지 않는다)
                return;
            }
            SW_LOG_INFO_ID( "ScenarioPerBackend.PerBackendStartedLog", "[Scenario] per-backend: %# started (log %#)", child._backend.c_str(), child._logPath.c_str() );
            Process* pProcess  = &child._process;
            child._flushThread = thread( DevToolsThreadAccess::getKey(), "AutomationLogFlush", [pProcess]()
            {
                string line;
                while ( pProcess->readOutputLine( line ) )
                {
                } // 자식의 로그는 제 파일에 있다 — 콘솔 줄은 버린다
            } );
        };
        const auto finishChild = [&]( Internal::Child& child )
        {
            // 시한에 걸린 자식은 죽이기 전에 모든 스레드의 스택을 남긴다 — 멈춘 까닭(기동 중 교착 · 드라이버 대기)을 다음 실행이 아니라 이 덤프가 가른다.
            const bool bOverdue = child._process.isRunning();
            if ( bOverdue )
            {
                string where;
                if ( FileUtil::ensureFolderExists( child._runRoot ).has_value() == false )
                {
                    StringBuilder<constant::buffer::kMax1024> text;
                    text.appendFormat( "could not create the run root %#", child._runRoot.str() );
                    where = string( text.view() );
                }
                else
                {
                    const expected<string> dump = Internal::requestChildDump( child._process, child._runRoot.join( Internal::kKillDumpFileName ).str() );
                    if ( dump.has_value() )
                    {
                        where = *dump;
                    }
                    else
                    {
                        StringBuilder<constant::buffer::kMax1024> text;
                        text.appendFormat( "%#", dump.error() );
                        where = string( text.view() );
                    }
                }
                // POSIX 는 덤프 요청(SIGABRT)으로 이미 끝났을 수 있다 — 그때는 죽일 것이 없다
                const bool bTaken = child._process.isRunning() == false || child._process.terminate( getAutomationExitStatus( AutomationResult::TimedOut ) );
                SW_LOG_ERROR_ID( "ScenarioPerBackend.PerBackendDidNot", "[Scenario] per-backend: %# %# - %# (dump: %#)", child._backend.c_str(),
                                 child._killDeadline.isExpired() ? "did not finish within the process limit" : "logged nothing for the stall limit (stopped)",
                                 bTaken ? "killed" : "could not be killed", where.c_str() );
            }
            const expected<int32> waited = child._process.waitForExit();
            if ( waited.has_value() )
            {
                child._exitCode = *waited;
            }
            else
            {
                // 기다리지 못한 자식은 결과를 모른다 — 통과로 세지 않고 실패로 적는다(까닭은 이 줄).
                SW_LOG_ERROR_ID( "ScenarioPerBackend.PerBackendWaitFailed", "[Scenario] per-backend: %# could not be waited for: %#", child._backend.c_str(), waited.error() );
                child._exitCode = getAutomationExitStatus( AutomationResult::Failed );
            }
            if ( bOverdue )
                child._exitCode = getAutomationExitStatus( AutomationResult::TimedOut ); // POSIX 는 종료 코드를 줄 수 없다(128 + SIGKILL) — 결과는 시간 초과다
            child._finishedAtUnixMs = WallClock::nowUnixMilliseconds().count();
            child._flushThread.join();
            child._bLaunched = false;
        };
        // 슬롯 안에서 띄우고, 끝나거나 시한이 지난 자식을 거두며 다음을 띄운다(쿠킹 표 순서).
        while ( true )
        {
            size_t runningCount = 0;
            for ( unique_ptr<Internal::Child>& pChild : listChild )
            {
                if ( pChild->_bLaunched )
                    Internal::observeProgress( *pChild );
                const bool bChildOver = pChild->_bLaunched && ( pChild->_process.isRunning() == false || pChild->_killDeadline.isExpired() || pChild->_stallDeadline.isExpired() );
                if ( bChildOver )
                    finishChild( *pChild );
                runningCount += pChild->_bLaunched ? 1 : 0;
            }
            for ( unique_ptr<Internal::Child>& pChild : listChild )
            {
                if ( pChild->_bPending && runningCount < slotCount )
                {
                    launchChild( *pChild );
                    runningCount += pChild->_bLaunched ? 1 : 0;
                }
            }
            const bool bAnyPending = std::any_of( listChild.begin(), listChild.end(), []( const unique_ptr<Internal::Child>& pChild )
            { return pChild->_bPending; } );
            if ( runningCount == 0 && bAnyPending == false )
                break;
            // 자식 하나가 끝나거나 가장 이른 시한(프로세스 · 정지)이 올 때까지 잠든다. 로그 크기는 표본 간격마다 다시 본다.
            vector<const Process*> listRunning;
            Duration               wait = Internal::kProgressSampleInterval;
            for ( const unique_ptr<Internal::Child>& pChild : listChild )
            {
                if ( pChild->_bLaunched == false )
                    continue;
                listRunning.push_back( &pChild->_process );
                wait = MathUtil::min( wait, MathUtil::min( pChild->_killDeadline.getRemaining(), pChild->_stallDeadline.getRemaining() ) );
            }
            (void)Process::waitForAnyExit( listRunning, wait );
        }

        int32 firstFailure = 0;
        bool  bAnyPassed   = false;
        for ( unique_ptr<Internal::Child>& pChild : listChild )
        {
            SW_ASSERT( pChild->_exitCode.has_value() ); // 위 고리는 모든 자식을 띄우고 거둔 뒤에야 끝난다 — 결과가 없는 자식이 남지 않는다
            const int32 childExitCode = *pChild->_exitCode;
            const bool  bSkipped      = Internal::isSkip( childExitCode );
            bAnyPassed                = bAnyPassed || childExitCode == 0;
            const bool bFailed        = childExitCode != 0 && bSkipped == false;
            if ( bFailed && firstFailure == 0 )
                firstFailure = childExitCode;
            const LogLevel level = childExitCode == 0 || bSkipped ? LogLevel::Info : LogLevel::Error;
            if ( level == LogLevel::Error )
            {
                SW_LOG_ERROR_ID( "ScenarioPerBackend.PerBackendExit", "[Scenario] per-backend: %# %# (exit %#) - %#", pChild->_backend.c_str(), Internal::describeExitCode( childExitCode ), childExitCode,
                                 pChild->_logPath.c_str() );
            }
            else
            {
                SW_LOG_INFO_ID( "ScenarioPerBackend.PerBackendExit", "[Scenario] per-backend: %# %# (exit %#) - %#", pChild->_backend.c_str(), Internal::describeExitCode( childExitCode ), childExitCode,
                                pChild->_logPath.c_str() );
            }
        }

        // 백엔드 사이의 기록 대조 — 게임 상태는 CPU 에서만 정해지므로 같은 시나리오의 `<Record>` 는 모든 백엔드에서 같아야 한다.
        const vector<Internal::ChildStageReports> listChildReports   = Internal::readChildStageReports( listScenarioList, listChild );
        const vector<string>                      listRecordMismatch = Internal::compareChildRecords( listChildReports, listChild );
        for ( const string& mismatch : listRecordMismatch )
        {
            SW_LOG_ERROR_ID( "ScenarioPerBackend.PerBackendRecordMismatch", "[Scenario] per-backend: record mismatch - %#", mismatch.c_str() );
        }
        if ( listRecordMismatch.empty() == false && firstFailure == 0 )
            firstFailure = getAutomationExitStatus( AutomationResult::Failed );

        const int32 exitCode = firstFailure != 0 ? firstFailure : bAnyPassed ? 0
                                                                             : getAutomationExitStatus( AutomationResult::Skipped );
        // 부모 요약 — 진 단계를 (단계 · 종류 · 까닭)으로 접어 백엔드를 붙인다. 자식의 판정 값(보고의 `failure`)을 읽을 뿐 로그 문구를 읽지 않는다.
        const Internal::FailureSummary summary         = Internal::collectStageFailures( listChildReports, listChild );
        const vector<string>           listFailureLine = foldFailures( summary._listStageFailure );
        for ( const string& line : listFailureLine )
        {
            SW_LOG_INFO_ID( "ScenarioPerBackend.StageFailure", "[Scenario] per-backend failure: %#", line.c_str() );
        }
        // 보고 인자가 없어도 기본 폴더에 쓴다. 이력 쌓기 · 진 단계 다시 돌기가 띄운 실행을 이 보고에서 읽는다(자식 보고가 생긴 폴더로 세면 죽은 자식이 빠진다).
        const AbsolutePath parentReportPath = params._reportPath.empty() ? defaultFolder.join( "parent" ).appendSuffix( ".json" ) : params._reportPath;
        Internal::writeReport( params, parentReportPath, listScenarioList, listStageName, listChild, listRecordMismatch, listFailureLine, exitCode );
        // 기록 대조만 진 실행은 진 단계가 없다 — 끝 줄의 실패 수가 0 이어도 결과 이름(종료 코드)이 실패를 말한다.
        const string resultLine = makeResultLine( exitCode, summary._stageCount, summary._failedCount, summary._notRunCount );
        SW_LOG_INFO_ID( "ScenarioPerBackend.Result", "[Scenario] %#", resultLine.c_str() );
        StringBuilder<constant::buffer::kMax256> resultOutput;
        resultOutput.appendFormat( "%#\n", resultLine );
        (void)Process::writeStandardOutput( resultOutput.view() ); // 표준 출력의 마지막 줄 — 출력을 잘라 본 쪽도 결과를 읽는다(못 쓰면 로그 줄이 남는다)
        return exitCode;
    }
} // namespace sw
