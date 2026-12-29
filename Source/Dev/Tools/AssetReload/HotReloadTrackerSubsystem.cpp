#include "pch.h"

#include "Dev/Tools/AssetReload/HotReloadTrackerSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/Duration.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct HotReloadTrackerSubsystemInternal
        {
            /** @brief 까닭은 첫 줄만 남긴다(셰이더 오류는 수십 줄이다 — 전문은 로그에 있다). */
            static string_view takeFirstLine( string_view text )
            {
                const size_t lineEnd = text.find_first_of( "\r\n" );
                return lineEnd == string_view::npos ? text : text.substr( 0, lineEnd );
            }

            static bool isLaterRequest( const HotReloadTrackerEntry& left, const HotReloadTrackerEntry& right ) { return left._lastRequestSequence > right._lastRequestSequence; }

            /** @brief 추적기가 서 있으면 @p read 로 값을 채웁니다. 없으면(리로드 주인이 없는 호스트) 값이 없습니다. 아래 감시 값이 모두 이 한 길로 읽는다. */
            template <typename TRead>
            [[nodiscard]] static bool readFromTracker( float64& outValue, TRead read )
            {
                const HotReloadTrackerSubsystem* const pTracker = engine::EngineScopeUtil::findSubsystem<HotReloadTrackerSubsystem>();
                if ( pTracker == nullptr )
                    return false;
                outValue = read( *pTracker );
                return true;
            }

            /** @brief 감시 값 `DevTools.ReloadAssetCount` — 이 실행에서 결과를 적은 에셋 경로 수입니다(성공 · 실패 모두). */
            [[nodiscard]] static bool tryGetAssetCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return readFromTracker( outValue, []( const HotReloadTrackerSubsystem& tracker )
                { return static_cast<float64>( tracker.countPaths( HotReloadType::Asset ) ); } );
            }

            /** @brief 감시 값 `Reload.StaleCount` — 마지막 리로드가 실패해 이전 값으로 도는 경로 수입니다. */
            [[nodiscard]] static bool tryGetStaleCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return readFromTracker( outValue, []( const HotReloadTrackerSubsystem& tracker )
                { return static_cast<float64>( tracker.countStale() ); } );
            }

            /** @brief 감시 값 `Reload.FailedCount` — 이 실행의 리로드 실패 수(모든 길)입니다. */
            [[nodiscard]] static bool tryGetFailedCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return readFromTracker( outValue, []( const HotReloadTrackerSubsystem& tracker )
                { return static_cast<float64>( tracker.getFailedCount() ); } );
            }

            /** @brief 감시 값 `Reload.Count.<길>` — 그 길에서 적은 결과 수(성공 · 실패)입니다. */
            template <HotReloadType kSource>
            [[nodiscard]] static bool readAttemptCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return readFromTracker( outValue, []( const HotReloadTrackerSubsystem& tracker )
                { return static_cast<float64>( tracker.getAttemptCount( kSource ) ); } );
            }

            /** @brief 감시 값 `Reload.LastMs.<길>` — 그 길의 마지막 리로드에 걸린 시간(ms)입니다. */
            template <HotReloadType kSource>
            [[nodiscard]] static bool readLastElapsedMs( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return readFromTracker( outValue, []( const HotReloadTrackerSubsystem& tracker )
                { return tracker.getLastElapsedMs( kSource ); } );
            }

            /** @brief 감시 값 `Reload.Last<단계>Ms.Module` — 마지막 모듈 연쇄 리로드의 한 단계 시간(ms)입니다. */
            template <Duration ModuleReloadPhases::* kPhase>
            [[nodiscard]] static bool readModulePhaseMs( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return readFromTracker( outValue, []( const HotReloadTrackerSubsystem& tracker )
                { return tracker.getLastModulePhases().getPhaseMilliseconds( kPhase ); } );
            }

            static uint32 toIndex( HotReloadType source ) { return static_cast<uint32>( source ); }

            /** @brief `reload.status [stale|clear]` — 리로드 결과 표(Output Log · 게임 콘솔이 같다). */
            static DevCommandResult runStatus( const vector<string>& listArgument )
            {
                HotReloadTrackerSubsystem* const pTracker = engine::EngineScopeUtil::findSubsystem<HotReloadTrackerSubsystem>();
                if ( pTracker == nullptr )
                    return DevCommandFailure::make( "reload.status: the reload tracker is not running in this host" );
                const string_view option = listArgument.empty() ? string_view{} : string_view( listArgument[0] );
                if ( option == "clear" )
                {
                    pTracker->clear();
                    return DevCommandReply::ok( "reload.status: cleared" );
                }
                if ( option.empty() == false && option != "stale" )
                    return DevCommandFailure::invalidArguments();
                return DevCommandReply::ok( pTracker->formatReport( option == "stale" ? HotReloadReportFilter::StaleOnly : HotReloadReportFilter::All ) );
            }
        };
    } // namespace

    HotReloadTrackerSubsystem::HotReloadTrackerSubsystem()
        : _mutex{}
        , _listEntry{}
        , _sequenceAllocator{}
        , _arrAttemptCount{}
        , _arrLastElapsed{}
        , _lastModulePhases{}
        , _failedCount{ 0 }
    {
    }

    void HotReloadTrackerSubsystem::record( HotReloadType source, string_view path, ReloadResult result, string_view reason )
    {
        if ( result == ReloadResult::NotTracked )
            return;
        scoped_lock<mutex>     lock{ _mutex };
        const uint64           sequence = _sequenceAllocator.allocate();
        HotReloadTrackerEntry* pEntry   = nullptr;
        for ( HotReloadTrackerEntry& entry : _listEntry )
        {
            if ( entry._source == source && entry._path == path )
            {
                pEntry = &entry;
                break;
            }
        }
        if ( pEntry == nullptr )
        {
            if ( _listEntry.size() >= kMaxPathCount )
            {
                // 고정 용량 — 가장 오래 소식이 없던 경로를 밀어낸다(낡은 경로도 오래 묵으면 밀린다: 다시 바뀌면 다시 적힌다).
                auto itOldest = _listEntry.begin();
                for ( auto it = _listEntry.begin(); it != _listEntry.end(); ++it )
                {
                    if ( it->_lastRequestSequence < itOldest->_lastRequestSequence )
                        itOldest = it;
                }
                _listEntry.erase( itOldest );
            }
            _listEntry.push_back( HotReloadTrackerEntry{} );
            pEntry          = &_listEntry.back();
            pEntry->_source = source;
            pEntry->_path   = string( path );
        }
        pEntry->_lastRequestSequence = sequence;
        pEntry->_lastResult          = result;
        ++pEntry->_attemptCount;
        ++_arrAttemptCount[HotReloadTrackerSubsystemInternal::toIndex( source )];
        if ( result == ReloadResult::Reloaded )
        {
            pEntry->_appliedSequence = sequence;
            pEntry->_reason.clear();
        }
        else
        {
            ++pEntry->_failureCount;
            ++_failedCount;
            pEntry->_reason = string( HotReloadTrackerSubsystemInternal::takeFirstLine( reason ) );
        }
    }

    void HotReloadTrackerSubsystem::recordBatch( HotReloadType source, const vector<ReloadBatchResult>& listResult )
    {
        // 경로마다 가장 나쁜 결과로 접는다(처음 나온 차례를 지킨다 — 표의 차례가 묶음 안 차례다).
        // 셰이더 묶음은 경로가 수천이라 접힌 목록을 선형으로 찾으면 묶음 크기의 제곱이다 — 경로 → 접힌 자리 표로 찾는다(키는 listResult 의 글을 본다).
        vector<ReloadBatchResult>          listFolded;
        unordered_map<string_view, size_t> mapFoldedIndex;
        listFolded.reserve( listResult.size() );
        mapFoldedIndex.reserve( listResult.size() );
        for ( const ReloadBatchResult& result : listResult )
        {
            const auto [itFolded, bAdded] = mapFoldedIndex.try_emplace( string_view( result._path ), listFolded.size() );
            if ( bAdded )
            {
                listFolded.push_back( result );
                continue;
            }
            ReloadBatchResult* const pFolded = &listFolded[itFolded->second];
            if ( result._type > pFolded->_type )
            {
                pFolded->_type   = result._type;
                pFolded->_reason = result._reason;
            }
        }
        for ( const ReloadBatchResult& folded : listFolded )
        {
            if ( folded._type == ChangeResult::Failed )
                record( source, folded._path, ReloadResult::Failed, folded._reason );
            else if ( folded._type == ChangeResult::Changed || isStale( source, folded._path ) )
                record( source, folded._path, ReloadResult::Reloaded ); // 모두 같은 바이트면 되돌린 파일이다 — 갱신은 아니지만 낡음은 풀린다. 낡지 않은 경로는 적지 않는다
        }
    }

    bool HotReloadTrackerSubsystem::isStale( HotReloadType source, string_view path ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        for ( const HotReloadTrackerEntry& entry : _listEntry )
        {
            if ( entry._source == source && entry._path == path )
                return entry.isStale();
        }
        return false;
    }

    void HotReloadTrackerSubsystem::recordElapsed( HotReloadType source, Duration elapsed )
    {
        scoped_lock<mutex> lock{ _mutex };
        _arrLastElapsed[HotReloadTrackerSubsystemInternal::toIndex( source )] = elapsed;
    }

    void HotReloadTrackerSubsystem::recordModulePhases( const ModuleReloadPhases& phases )
    {
        scoped_lock<mutex> lock{ _mutex };
        _lastModulePhases = phases;
    }

    ModuleReloadPhases HotReloadTrackerSubsystem::getLastModulePhases() const
    {
        scoped_lock<mutex> lock{ _mutex };
        return _lastModulePhases;
    }

    uint32 HotReloadTrackerSubsystem::getAttemptCount( HotReloadType source ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        return _arrAttemptCount[HotReloadTrackerSubsystemInternal::toIndex( source )];
    }

    uint32 HotReloadTrackerSubsystem::getFailedCount() const
    {
        scoped_lock<mutex> lock{ _mutex };
        return _failedCount;
    }

    float64 HotReloadTrackerSubsystem::getLastElapsedMs( HotReloadType source ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        return _arrLastElapsed[HotReloadTrackerSubsystemInternal::toIndex( source )].toKeyUnit( constant::time::kNanosecondsPerMillisecond );
    }

    vector<HotReloadTrackerEntry> HotReloadTrackerSubsystem::copyEntries() const
    {
        vector<HotReloadTrackerEntry> listCopy;
        {
            scoped_lock<mutex> lock{ _mutex };
            listCopy = _listEntry;
        }
        VectorUtil::sort( listCopy, &HotReloadTrackerSubsystemInternal::isLaterRequest );
        return listCopy;
    }

    uint32 HotReloadTrackerSubsystem::countStale() const
    {
        scoped_lock<mutex> lock{ _mutex };
        uint32             count = 0;
        for ( const HotReloadTrackerEntry& entry : _listEntry )
        {
            if ( entry.isStale() )
                ++count;
        }
        return count;
    }

    uint32 HotReloadTrackerSubsystem::countPaths( HotReloadType source ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        uint32             count = 0;
        for ( const HotReloadTrackerEntry& entry : _listEntry )
        {
            if ( entry._source == source )
                ++count;
        }
        return count;
    }

    string HotReloadTrackerSubsystem::formatReport( HotReloadReportFilter filter ) const
    {
        const vector<HotReloadTrackerEntry> listEntry = copyEntries();
        uint32                              stale     = 0;
        for ( const HotReloadTrackerEntry& entry : listEntry )
        {
            if ( entry.isStale() )
                ++stale;
        }
        StringBuilder<constant::buffer::kMax1024> text;
        text.appendFormat( "reload.status: %# path(s), %# stale (running on previous values)", static_cast<uint64>( listEntry.size() ), stale );
        for ( const HotReloadTrackerEntry& entry : listEntry )
        {
            if ( filter == HotReloadReportFilter::StaleOnly && entry.isStale() == false )
                continue;
            text.appendFormat( "\n  %#%#%# attempts=%# failures=%#", EnumNameCache::getEnumName( entry._source ), entry.isStale() ? " STALE " : " OK    ", entry._path, entry._attemptCount, entry._failureCount );
            if ( entry._appliedSequence == 0 )
                text.append( " applied=never" );
            else
                text.appendFormat( " applied=#%#", entry._appliedSequence );
            if ( entry._reason.empty() == false )
                text.appendFormat( " - %#", entry._reason );
        }
        return text.toString();
    }

    void HotReloadTrackerSubsystem::clear()
    {
        scoped_lock<mutex> lock{ _mutex };
        _listEntry.clear();
        for ( uint32 index = 0; index < kTypeCount; ++index )
        {
            _arrAttemptCount[index] = 0;
            _arrLastElapsed[index]  = Duration{};
        }
        _failedCount      = 0;
        _lastModulePhases = ModuleReloadPhases{};
    }

    SW_AUTOMATION_WATCH( devToolsReloadAssetCount, "DevTools.ReloadAssetCount", "Asset paths whose reload result the reload tracker holds (reload.status)",
                         &HotReloadTrackerSubsystemInternal::tryGetAssetCount, Simulation );
    // 결과 수 · 낡은 수는 바깥 일(파일 감시 · 빌드 프로세스 · 셰이더 컴파일러)을 따른다 — 벽시계 감시 값이라 `<WaitUntil … timeoutWall>` 로 기다린다. 활동 수는 없다(결과 하나가 곧 끝이다).
    SW_AUTOMATION_WALL_WATCH( reloadStaleCount, "Reload.StaleCount", "Paths whose last config / asset / shader / module reload failed (they run on the previous values)",
                              &HotReloadTrackerSubsystemInternal::tryGetStaleCount, nullptr, Simulation );
    SW_AUTOMATION_WALL_WATCH( reloadFailedCount, "Reload.FailedCount", "Reload failures recorded in this run (config, asset, shader and module together)", &HotReloadTrackerSubsystemInternal::tryGetFailedCount, nullptr, Simulation );
    SW_AUTOMATION_WALL_WATCH( reloadCountConfig, "Reload.Count.Config", "Config file reload results recorded in this run (reloaded or failed)",
                              &HotReloadTrackerSubsystemInternal::readAttemptCount<HotReloadType::Config>, nullptr, Simulation );
    SW_AUTOMATION_WALL_WATCH( reloadCountAsset, "Reload.Count.Asset", "Asset reload results recorded in this run (reloaded or failed)", &HotReloadTrackerSubsystemInternal::readAttemptCount<HotReloadType::Asset>, nullptr, Simulation );
    SW_AUTOMATION_WALL_WATCH( reloadCountShader, "Reload.Count.Shader", "Shader reload results recorded in this run (reloaded or failed)", &HotReloadTrackerSubsystemInternal::readAttemptCount<HotReloadType::Shader>, nullptr, Render );
    SW_AUTOMATION_WALL_WATCH( reloadCountModule, "Reload.Count.Module", "Module reload results recorded in this run (swapped or failed builds and cascades)",
                              &HotReloadTrackerSubsystemInternal::readAttemptCount<HotReloadType::Module>, nullptr, Simulation );
    SW_AUTOMATION_WATCH( reloadLastMsConfig, "Reload.LastMs.Config", "Milliseconds the last config file reload took", &HotReloadTrackerSubsystemInternal::readLastElapsedMs<HotReloadType::Config>, Simulation );
    SW_AUTOMATION_WATCH( reloadLastMsAsset, "Reload.LastMs.Asset", "Milliseconds the last asset reload took", &HotReloadTrackerSubsystemInternal::readLastElapsedMs<HotReloadType::Asset>, Simulation );
    SW_AUTOMATION_WATCH( reloadLastMsShader, "Reload.LastMs.Shader", "Milliseconds the last shader recompile pass took", &HotReloadTrackerSubsystemInternal::readLastElapsedMs<HotReloadType::Shader>, Render );
    SW_AUTOMATION_WATCH( reloadLastMsModule, "Reload.LastMs.Module", "Milliseconds the last module reload cascade took", &HotReloadTrackerSubsystemInternal::readLastElapsedMs<HotReloadType::Module>, Simulation );
    SW_AUTOMATION_WATCH( reloadLastWaitMsModule, "Reload.LastWaitMs.Module", "Milliseconds from the detected build end to the last module cascade start (debounce, reload hold; 0 when unknown)",
                         &HotReloadTrackerSubsystemInternal::readModulePhaseMs<&ModuleReloadPhases::_wait>, Simulation );
    SW_AUTOMATION_WATCH( reloadLastPrepareMsModule, "Reload.LastPrepareMs.Module", "Milliseconds the last module cascade spent copying and loading the new images",
                         &HotReloadTrackerSubsystemInternal::readModulePhaseMs<&ModuleReloadPhases::_prepare>, Simulation );
    SW_AUTOMATION_WATCH( reloadLastSuspendMsModule, "Reload.LastSuspendMs.Module", "Milliseconds the last module cascade spent handing over game state before the swap",
                         &HotReloadTrackerSubsystemInternal::readModulePhaseMs<&ModuleReloadPhases::_suspend>, Simulation );
    SW_AUTOMATION_WATCH( reloadLastCommitMsModule, "Reload.LastCommitMs.Module", "Milliseconds the last module cascade spent swapping images and starting the new instances",
                         &HotReloadTrackerSubsystemInternal::readModulePhaseMs<&ModuleReloadPhases::_commit>, Simulation );
    SW_DEV_COMMAND( ReloadStatus, "reload.status", "reload.status [stale|clear]",
                    "List the last config / asset / shader reload result per file (STALE = the last reload failed and the previous values run)",
                    &HotReloadTrackerSubsystemInternal::runStatus );
} // namespace sw
