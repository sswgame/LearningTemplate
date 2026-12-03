#include "pch.h"

#include "Engine/Asset/AssetLoadProfilerSubsystem.h"

#include "Core/Algorithm/CompareUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Foundation/EngineSubsystemRegistration.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct AssetLoadProfilerInternal
        {
            static constexpr auto kArrPhaseName = makeKeyedEnumTable<AssetLoadPhase, const utf8*>( {
                {    AssetLoadPhase::IO,     "IO"},
                {AssetLoadPhase::Decode, "Decode"},
                {AssetLoadPhase::Upload, "Upload"},
            } );

            [[maybe_unused]] static float64 toMilliseconds( uint64 nanos ) { return static_cast<float64>( nanos ) / constant::time::kNanosecondsPerMillisecond; }

            static uint64 computeSummaryTotal( const AssetLoadKindSummary& summary )
            {
                uint64 total = 0;
                for ( const uint64 nanos : summary._arrPhaseNanos )
                {
                    total += nanos;
                }
                return total;
            }
        };
    } // namespace

    namespace
    {
        /**
         * @brief `-gv_assetLoadProfile=0` — 에셋 로드 기록을 끕니다(기본 켬, 로드마다 시계 몇 번이라 싸다).
         * @details 익명 이름공간이다 — 로드 워커 · 렌더 스레드(업로드 구간)는 이 변수를 보지 못하고 게임 스레드가 뜬 사본(`AssetLoadProfilerSubsystem::_bEnabled`)만 읽는다.
         */
        SW_GLOBAL_VARIABLE( int32, gv_assetLoadProfile, 1, "에셋 로드 시간 · 바이트 기록 (0=끄기)" );
    } // namespace
} // namespace sw

namespace sw
{
    uint64 AssetLoadRecord::computeTotalNanos() const
    {
        uint64 total = 0;
        for ( const uint64 nanos : _arrPhaseNanos )
        {
            total += nanos;
        }
        return total;
    }

    AssetLoadProfilerSubsystem::AssetLoadProfilerSubsystem()
        : _mutex{}
        , _listKind{}
        , _listSlowest{}
        , _loadCount{ 0 }
        , _syncLoadTotal{}
        , _setSyncLoadPath{}
        , _bEnabled{ SW_TRUE }
        , _bSceneUpdateActive{ SW_FALSE }
    {
    }

    SubsystemInitResult AssetLoadProfilerSubsystem::initializeSubsystem()
    {
        refreshEnabled(); // 명령줄(`-gv_assetLoadProfile`)은 코어 범위가 이미 적용했다 — 이 서비스는 그 뒤에 선다
        return SubsystemInitResult::Succeeded;
    }

    bool AssetLoadProfilerSubsystem::isEnabled() const
    {
        return _bEnabled.load( std::memory_order_relaxed ) != SW_FALSE;
    }

    void AssetLoadProfilerSubsystem::setEnabled( bool bEnabled )
    {
        gv_assetLoadProfile = bEnabled ? 1 : 0;
        refreshEnabled();
    }

    void AssetLoadProfilerSubsystem::refreshEnabled()
    {
        // 변수는 게임 스레드(콘솔 · 명령줄 · 이 서비스)만 쓰고 읽는다 — 다른 스레드의 `submit` 은 이 사본을 본다.
        if ( engine::isEveryEngineSubsystemBound() )
            engine::getSubsystem<TaskSubsystem>().ensureMainThread();
        _bEnabled.store( gv_assetLoadProfile != 0 ? SW_TRUE : SW_FALSE, std::memory_order_relaxed );
    }

    void AssetLoadProfilerSubsystem::setSceneUpdateActive( bool bActive )
    {
        _bSceneUpdateActive.store( bActive ? SW_TRUE : SW_FALSE, std::memory_order_relaxed );
    }

    void AssetLoadProfilerSubsystem::recordSyncLoad( [[maybe_unused]] const utf8* pKind, string_view path, uint64 elapsedNanoseconds )
    {
        if ( isEnabled() == false || _bSceneUpdateActive.load( std::memory_order_relaxed ) == SW_FALSE )
            return;
        // 워커의 동기 로드(씬 로드 잡 · 병렬 틱)는 게임 스레드를 멈추지 않는다.
        if ( engine::isEveryEngineSubsystemBound() && engine::getSubsystem<TaskSubsystem>().isMainThread() == false )
            return;
        bool bReport = false;
        {
            ScopedLock<mutex> lock{ _mutex };
            ++_syncLoadTotal._count;
            _syncLoadTotal._nanoseconds += elapsedNanoseconds;
            bReport = elapsedNanoseconds >= kSyncLoadLogNanoseconds && _setSyncLoadPath.insert( string( path ) ).second;
        }
        if ( bReport )
        {
            SW_LOG_INFO_ID( "AssetLoad.SyncInSceneUpdate", "[AssetLoad] %# '%#' was loaded synchronously on the game thread during the scene update (%# ms) - request it ahead (preload list) or asynchronously",
                            pKind, path, AssetLoadProfilerInternal::toMilliseconds( elapsedNanoseconds ) );
        }
    }

    AssetLoadProfilerSubsystem::SyncLoadTotal AssetLoadProfilerSubsystem::getSceneUpdateSyncLoads() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _syncLoadTotal;
    }

    void AssetLoadProfilerSubsystem::submit( const AssetLoadRecord& record )
    {
        if ( isEnabled() == false )
            return;
        // 프레임 프로파일러 구간은 잠금 밖에서 더한다(그쪽도 스레드 안전하다). 번호는 종류마다 한 번 받는다.
        EnumArray<AssetLoadPhase, uint32> arrSlot{};
        const bool                        bFrameProfiler = engine::isEveryEngineSubsystemBound();
        {
            const ScopedDeferredLog deferredLog;
            ScopedLock<mutex>       lock{ _mutex };
            KindEntry*              pEntry = nullptr;
            for ( KindEntry& entry : _listKind )
            {
                if ( entry._summary._kind == record._kind )
                {
                    pEntry = &entry;
                    break;
                }
            }
            if ( pEntry == nullptr )
            {
                KindEntry entry{};
                entry._summary._kind = record._kind;
                for ( const AssetLoadPhase phase : EnumRange<AssetLoadPhase>{} )
                {
                    entry._arrProfilerSlot[phase] = FrameProfilerSubsystem::kInvalidSlot;
                    if ( bFrameProfiler )
                    {
                        fixed_string<constant::buffer::kMax128> name;
                        formatstring( name.data(), name.capacity(), "Asset.%#.%#", record._kind.c_str(), AssetLoadProfilerInternal::kArrPhaseName[phase] );
                        entry._arrProfilerSlot[phase] = engine::getSubsystem<FrameProfilerSubsystem>().registerScope( name.c_str() );
                    }
                }
                _listKind.push_back( entry );
                pEntry = &_listKind.back();
            }
            AssetLoadKindSummary& summary = pEntry->_summary;
            const uint64          total   = record.computeTotalNanos();
            for ( const AssetLoadPhase phase : EnumRange<AssetLoadPhase>{} )
            {
                summary._arrPhaseNanos[phase] += record._arrPhaseNanos[phase];
                arrSlot[phase] = pEntry->_arrProfilerSlot[phase];
            }
            summary._maxTotalNanos = MathUtil::max( summary._maxTotalNanos, total );
            summary._bytes += record._bytes;
            ++summary._count;
            summary._asyncCount += record._bAsync != SW_FALSE ? 1u : 0u;
            summary._failedCount += record._bSucceeded == SW_FALSE ? 1u : 0u;
            ++_loadCount;

            // 가장 느린 것들 — 자리가 있거나 가장 빠른 것보다 느리면 넣고 다시 줄 세운다.
            const bool bFits = _listSlowest.size() < kSlowestCount || total > _listSlowest.back().computeTotalNanos();
            if ( bFits )
            {
                _listSlowest.push_back( record );
                VectorUtil::sort<SortStability::Stable>( _listSlowest, Descending<&AssetLoadRecord::computeTotalNanos>{} );
                if ( _listSlowest.size() > kSlowestCount )
                    _listSlowest.resize( kSlowestCount );
            }
        }
        if ( bFrameProfiler == false )
            return;
        FrameProfilerSubsystem& profiler = engine::getSubsystem<FrameProfilerSubsystem>();
        for ( const AssetLoadPhase phase : EnumRange<AssetLoadPhase>{} )
        {
            if ( record._arrPhaseNanos[phase] != 0 && arrSlot[phase] != FrameProfilerSubsystem::kInvalidSlot )
                profiler.addSample( arrSlot[phase], record._arrPhaseNanos[phase] );
        }
        static const uint32 s_bytesSlot = profiler.registerScope( "Asset.Bytes" );
        profiler.addCount( s_bytesSlot, record._bytes );
    }

    void AssetLoadProfilerSubsystem::collectSummaries( vector<AssetLoadKindSummary>& outListSummary ) const
    {
        outListSummary.clear();
        {
            ScopedLock<mutex> lock{ _mutex };
            for ( const KindEntry& entry : _listKind )
            {
                if ( entry._summary._count != 0 ) // 비운 뒤 아직 받지 않은 종류
                    outListSummary.push_back( entry._summary );
            }
        }
        VectorUtil::sort<SortStability::Stable>( outListSummary, []( const AssetLoadKindSummary& lhs, const AssetLoadKindSummary& rhs )
        { return AssetLoadProfilerInternal::computeSummaryTotal( lhs ) > AssetLoadProfilerInternal::computeSummaryTotal( rhs ); } );
    }

    void AssetLoadProfilerSubsystem::collectSlowest( vector<AssetLoadRecord>& outListRecord ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        outListRecord = _listSlowest;
    }

    uint32 AssetLoadProfilerSubsystem::getLoadCount() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _loadCount;
    }

    void AssetLoadProfilerSubsystem::report( [[maybe_unused]] const utf8* pTitle ) const
    {
#if SW_LOG_LEVEL_COMPILED( SW_LOG_VERBOSITY_INFO )
        using Internal = AssetLoadProfilerInternal;
        vector<AssetLoadKindSummary> listSummary;
        vector<AssetLoadRecord>      listSlowest;
        collectSummaries( listSummary );
        collectSlowest( listSlowest );
        if ( listSummary.empty() )
        {
            SW_LOG_INFO_ID( "AssetLoadProfilerSubsystem.NoAssetLoadsRecorded", "[AssetLoad] %#: no asset loads recorded", pTitle );
            return;
        }
        SW_LOG_INFO_ID( "AssetLoadProfilerSubsystem.KindCountAsyncFailed", "[AssetLoad] %# — kind count async failed bytes total_ms io_ms decode_ms upload_ms max_ms", pTitle );
        for ( const AssetLoadKindSummary& summary : listSummary )
        {
            SW_LOG_INFO_ID( "AssetLoadProfilerSubsystem.KindSummary", "[AssetLoad]   %# %# %# %# %# %# %# %# %# %#", summary._kind.c_str(), summary._count, summary._asyncCount, summary._failedCount,
                            summary._bytes, Internal::toMilliseconds( Internal::computeSummaryTotal( summary ) ),
                            Internal::toMilliseconds( summary._arrPhaseNanos[AssetLoadPhase::IO] ), Internal::toMilliseconds( summary._arrPhaseNanos[AssetLoadPhase::Decode] ),
                            Internal::toMilliseconds( summary._arrPhaseNanos[AssetLoadPhase::Upload] ), Internal::toMilliseconds( summary._maxTotalNanos ) );
        }
        const SyncLoadTotal syncLoads = getSceneUpdateSyncLoads();
        SW_LOG_INFO_ID( "AssetLoadProfilerSubsystem.SceneUpdateSyncLoads", "[AssetLoad] sync loads during scene updates: %# (%# ms)", syncLoads._count, Internal::toMilliseconds( syncLoads._nanoseconds ) );
        SW_LOG_INFO_ID( "AssetLoadProfilerSubsystem.SlowestTotalMsIo", "[AssetLoad] slowest — total_ms io_ms decode_ms upload_ms bytes async kind path" );
        for ( const AssetLoadRecord& record : listSlowest )
        {
            SW_LOG_INFO_ID( "AssetLoadProfilerSubsystem.SlowestLoad", "[AssetLoad]   %# %# %# %# %# %# %# %#", Internal::toMilliseconds( record.computeTotalNanos() ),
                            Internal::toMilliseconds( record._arrPhaseNanos[AssetLoadPhase::IO] ), Internal::toMilliseconds( record._arrPhaseNanos[AssetLoadPhase::Decode] ),
                            Internal::toMilliseconds( record._arrPhaseNanos[AssetLoadPhase::Upload] ), record._bytes, record._bAsync != SW_FALSE ? "async" : "sync",
                            record._kind.c_str(), record._path.c_str() );
        }
#endif // 표는 Info 로그로만 나간다 — 그것이 사라지는 빌드(Shipping)에서는 모을 것만 모은다
    }

    void AssetLoadProfilerSubsystem::reset()
    {
        ScopedLock<mutex> lock{ _mutex };
        // 프레임 프로파일러 구간 번호는 그대로 둔다(같은 이름은 같은 번호다) — 누적만 비운다.
        for ( KindEntry& entry : _listKind )
        {
            const hashed_string kind = entry._summary._kind;
            entry._summary           = AssetLoadKindSummary{};
            entry._summary._kind     = kind;
        }
        _listSlowest.clear();
        _loadCount     = 0;
        _syncLoadTotal = SyncLoadTotal{};
        _setSyncLoadPath.clear();
    }

    // ------------------------------------------------------------------------------
    // 로드 한 번
    // ------------------------------------------------------------------------------
    AssetLoadScope::AssetLoadScope( const utf8* pKind, string_view path )
        : _pProfiler{ engine::findSubsystem<AssetLoadProfilerSubsystem>() }
        , _record{}
        , _phaseStart{}
        , _phase{ AssetLoadPhase::IO }
        , _bActive{ SW_FALSE }
    {
        if ( _pProfiler == nullptr || _pProfiler->isEnabled() == false )
            return;
        _record._kind       = hashed_string( pKind );
        _record._path       = string( path );
        const bool bWorker  = engine::isEveryEngineSubsystemBound() && engine::getSubsystem<TaskSubsystem>().isMainThread() == false;
        _record._bAsync     = bWorker ? SW_TRUE : SW_FALSE;
        _record._bSucceeded = SW_FALSE;
        _phaseStart         = MonotonicClock::now();
        _bActive            = SW_TRUE;
    }

    AssetLoadScope::~AssetLoadScope()
    {
        if ( _bActive == SW_FALSE )
            return;
        beginPhase( AssetLoadPhase::Count );
        _pProfiler->submit( _record ); // 켜져 있을 때만 `_bActive` 가 선다 — 그때 `_pProfiler` 는 비어 있지 않다
    }

    void AssetLoadScope::beginPhase( AssetLoadPhase phase )
    {
        if ( _bActive == SW_FALSE )
            return;
        const MonotonicNanoseconds now = MonotonicClock::now();
        if ( _phase != AssetLoadPhase::Count && now > _phaseStart )
            _record._arrPhaseNanos[_phase] += static_cast<uint64>( ( now - _phaseStart ).toNanoseconds() );
        _phase      = phase;
        _phaseStart = now;
    }
} // namespace sw

namespace sw
{
    SW_ENGINE_SUBSYSTEM_WITH_SLOT( AssetLoadProfilerSubsystem, HostOnly, Process, Shared, (), SW_ENGINE_DEFAULT_FACTORY( AssetLoadProfilerSubsystem ) );
} // namespace sw
