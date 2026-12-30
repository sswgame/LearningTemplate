#include "pch.h"

#include "Dev/Tools/Module/HotReload/ModuleBuildWatch.h"

#include "Core/File/FileUtil.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Tools/FileWatch/FileChangeWatcher.h"

#include "sw/config/ConfigConstants.h"

namespace sw
{
    ModuleBuildWatch::ModuleBuildWatch( FileChangeWatcher& fileWatch )
        : _fileWatch{ fileWatch }
        , _moduleFolderWatch{}
        , _buildMarkerPath{}
        , _seenBuildToken{}
        , _buildMutex{}
        , _buildEvent{}
        , _buildFinished{ MonotonicNanoseconds::min() }
        , _bRebuiltModulesPending{ SW_FALSE }
        , _bModuleFolderChanged{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void ModuleBuildWatch::watchModuleFolder( const AbsolutePath& moduleDir )
    {
        _buildMarkerPath = moduleDir.join( config::kFileModuleBuildMarker );
        if ( readBuildToken( _buildMarkerPath, _seenBuildToken ) == false )
            SW_LOG_WARNING_ID( "ModuleHotReloadManager.MissingOutsideBuildsNot", "%# is missing - outside builds are not reloaded until the build tree is configured (sw_add_module_build_stamp)", _buildMarkerPath.str() );
        _moduleFolderWatch = _fileWatch.watch( moduleDir, ScanDepth::TopOnly, {}, SW_DELEGATE_METHOD( FileChangeDelegate, &ModuleBuildWatch::onModuleFolderChanged, this ) );
        if ( _moduleFolderWatch.isActive() == false )
            SW_LOG_ERROR_ID( "ModuleHotReloadManager.FailedWatchModuleDirectory", "Failed to watch the module directory %# - outside builds are not reloaded", moduleDir.str() );
    }

    void ModuleBuildWatch::notifyBuildStarted()
    {
        scoped_lock<mutex> lock{ _buildMutex };
        _buildEvent._bInProgress = true;
    }

    void ModuleBuildWatch::notifyBuildFinished( bool bSucceeded, string_view moduleName )
    {
        scoped_lock<mutex> lock{ _buildMutex };
        _buildEvent._bInProgress      = false;
        _buildEvent._bFinishedPending = true;
        _buildEvent._bSucceeded       = bSucceeded;
        _buildEvent._moduleName       = string( moduleName );
    }

    ModuleBuildPoll ModuleBuildWatch::poll()
    {
        BuildEvent event;
        {
            scoped_lock<mutex> lock{ _buildMutex };
            // 매 프레임 도는 poll 이라 끝난 빌드가 있을 때만 모듈 이름을 옮긴다(복사하지 않는다)
            event._bInProgress = _buildEvent._bInProgress;
            if ( _buildEvent._bFinishedPending )
            {
                event._bFinishedPending       = true;
                event._bSucceeded             = _buildEvent._bSucceeded;
                event._moduleName             = std::move( _buildEvent._moduleName );
                _buildEvent._bFinishedPending = false;
            }
        }

        // 이 프로세스의 빌드가 끝났으면 폴더 사건을 기다리지 않는다 — 그 빌드의 스탬프를 여기서 본 것으로 해야 늦은 사건이 같은 빌드를 다시 알리지 않는다.
        if ( _bModuleFolderChanged == SW_TRUE || event._bFinishedPending )
        {
            _bModuleFolderChanged = SW_FALSE;
            string currentToken;
            if ( readBuildToken( _buildMarkerPath, currentToken ) && currentToken != _seenBuildToken )
            {
                _seenBuildToken         = std::move( currentToken );
                _bRebuiltModulesPending = SW_TRUE;
                recordBuildFinished();
            }
        }

        ModuleBuildPoll result;
        result._bInProgress = event._bInProgress;
        if ( event._bFinishedPending )
        {
            result._bFinished          = true;
            result._bSucceeded         = event._bSucceeded;
            result._finishedModuleName = std::move( event._moduleName );
            if ( event._bSucceeded )
            {
                recordBuildFinished(); // 대기 구간의 시작(디바운스 · 리로드 잡음을 지나 연쇄가 시작할 때까지)
                // 바깥 빌드의 스탬프와 같은 길로 넘긴다 — 꺼내기 전에 다음 빌드가 시작됐으면 그 빌드가 끝난 뒤다(쓰는 도중의 모듈을 올리지 않는다).
                _bRebuiltModulesPending = SW_TRUE;
            }
            else
            {
                // 앞선 빌드가 미뤄 둔 신호도 버린다 — 진 빌드가 그 모듈을 반쯤 다시 썼을 수 있다. 원본의 도장은 로드한 것과 다른 채라 다음에 성공한 빌드가 올린다.
                _bRebuiltModulesPending = SW_FALSE;
                _buildFinished          = MonotonicNanoseconds::min();
            }
        }
        if ( _bRebuiltModulesPending == SW_TRUE && event._bInProgress == false )
        {
            _bRebuiltModulesPending      = SW_FALSE;
            result._bRebuiltModulesReady = true;
        }
        return result;
    }

    MonotonicNanoseconds ModuleBuildWatch::takeBuildFinishedTime()
    {
        const MonotonicNanoseconds finished = _buildFinished;
        _buildFinished                      = MonotonicNanoseconds::min();
        return finished;
    }

    bool ModuleBuildWatch::readBuildToken( const AbsolutePath& markerPath, string& outToken )
    {
        outToken.clear();
        return markerPath.empty() == false && FileUtil::readOptionalTextFile( markerPath, outToken ) == ReadResult::Read && outToken.empty() == false;
    }

    void ModuleBuildWatch::onModuleFolderChanged( const vector<FileChangeEvent>& /*listEvent*/ )
    {
        _bModuleFolderChanged = SW_TRUE; // 새 빌드인지는 `poll` 이 스탬프의 내용으로 본다
    }

    void ModuleBuildWatch::recordBuildFinished()
    {
        if ( _buildFinished == MonotonicNanoseconds::min() )
            _buildFinished = MonotonicClock::now();
    }
} // namespace sw
