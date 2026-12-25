#include "pch.h"

#include "Dev/Tools/Module/HotReload/ModuleCompiler.h"

#include "Core/Concurrency/thread.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/Process/Process.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Tools/DevToolsThreadAccess.h"
#include "Dev/Tools/Module/HotReload/ModuleBuildWatch.h"

#include "Engine/System/Config/GameSelection.h"

#include "sw/config/ConfigConstants.h"

namespace sw
{
    ModuleBuildProcessSlot::ModuleBuildProcessSlot()
        : _mutex{}
        , _pProcess{ nullptr }
    {
    }

    ModuleBuildProcessSlot::~ModuleBuildProcessSlot() = default;

    void ModuleBuildProcessSlot::publish( unique_ptr<Process> process, const StopToken& stopToken )
    {
        ScopedLock<mutex> lock{ _mutex };
        _pProcess = std::move( process );
        // 취소는 정지 요청을 먼저 올리고 칸을 본다 — 칸이 비어 있던 사이에 온 취소는 여기서 본다.
        if ( _pProcess != nullptr && stopToken.isStopRequested() )
            (void)_pProcess->terminate( 1 ); // 끝나지 않았어도 `waitAndRelease` 가 기다린다
    }

    void ModuleBuildProcessSlot::terminate()
    {
        ScopedLock<mutex> lock{ _mutex };
        if ( _pProcess != nullptr )
            (void)_pProcess->terminate( 1 ); // 이미 끝난 프로세스면 false 다 — 기다리는 쪽이 종료 코드를 받는다
    }

    Process* ModuleBuildProcessSlot::findProcess() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _pProcess.get();
    }

    expected<int32> ModuleBuildProcessSlot::waitAndRelease()
    {
        Process* const pProcess = findProcess();
        if ( pProcess == nullptr )
            return unexpected( Error{ ErrorKind::NotFound, "no build process was running" } );
        // 잠금 밖에서 기다린다. 칸은 이 스레드만 비우므로 기다리는 동안 프로세스가 살고, `terminate` 는 그 사이에도 끊는다(`Process::terminate` 는 `waitForExit` 과 겹쳐도 된다).
        expected<int32> waited = pProcess->waitForExit();
        {
            ScopedLock<mutex> lock{ _mutex };
            _pProcess.reset();
        }
        return waited;
    }

    ModuleCompiler::ModuleCompiler( ModuleBuildWatch& buildWatch )
        : _buildWatch{ buildWatch }
        , _currentProcess{}
        , _workerThread{}
        , _buildTimer{}
        , _targetName{}
        , _mutex{}
        , _buildState{ BuildState::Idle }
        , _bBlockedByLoadedBinary{ 0 }
        , _lastExitCode{ 0 }
        , _lastDurationSec{ 0.0f }
        , _bIsCompiling{ false }
    {
    }

    ModuleCompiler::~ModuleCompiler()
    {
        shutdown();
    }

    void ModuleCompiler::shutdown()
    {
        ModuleCompiler::cancel();
        if ( _workerThread.joinable() )
            _workerThread.join();
    }

    string ModuleCompiler::resolveBuildTarget( string_view moduleName )
    {
        // 게임 모듈은 모듈 이름(`SWGame` — 산출물 Bin/Modules/SWGame)과 빌드 대상 이름이 다르다: 게임 팩마다 `SWGame_<게임>`(`sw_add_game_module`).
        // 모듈 이름을 그대로 넘기면 ninja 가 "unknown target 'SWGame'" 으로 진다(에디터 Compile · `<RebuildModule name="SWGame">`).
        if ( moduleName == kGameModuleName )
        {
            StringBuilder<constant::buffer::kMax128> target;
            target.appendFormat( "%#_%#", kGameModuleName, GameSelection::getName() );
            return target.toString();
        }
        return string( moduleName );
    }

    bool ModuleCompiler::compileModule( string_view moduleName )
    {
        const string targetName = resolveBuildTarget( moduleName );
        if ( _bIsCompiling.load( std::memory_order_relaxed ) )
        {
            SW_LOG_WARNING_ID( "ModuleCompiler.CompilationAlreadyProgressTarget", "Compilation is already in progress (target: %#)", getTargetName().c_str() ); // 이름은 잠금 아래에서 복사한다
            return false;
        }

        if ( _workerThread.joinable() )
            _workerThread.join();

        {
            ScopedLock<mutex> lock{ _mutex };
            _targetName = string( targetName );
        }

        _bBlockedByLoadedBinary.store( 0, std::memory_order_relaxed );
        _bIsCompiling.store( true, std::memory_order_relaxed );
        _buildState.store( BuildState::Compiling, std::memory_order_relaxed );
        _buildTimer.restart();
        // 빌드가 쓰는 모듈을 하나씩 올리지 않게 감시를 멈춘다 — 끝나면 `runBuildThread` 가 결과를 넘긴다.
        _buildWatch.notifyBuildStarted();

        _workerThread = sw::thread( DevToolsThreadAccess::getKey(), "ModuleCompiler", &ModuleCompiler::runBuildThread, this, string( moduleName ), string( targetName ), Memory::getCurrentMemoryTag() );
        return true;
    }

    bool ModuleCompiler::compileAll()
    {
        return compileModule( "" );
    }

    void ModuleCompiler::cancel()
    {
        if ( _bIsCompiling.load( std::memory_order_relaxed ) == false )
            return;

        _workerThread.request_stop(); // 빌드 스레드가 결과를 "취소" 로 적는다. 아직 칸에 넣지 않은 빌드는 넣을 때 이 요청을 본다
        _currentProcess.terminate();
    }

    float32 ModuleCompiler::getElapsedSeconds() const
    {
        if ( _bIsCompiling.load( std::memory_order_relaxed ) == false )
            return _lastDurationSec.load( std::memory_order_relaxed );

        return _buildTimer.getElapsed().toSecondsFloat32();
    }

    string ModuleCompiler::getTargetName() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _targetName;
    }

    AbsolutePath ModuleCompiler::findBuildFolder()
    {
        // 빌드 트리는 바이너리 폴더(Bin)의 부모다. 없으면(패키지 · 복사한 바이너리) 빈 글 - Bin 으로 물러나면 `cmake --build` 가 엉뚱한 이유로 진다.
        const AbsolutePath parentDir  = ProcessRoots::get()._binary.getParent();
        const bool         bBuildTree = FileUtil::isRegularFile( parentDir.join( "build.ninja" ) ) || FileUtil::isRegularFile( parentDir.join( "CMakeCache.txt" ) );
        return bBuildTree ? parentDir : AbsolutePath{};
    }

    vector<string> ModuleCompiler::makeBuildArguments( const AbsolutePath& buildDir, string_view targetName )
    {
        vector<string> listArgument{ "--build", buildDir.str() };
        if ( targetName.empty() == false ) // 전체 빌드에는 스탬프 대상이 이미 든다(ALL)
        {
            listArgument.push_back( "--target" );
            listArgument.push_back( string( targetName ) );
            listArgument.push_back( config::kTargetModuleBuildMarker );
        }
        return listArgument;
    }

    void ModuleCompiler::failBeforeBuild( const string& moduleName )
    {
        _buildState.store( BuildState::Failed, std::memory_order_relaxed );
        _lastExitCode.store( kNoExitCode, std::memory_order_relaxed );
        notifyBuildFinished( false, moduleName );
        _bIsCompiling.store( false, std::memory_order_relaxed );
    }

    void ModuleCompiler::relayBuildOutput()
    {
        string         outputLine;
        Process* const pProcess = _currentProcess.findProcess();
        while ( pProcess != nullptr && pProcess->readOutputLine( outputLine ) )
        {
            if ( outputLine.empty() )
                continue;

            // 이미 로드된 DLL 을 다시 링크하려다 막힌 경우다. 링커 메시지만으로는 원인이 보이지 않으므로 따로 표시해 두고, 아래에서
            // 사람이 읽을 수 있는 설명을 남긴다. 핫 리로드로 고칠 수 없는 상황(엔진 자체가 바뀜)이라 다시 시작해야 한다는 것이 요점이다.
            if ( outputLine.find( "failed to write output" ) != string::npos && outputLine.find( "permission denied" ) != string::npos )
                _bBlockedByLoadedBinary.store( 1, std::memory_order_relaxed );

            const bool bIsErrorLine = outputLine.find( "FAILED:" ) != string::npos || outputLine.find( "error:" ) != string::npos || outputLine.find( "Error" ) != string::npos;
            if ( bIsErrorLine )
                SW_LOG_ERROR_ID( "ModuleCompiler.CompilerError", "%#", outputLine.c_str() );
            else if ( outputLine.find( "warning:" ) != string::npos || outputLine.find( "Warning" ) != string::npos )
                SW_LOG_WARNING_ID( "ModuleCompiler.CompilerWarning", "%#", outputLine.c_str() );
            else
                SW_LOG_INFO_ID( "ModuleCompiler.CompilerOutput", "%#", outputLine.c_str() );
        }
    }

    bool ModuleCompiler::recordBuildResult( const string& targetDisplayName, const StopToken& stopToken )
    {
        const expected<int32> waited      = _currentProcess.waitAndRelease();
        const float64         durationSec = _buildTimer.getElapsed().toSeconds();

        if ( waited.has_value() == false )
            SW_LOG_ERROR_ID( "ModuleCompiler.BuildWaitFailed", "Could not wait for the build process (target: %#): %#", targetDisplayName.c_str(), waited.error() );
        // `IModuleCompiler::getLastExitCode` 는 C-ABI 계약이라 정수다 — 기다리지 못한 빌드는 `kNoExitCode` 로 알린다(로그가 까닭을 남겼다).
        const int32 exitCode = waited.has_value() ? *waited : kNoExitCode;
        _lastDurationSec.store( static_cast<float32>( durationSec ), std::memory_order_relaxed );
        _lastExitCode.store( exitCode, std::memory_order_relaxed );

        if ( stopToken.isStopRequested() )
        {
            _buildState.store( BuildState::Failed, std::memory_order_relaxed );
            SW_LOG_WARNING_ID( "ModuleCompiler.CompilationCancelledUser", "Compilation was cancelled by user." );
            return false;
        }
        if ( exitCode == 0 )
        {
            _buildState.store( BuildState::Success, std::memory_order_relaxed );
            SW_LOG_INFO_ID( "ModuleCompiler.CompilationSucceededTarget", "Compilation succeeded in %#s (target: %#)!", Fmt( static_cast<float64>( durationSec ), Format().precision( 2 ) ), targetDisplayName.c_str() );
            return true;
        }
        _buildState.store( BuildState::Failed, std::memory_order_relaxed );
        if ( _bBlockedByLoadedBinary.load( std::memory_order_relaxed ) != 0 )
        {
            SW_LOG_ERROR_ID( "ModuleCompiler.CompilationFailedTargetBinary", "Compilation failed (target: %#): a binary cannot be replaced because it is already running. "
                                                                             "Hot reload can only replace plugin modules; a change that requires relinking the engine itself needs a restart.",
                             targetDisplayName.c_str() );
        }
        else
        {
            SW_LOG_ERROR_ID( "ModuleCompiler.CompilationFailedExitCode", "Compilation failed with exit code %# (target: %#)", exitCode, targetDisplayName.c_str() );
        }
        return false;
    }

    void ModuleCompiler::runBuildThread( const string& moduleName, const string& targetName, MemoryTag memoryTag, const StopToken& stopToken )
    {
        // 이 스레드의 할당은 빌드를 요청한 쪽의 용도로 센다.
        const ScopedMemoryTag threadMemoryTag{ memoryTag };
        const AbsolutePath    buildDir = findBuildFolder();
        if ( buildDir.empty() || FileUtil::isFolder( buildDir ) == false )
        {
            SW_LOG_ERROR_ID( "ModuleCompiler.NoCMakeBuildTree", "No CMake build tree (build.ninja / CMakeCache.txt) next to the binary folder '%#' - this build cannot compile modules", ProcessRoots::get()._binary.str() );
            failBeforeBuild( moduleName );
            return;
        }

        const string targetDisplayName = targetName.empty() ? "all" : targetName;
        SW_LOG_INFO_ID( "ModuleCompiler.StartingCompilationTargetBuild", "Starting compilation for target '%#' (Build dir: %#)...", targetDisplayName.c_str(), buildDir.c_str() );

        const ProcessCommand command = ProcessCommand::fromSearchPath( "cmake", makeBuildArguments( buildDir, targetName ) );

        ProcessParams params{};
        params._workingFolder = buildDir.str();
        params._bCreateWindow = false;

        unique_ptr<Process> pProcess = make_unique<Process>();
        if ( pProcess->launch( command, params ) == false )
        {
            SW_LOG_ERROR_ID( "ModuleCompiler.FailedLaunchCMakeProcess", "Failed to launch CMake process! Command: %#", command.toCommandLine() );
            failBeforeBuild( moduleName );
            return;
        }

        _currentProcess.publish( std::move( pProcess ), stopToken );
        relayBuildOutput();
        const bool bSucceeded = recordBuildResult( targetDisplayName, stopToken );
        // 매니저에는 리로드할 모듈 이름을 넘긴다 — 빌드 대상(`SWGame_<게임>`)으로 넘기면 모듈 표에 없어 교체가 걸리지 않았다(play_reload 170 초 대기).
        notifyBuildFinished( bSucceeded, moduleName );
        _bIsCompiling.store( false, std::memory_order_relaxed );
    }

    void ModuleCompiler::notifyBuildFinished( bool bSucceeded, const string& moduleName )
    {
        // 빌드 스레드다 — 리로드는 여기서 하지 않고 넘기기만 한다. 게임 스레드의 `ModuleHotReloadManager::update` 가 처리한다.
        _buildWatch.notifyBuildFinished( bSucceeded, moduleName );
    }
} // namespace sw
