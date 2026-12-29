#include "pch.h"

#include "Dev/Tools/AssetReload/ConfigHotReloadSubsystem.h"

#include "Core/File/FileUtil.h"
#include "Core/File/PathUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Tools/AssetReload/HotReloadTrackerSubsystem.h"
#include "Dev/Tools/FileWatch/FileChangeWatcher.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/ContentHash.h"
#include "Engine/System/Config/ConfigSubsystem.h"

#include "sw/config/ConfigConstants.h"

namespace sw
{
    ConfigHotReloadSubsystem::ConfigHotReloadSubsystem( ConfigSubsystem& configManager, FileChangeWatcher& fileWatch )
        : _configManager{ configManager }
        , _fileWatch{ fileWatch }
        , _configWatch{}
        , _fileHandlers{}
        , _mapSavedFile{}
    {
    }

    ConfigHotReloadSubsystem::~ConfigHotReloadSubsystem()
    {
        shutdownSubsystem();
    }

    SubsystemInitResult ConfigHotReloadSubsystem::initializeSubsystem()
    {
        const AbsolutePath configFolder = ProcessRoots::get()._project.join( config::kDirConfig );
        if ( FileUtil::isFolder( configFolder ) == false )
        {
            SW_LOG_INFO_ID( "ConfigReload.ConfigReloadOffNo", "Config reload is off - no config folder at %#", configFolder.c_str() );
            return SubsystemInitResult::Succeeded;
        }
        // 걸지 못하면 빈 구독이다 — 개발 도구 하나 때문에 기동을 멈추지 않는다(감시 창구가 이유를 남겼다).
        _configWatch = _fileWatch.watch( configFolder, ScanDepth::Recursive, { ".json" }, SW_DELEGATE_METHOD( FileChangeDelegate, &ConfigHotReloadSubsystem::onConfigFileChanged, this ) );
        return SubsystemInitResult::Succeeded;
    }

    void ConfigHotReloadSubsystem::shutdownSubsystem()
    {
        _configWatch.reset();
    }

    span<const utf8* const> ConfigHotReloadSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { ConfigSubsystem::kSubsystemName };
        return kArrDependency;
    }

    Subscription ConfigHotReloadSubsystem::registerFileHandler( const ConfigFileReloadDelegate& handler )
    {
        return _fileHandlers.add( handler );
    }

    ReloadResult ConfigHotReloadSubsystem::reloadChangedFile( const DiskPath& filePath )
    {
        // 다시 읽기 전에 본다 — 읽은 뒤에 보면 그 사이 바깥 도구가 쓴 내용을 반영했다고 기억해, 그 쓰기의 감시 사건을 건너뛰고 옛 값으로 돈다.
        const optional<SavedFileState> savedFile = SavedFileState::read( filePath );
        const ReloadResult             result    = reloadAndRecord( filePath );
        if ( result == ReloadResult::NotTracked )
            return result;
        // 그 저장의 감시 사건이 같은 파일을 한 번 더 읽지 않게 기억한다. 실패도 기억한다(같은 깨진 파일을 두 번 알리지 않는다).
        // 읽지 못한 파일은 앞선 기억도 지운다. 감시가 알리는 다음 변경을 다시 읽는다.
        const string pathKey = PathUtil::makeComparableDiskPath( filePath.str() ).str();
        if ( savedFile.has_value() )
            _mapSavedFile[pathKey] = *savedFile;
        else
            _mapSavedFile.erase( pathKey );
        return result;
    }

    optional<ConfigHotReloadSubsystem::SavedFileState> ConfigHotReloadSubsystem::SavedFileState::read( const DiskPath& filePath )
    {
        // 시각을 내용보다 먼저 본다 — 그 사이의 쓰기는 시각이 달라 다시 읽힌다.
        SavedFileState state;
        if ( FileUtil::tryGetFileStat( filePath, state._fileStat ) == false )
            return nullopt;
        const expected<uint64> contentHash = ContentHash::computeFile( filePath );
        if ( contentHash.has_value() == false )
            return nullopt;
        state._contentHash = *contentHash;
        return state;
    }

    ReloadResult ConfigHotReloadSubsystem::reloadAndRecord( const DiskPath& filePath )
    {
        const string_view fullPath = filePath.str();
        const Stopwatch   stopwatch;
        // 호스트 설정이 먼저이고, 아니면 처음 맡은 처리기다. 모르는 파일은 NotTracked 로 지나간다.
        ReloadResult result = _configManager.reloadConfigFile( fullPath );
        if ( result == ReloadResult::NotTracked )
        {
            (void)_fileHandlers.broadcastUntil( [&result]( ReloadResult handlerResult )
            {
                result = handlerResult;
                return handlerResult != ReloadResult::NotTracked; // 처음 맡은 처리기에서 멈춘다
            }, fullPath );
        }
        if ( HotReloadTrackerSubsystem* const pTracker = engine::EngineScopeUtil::findSubsystem<HotReloadTrackerSubsystem>() )
        {
            pTracker->record( HotReloadType::Config, fullPath, result, "the file did not parse - see the log for the key" );
            if ( result != ReloadResult::NotTracked )
                pTracker->recordElapsed( HotReloadType::Config, stopwatch.getElapsed() );
        }
        // 깨진 파일은 읽는 쪽이 키 이름과 오류를 남겼다 — 이전 값으로 돈다는 것만 덧붙인다.
        if ( result == ReloadResult::Failed )
            SW_LOG_WARNING_ID( "ConfigReload.ConfigReloadKeptPrevious", "Config reload kept the previous values - fix and save %# again", filePath.c_str() );
        return result;
    }

    bool ConfigHotReloadSubsystem::isSavedFile( const DiskPath& filePath ) const
    {
        const auto itSaved = _mapSavedFile.find( PathUtil::makeComparableDiskPath( filePath.str() ).str() );
        if ( itSaved == _mapSavedFile.end() )
            return false;
        const optional<SavedFileState> currentFile = SavedFileState::read( filePath );
        if ( currentFile.has_value() == false )
            return false; // 읽지 못한 파일은 반영했다고 보지 않는다
        const SavedFileState& savedFile = itSaved->second;
        return currentFile->_fileStat == savedFile._fileStat && currentFile->_contentHash == savedFile._contentHash;
    }

    void ConfigHotReloadSubsystem::onConfigFileChanged( const vector<FileChangeEvent>& listEvent )
    {
        // 설정 파일은 몇십 개이고 다시 읽기가 메인 스레드의 설정 값을 바꾸므로, 묶음을 받은 자리에서 차례로 읽는다.
        for ( const FileChangeEvent& changeEvent : listEvent )
        {
            if ( changeEvent._action == FileWatcherAction::Removed )
                continue;
            const AbsolutePath filePath = changeEvent.makePath();
            if ( isSavedFile( filePath ) )
                continue; // 저장한 쪽이 이미 반영한 파일이다 — 같은 저장의 늦은 사건
            // 저장 뒤 바깥에서 또 썼다. 기억은 이제 쓸 데가 없다(없으면 지울 것도 없다).
            _mapSavedFile.erase( PathUtil::makeComparableDiskPath( filePath.str() ).str() );
            (void)reloadAndRecord( filePath ); // 결과는 집계와 로그가 남겼다
        }
    }
} // namespace sw
