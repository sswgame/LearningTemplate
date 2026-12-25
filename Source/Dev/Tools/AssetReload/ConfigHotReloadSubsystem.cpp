#include "pch.h"

#include "Dev/Tools/AssetReload/ConfigHotReloadSubsystem.h"

#include "Core/File/FileUtil.h"
#include "Core/File/PathText.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Tools/AssetReload/HotReloadTrackerSubsystem.h"
#include "Dev/Tools/FileWatch/FileChangeWatcher.h"

#include "Engine/Base/EngineSubsystems.h"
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
        , _mapSavedContentHash{}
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
        const ReloadResult result = reloadAndRecord( filePath );
        if ( result == ReloadResult::NotTracked )
            return result;
        // 저장한 쪽이 감시보다 먼저 반영했다 — 그 저장의 감시 사건이 같은 내용을 한 번 더 읽지 않게 내용을 기억한다. 실패한 내용도 기억한다(같은 깨진 파일을 두 번 알리지 않는다).
        // 읽지 못한 파일은 기억하지 않는다. 감시가 알리는 다음 변경을 다시 읽는다.
        const expected<uint64> contentHash = ContentHash::computeFile( filePath );
        if ( contentHash.has_value() )
            _mapSavedContentHash[PathText::makeComparableDiskPath( filePath.str() ).str()] = *contentHash;
        return result;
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
        if ( HotReloadTrackerSubsystem* const pTracker = engine::findSubsystem<HotReloadTrackerSubsystem>() )
        {
            pTracker->record( HotReloadKind::Config, fullPath, result, "the file did not parse - see the log for the key" );
            if ( result != ReloadResult::NotTracked )
                pTracker->recordElapsed( HotReloadKind::Config, stopwatch.getElapsed() );
        }
        // 깨진 파일은 읽는 쪽이 키 이름과 오류를 남겼다 — 이전 값으로 돈다는 것만 덧붙인다.
        if ( result == ReloadResult::Failed )
            SW_LOG_WARNING_ID( "ConfigReload.ConfigReloadKeptPrevious", "Config reload kept the previous values - fix and save %# again", filePath.c_str() );
        return result;
    }

    bool ConfigHotReloadSubsystem::isSavedContent( const DiskPath& filePath ) const
    {
        const auto itSaved = _mapSavedContentHash.find( PathText::makeComparableDiskPath( filePath.str() ).str() );
        if ( itSaved == _mapSavedContentHash.end() )
            return false;
        const expected<uint64> contentHash = ContentHash::computeFile( filePath );
        return contentHash.has_value() && *contentHash == itSaved->second; // 읽지 못한 파일은 반영했다고 보지 않는다
    }

    void ConfigHotReloadSubsystem::onConfigFileChanged( const vector<FileChangeEvent>& listEvent )
    {
        // 설정 파일은 몇십 개이고 다시 읽기가 메인 스레드의 설정 값을 바꾸므로, 묶음을 받은 자리에서 차례로 읽는다.
        for ( const FileChangeEvent& changeEvent : listEvent )
        {
            if ( changeEvent._action == FileWatcherAction::Removed )
                continue;
            const AbsolutePath filePath = changeEvent.makePath();
            if ( isSavedContent( filePath ) )
                continue; // 저장한 쪽이 이미 반영한 내용이다 — 같은 저장의 늦은 사건
            // 저장 뒤 바깥에서 또 바뀌었다. 기억을 지워 다음 같은 내용도 다시 읽는다(기억이 없으면 지울 것도 없다).
            _mapSavedContentHash.erase( PathText::makeComparableDiskPath( filePath.str() ).str() );
            (void)reloadAndRecord( filePath ); // 결과는 집계와 로그가 남겼다
        }
    }
} // namespace sw
