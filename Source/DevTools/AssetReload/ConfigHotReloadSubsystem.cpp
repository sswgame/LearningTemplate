#include "pch.h"

#include "DevTools/AssetReload/ConfigHotReloadSubsystem.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/MonotonicClock.h"

#include "DevTools/AssetReload/HotReloadKind.h"
#include "DevTools/AssetReload/HotReloadTrackerSubsystem.h"
#include "DevTools/FileWatch/FileWatchService.h"

#include "Engine/Config/ConfigSubsystem.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Foundation/EngineSubsystems.h"

#include "sw/config/ConfigConstants.h"

namespace sw
{
    ConfigHotReloadSubsystem::ConfigHotReloadSubsystem( ConfigSubsystem& configManager, FileWatchService& fileWatch )
        : _configManager{ configManager }
        , _fileWatch{ fileWatch }
        , _configWatch{}
        , _fileHandlers{}
    {
    }

    ConfigHotReloadSubsystem::~ConfigHotReloadSubsystem()
    {
        shutdownSubsystem();
    }

    SubsystemInitResult ConfigHotReloadSubsystem::initializeSubsystem()
    {
        const AbsolutePath configFolder = ProcessRoots::get()._project.join( config::kDirConfig );
        if ( FileUtil::isDirectory( configFolder ) == false )
        {
            SW_LOG_INFO_ID( "ConfigReload.ConfigReloadOffNo", "Config reload is off - no config folder at %#", configFolder.c_str() );
            return SubsystemInitResult::Succeeded;
        }
        // 걸지 못하면 빈 구독이다 — 개발 도구 하나 때문에 기동을 멈추지 않는다(감시 창구가 이유를 남겼다).
        _configWatch = _fileWatch.watch( configFolder, FileWatchDepth::Tree, { ".json" }, SW_DELEGATE_METHOD( FileChangeDelegate, &ConfigHotReloadSubsystem::onConfigFileChanged, this ) );
        return SubsystemInitResult::Succeeded;
    }

    void ConfigHotReloadSubsystem::shutdownSubsystem()
    {
        _configWatch.reset();
    }

    span<const utf8* const> ConfigHotReloadSubsystem::getSubsystemDependencies() const
    {
        // 감시를 걸면 FileWatchService 가 첫 훑기를 태스크로 낸다 — 그 서비스는 서브시스템이 아니라 이 서브시스템이 Task 를 의존으로 든다.
        static constexpr const utf8* kArrDependency[] = { ConfigSubsystem::kSubsystemName, TaskSubsystem::kSubsystemName };
        return kArrDependency;
    }

    Subscription ConfigHotReloadSubsystem::registerFileHandler( const ConfigFileReloadDelegate& handler )
    {
        return _fileHandlers.add( handler );
    }

    ReloadResult ConfigHotReloadSubsystem::reloadChangedFile( string_view fullPath )
    {
        const ReloadResult hostResult = _configManager.reloadConfigFile( fullPath );
        if ( hostResult != ReloadResult::NotTracked )
            return hostResult;
        ReloadResult result = ReloadResult::NotTracked;
        (void)_fileHandlers.broadcastUntil( [&result]( ReloadResult handlerResult )
        {
            result = handlerResult;
            return handlerResult != ReloadResult::NotTracked; // 처음 맡은 처리기에서 멈춘다
        }, fullPath );
        return result;
    }

    void ConfigHotReloadSubsystem::onConfigFileChanged( const vector<FileChangeEvent>& listEvent )
    {
        // 설정 파일은 몇십 개이고 다시 읽기가 메인 스레드의 설정 값을 바꾸므로, 묶음을 받은 자리에서 차례로 읽는다.
        for ( const FileChangeEvent& changeEvent : listEvent )
        {
            if ( changeEvent._action == FileWatcherAction::Removed )
                continue;
            const string fullPath = changeEvent.makePath().str();
            // 모르는 파일은 NotTracked 로 지나간다. 깨진 파일은 읽는 쪽이 키 이름과 오류를 남겼다 — 이전 값으로 돈다는 것만 덧붙인다.
            const float64      startSeconds = MonotonicClock::nowSeconds();
            const ReloadResult result       = reloadChangedFile( fullPath );
            if ( HotReloadTrackerSubsystem* const pTracker = engine::findSubsystem<HotReloadTrackerSubsystem>() )
            {
                pTracker->record( HotReloadKind::Config, fullPath, result, "the file did not parse - see the log for the key" );
                if ( result != ReloadResult::NotTracked )
                    pTracker->recordElapsed( HotReloadKind::Config, ( MonotonicClock::nowSeconds() - startSeconds ) * static_cast<float64>( constant::time::kMillisecondsPerSecond ) );
            }
            if ( result == ReloadResult::Failed )
                SW_LOG_WARNING_ID( "ConfigReload.ConfigReloadKeptPrevious", "Config reload kept the previous values - fix and save %# again", fullPath.c_str() );
        }
    }
} // namespace sw
