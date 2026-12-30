#include "pch.h"

#include "Dev/Tools/Profiling/ProfilerLaunchSubsystem.h"

#include "Core/Base/Constants.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Diagnostics/ProfilerTimeline.h"
#include "Core/File/FileUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/DevToolsVariables.h"
#include "Dev/Tools/Profiling/AssetLoadProfilerSubsystem.h"
#include "Dev/Tools/Profiling/ProfilerTraceFile.h"
#include "Dev/Tools/Profiling/Tracy/TracyProfilerBackend.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"

namespace sw
{
    namespace
    {
        struct ProfilerLaunchSubsystemInternal
        {
            static constexpr const utf8* kRecordUsage = "usage: profile.trace record <seconds> [<path>] [<eventBudgetPerThread>]";

            /** @brief 파일들을 읽어 `mergeTraceJSON` 으로 합치고 @p outputPath 에 씁니다. 이름은 각 파일의 머리말 프로세스 이름입니다. @return 요약 답 글 또는 까닭 */
            static expected<DevCommandReply, DevCommandFailure> mergeTraceFiles( const vector<AbsolutePath>& listInputPath, const AbsolutePath& outputPath )
            {
                vector<ProfilerTraceFile::MergeInput> listInput;
                for ( const AbsolutePath& path : listInputPath )
                {
                    ProfilerTraceFile::MergeInput input;
                    if ( FileUtil::readTextFile( path, input._json ).has_value() == false )
                        return DevCommandFailure::makeFormat( "cannot read %#", path.str() );
                    listInput.push_back( std::move( input ) );
                }
                const expected<ProfilerTraceFile::Merged> merged = ProfilerTraceFile::mergeTraceJSON( listInput );
                if ( merged.has_value() == false )
                    return DevCommandFailure::make( merged.error() );
                if ( FileUtil::writeFile( outputPath, merged->_json ).has_value() == false )
                    return DevCommandFailure::makeFormat( "cannot write %#", outputPath.str() );
                return DevCommandReply::okFormat( "merged %# traces (%# events) -> %#", listInput.size(), merged->_eventCount, outputPath.str() );
            }

            /** @brief @p first 부터의 인자를 읽습니다. 숫자만으로 된 낱말은 @p inoutNumber, 나머지는 절대 경로 @p outPath 입니다(`record` · `save` 가 같은 규칙). */
            [[nodiscard]] static expected<void, DevCommandFailure> readNumberOrPathArguments( const vector<string>& listArgument, size_t first, uint32& inoutNumber, AbsolutePath& outPath )
            {
                for ( size_t index = first; index < listArgument.size(); ++index )
                {
                    const string& argument = listArgument[index];
                    int32         number{ 0 };
                    if ( argument.find_first_not_of( "0123456789" ) == string::npos && StringUtil::parseInt( argument, number ) )
                    {
                        inoutNumber = static_cast<uint32>( number );
                        continue;
                    }
                    expected<AbsolutePath, DevCommandFailure> read = DevCommandRegistrySubsystem::readDiskPathArgument( argument );
                    if ( read.has_value() == false )
                        return DevCommandFailure::make( read.error() );
                    outPath = std::move( *read );
                }
                return {};
            }

            /** @brief 개발 명령 `profile.trace` 의 본문입니다. */
            static DevCommandResult runTrace( const vector<string>& listArgument )
            {
                ProfilerLaunchSubsystem* const pLaunch = engine::EngineScopeUtil::findSubsystem<ProfilerLaunchSubsystem>();
                if ( pLaunch == nullptr )
                    return DevCommandFailure::make( "profile.trace: no profiler launch subsystem in this process" );
                using CommandWord = ProfilerLaunchSubsystem::CommandWord;
                bool              bOn{ false };
                const CommandWord word = ProfilerLaunchSubsystem::parseCommandWord( listArgument[0], bOn );
                if ( word == CommandWord::Unknown )
                    return DevCommandFailure::invalidArguments(); // 사용법 글은 등록 줄 하나에만 둔다
                if ( word == CommandWord::Merge )
                {
                    // 프로세스마다 저장한 파일(서버 · 클라이언트)을 한 타임라인으로 — 첫 입력이 시간 기준이다.
                    if ( listArgument.size() < 4 )
                        return DevCommandFailure::make( "usage: profile.trace merge <out> <in1> <in2> [...]" );
                    // 파일 인자는 모두 절대 경로다(`DevCommandRegistrySubsystem::readDiskPathArgument` - 작업 폴더 상대 경로를 받지 않는다).
                    const expected<AbsolutePath, DevCommandFailure> outputPath = DevCommandRegistrySubsystem::readDiskPathArgument( listArgument[1] );
                    if ( outputPath.has_value() == false )
                        return DevCommandFailure::make( outputPath.error() );
                    vector<AbsolutePath> listInputPath;
                    for ( size_t index = 2; index < listArgument.size(); ++index )
                    {
                        expected<AbsolutePath, DevCommandFailure> inputPath = DevCommandRegistrySubsystem::readDiskPathArgument( listArgument[index] );
                        if ( inputPath.has_value() == false )
                            return DevCommandFailure::make( inputPath.error() );
                        listInputPath.push_back( std::move( *inputPath ) );
                    }
                    return mergeTraceFiles( listInputPath, *outputPath );
                }
                if ( word == CommandWord::Switch )
                {
                    pLaunch->getCommandRequests().setTimelineRecording( bOn ); // 켜 두면 bugreport 가 최근 프레임을 trace.trace.json 으로 같이 담는다
                    return DevCommandReply::ok( bOn ? "timeline recording on" : "timeline recording off" );
                }
                if ( word == CommandWord::Record )
                {
                    if ( listArgument.size() < 2 )
                        return DevCommandFailure::make( kRecordUsage );
                    AbsolutePath                            recordPath;
                    uint32                                  budget       = 0;
                    const expected<void, DevCommandFailure> recordedRead = readNumberOrPathArguments( listArgument, 2, budget, recordPath );
                    if ( recordedRead.has_value() == false )
                        return DevCommandFailure::make( recordedRead.error() );
                    float64    seconds{ 0.0 };
                    Duration   length; // 큰 초는 나노초로 바꾸면 int64 를 넘으므로 범위를 보는 길로 바꾼다
                    const bool bNoPositiveSeconds = StringUtil::parseDouble( listArgument[1], seconds ) == false || seconds <= 0.0;
                    if ( bNoPositiveSeconds || Duration::fromKeyUnit( seconds, constant::time::kNanosecondsPerSecond, length ) == false )
                        return DevCommandFailure::make( kRecordUsage );
                    return pLaunch->getTraceRecorder().startRecording( length, recordPath, budget );
                }
                AbsolutePath                            path;
                uint32                                  frameCount = ProfilerTimeline::kFrameCapacity - 1;
                const expected<void, DevCommandFailure> savedRead  = readNumberOrPathArguments( listArgument, 1, frameCount, path );
                if ( savedRead.has_value() == false )
                    return DevCommandFailure::make( savedRead.error() );
                return ProfilerTraceFile::saveRecentFrames( engine::EngineScopeUtil::getSubsystem<FrameProfilerSubsystem>(), frameCount, path, ProfilerTraceMeta::makeCurrent( ProfilerTraceFile::getProcessName() ) );
            }
        };
    } // namespace

    /**
     * @brief `-gv_tracy=1`: 기동 단계부터 Tracy 로 계측을 내보냅니다(뷰어는 `tracy-profiler.exe -a 127.0.0.1` 로 붙는다).
     * @details 끄면(기본) TracyClient.dll 을 올리지도 않는다. 에디터 프로파일러 패널의 "Tracy 열기" 는 실행 중에 켠다.
     */
    SW_TEST_GLOBAL_VARIABLE( bool, gv_tracy, false, "Tracy 프로파일러로 계측을 내보낸다(기동부터, 뷰어는 localhost 로 붙는다)" );
    /**
     * @brief `-gv_tracyMemory=1`: Tracy 에 할당 · 해제를 메모리 태그별로 보냅니다. 할당마다 큐 기록이 붙어 느려집니다.
     * @details Tracy 를 켜기 전에 잡힌 블록의 해제는 보내지 않습니다(짝 없는 해제는 뷰어가 기록을 멈춘다).
     */
    SW_TEST_GLOBAL_VARIABLE( bool, gv_tracyMemory, false, "Tracy 에 할당 · 해제를 메모리 태그별로 보낸다(느림, gv_tracy 와 같이)" );
    /**
     * @brief `-gv_traceSlowTickMs=N`: 프레임 본문(전용 서버는 틱)이 N ms 를 넘으면 그 앞뒤 링 버퍼를 트레이스로 저장합니다(0=끄기). 켜 두면 타임라인 기록이 늘 돈다.
     * @details 운영 캡처는 Dev 구성 서버로(배포 서버에는 지표 `server_tick_seconds` 만 있다).
     */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_traceSlowTickMs, 0, "프레임(서버는 틱) 본문이 N ms 를 넘으면 앞뒤 프레임을 트레이스로 저장 (0=끄기)" );
    /**
     * @brief `-gv_traceSaveOnExit=<경로>`: 기동부터 타임라인 링 버퍼를 켜 두고, 종료할 때 최근 프레임을 그 경로에 트레이스로 저장합니다(비면 끄기).
     * @details 에디터의 멀티 프로세스 재생이 서버 · 클라이언트마다 경로를 주고 Stop 뒤에 합친다(`EditorNetPlaySessionSubsystem`).
     */
    SW_TEST_GLOBAL_VARIABLE( sw::GlobalDiskPath, gv_traceSaveOnExit, "", "종료할 때 최근 프레임의 타임라인을 이 경로에 트레이스로 저장 (비면 끄기)" );
    /** @brief `-gv_assetLoadReport=1` — 엔진을 끌 때 에셋 로드 표(종류별 · 가장 느린 로드, `AssetLoadProfilerSubsystem::report`)를 로그에 남깁니다. */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_assetLoadReport, 0, "엔진 종료 때 에셋 로드 표를 로그로 (1=켜기)" );

    ProfilerLaunchSubsystem::CommandRequests::CommandRequests( Subsystem& owner, FrameProfilerSubsystem& profiler )
        : _profiler{ profiler }
        , _timeline{}
        , _gpuTimings{}
    {
        registerOwner( owner );
    }

    void ProfilerLaunchSubsystem::CommandRequests::setTimelineRecording( bool bOn )
    {
        if ( bOn )
        {
            _profiler.getTimeline().clear();
            (void)_timeline.hold( _profiler ); // 이미 도는 기록이어도 된다
            return;
        }
        _timeline.release( _profiler );
        _profiler.getTimeline().setRecording( false );
    }

    void ProfilerLaunchSubsystem::CommandRequests::setGPUTimings( bool bOn )
    {
        _gpuTimings.set( _profiler, bOn );
    }

    void ProfilerLaunchSubsystem::CommandRequests::resetToStart()
    {
        _timeline.release( _profiler ); // 명령이 켠 기록만 끈다 — 에디터 패널 · 종료 트레이스가 켠 기록은 둔다
        _gpuTimings.set( _profiler, false );
    }

    ProfilerLaunchSubsystem::ProfilerLaunchSubsystem( FrameProfilerSubsystem& profiler )
        : _traceRecorder{ profiler }
        , _commandRequests{ *this, profiler }
        , _frameBeginNanos{ 0 }
    {
    }

    SubsystemInitResult ProfilerLaunchSubsystem::initializeSubsystem()
    {
        // 켜지 못해도(빌드에 없음 · 클라이언트 라이브러리 없음) 기동을 세우지 않는다 — 경고는 출력 쪽이 남긴다.
        if ( gv_tracy )
            (void)TracyProfilerBackend::start( gv_tracyMemory );
        if ( gv_traceSaveOnExit.get().empty() == false )
            _traceRecorder.startExitCapture( gv_traceSaveOnExit.getPath() );
        return SubsystemInitResult::Succeeded;
    }

    void ProfilerLaunchSubsystem::shutdownSubsystem()
    {
        // 서비스 · 프로파일러가 아직 있다(기동 단계가 서비스보다 먼저 내려간다). 외부 출력은 프로세스 끝까지 켜져 있다 — 여기서는 요약 줄만 남긴다.
        TracyProfilerBackend::logSummary();
        // 끝나기 전에 내려가는 긴 기록(`profile.trace record` · 측정 창의 `-gv_profileTracePath`)도 모은 데까지 쓴다. 두지 않으면 파일 없이 사라진다.
        (void)_traceRecorder.finishRecording(); // 결과는 finishRecording 이 로그로 남긴다
        if ( gv_traceSaveOnExit.get().empty() == false )
            _traceRecorder.finishExitCapture( gv_traceSaveOnExit.getPath() );
        // 쥔 요청은 저장이 끝난 뒤 놓는다 — 프로파일러가 더 오래 산다.
        _traceRecorder.stopSlowFrameCapture();
        resetToolState();
        const AssetLoadProfilerSubsystem* const pAssetLoadProfiler = gv_assetLoadReport != 0 ? engine::EngineScopeUtil::findSubsystem<AssetLoadProfilerSubsystem>() : nullptr;
        if ( pAssetLoadProfiler != nullptr )
            pAssetLoadProfiler->report( "session" );
    }

    void ProfilerLaunchSubsystem::onFrameBegin()
    {
        _frameBeginNanos = static_cast<uint64>( MonotonicClock::now().count() );
    }

    void ProfilerLaunchSubsystem::onFrameEnd()
    {
        const uint64 frameEndNanos = static_cast<uint64>( MonotonicClock::now().count() ); // 저장에 든 시간은 프레임 본문이 아니라 먼저 잰다
        _traceRecorder.updateRecording();
        if ( _frameBeginNanos == 0 )
            return;
        _traceRecorder.updateSlowFrameCapture( gv_traceSlowTickMs, _frameBeginNanos, frameEndNanos );
    }

    ProfilerLaunchSubsystem::CommandWord ProfilerLaunchSubsystem::parseCommandWord( string_view word, bool& outbRecordingOn )
    {
        if ( word == "save" )
            return CommandWord::Save;
        if ( word == "record" )
            return CommandWord::Record;
        if ( word == "merge" )
            return CommandWord::Merge;
        return StringUtil::tryParseBool( word, outbRecordingOn ) ? CommandWord::Switch : CommandWord::Unknown;
    }

    SW_DEV_COMMAND( ProfileTrace, "profile.trace",
                    "profile.trace on|off | save [<path>] [<frames>] | record <seconds> [<path>] [<budget>] | merge <out> <in1> <in2> [...]",
                    "Save the profiler timeline as a Chrome trace (.trace.json), or merge traces of several processes into one",
                    &ProfilerLaunchSubsystemInternal::runTrace );
} // namespace sw
