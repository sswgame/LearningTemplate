#include "pch.h"

#include "Dev/Tools/Profiling/AssetLoadProfilerSubsystem.h"

#include "Core/Algorithm/CompareUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct AssetLoadProfilerSubsystemInternal
        {
            static float64 toMillis( uint64 nanos ) { return static_cast<float64>( nanos ) / constant::time::kNanosecondsPerMillisecond; }
        };

        /**
         * @brief `-gv_assetLoadProfile=0` — 에셋 로드 기록을 끕니다(기본 켬, 로드마다 시계 몇 번이라 싸다).
         * @details 익명 이름공간이다 — 로드 워커 · 렌더 스레드(업로드 구간)는 이 변수를 보지 못하고 게임 스레드가 뜬 사본(`AssetLoadProfilerSubsystem::_bEnabled`)만 읽는다.
         */
        SW_TEST_GLOBAL_VARIABLE( int32, gv_assetLoadProfile, 1, "에셋 로드 시간 · 바이트 기록 (0=끄기)" );
    } // namespace

    AssetLoadProfilerSubsystem::AssetLoadProfilerSubsystem()
        : _mutex{}
        , _listType{}
        , _listSlowest{}
        , _syncLoadTotal{}
        , _uniqueSyncLoadPath{}
        , _bEnabled{ SW_TRUE }
        , _bSceneUpdateActive{ SW_FALSE }
        , _assetLoadListener{ *this }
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

    void AssetLoadProfilerSubsystem::refreshEnabled()
    {
        // 변수는 게임 스레드(콘솔 · 명령줄 · 이 서비스)만 쓰고 읽는다 — 다른 스레드의 `submit` 은 이 사본을 본다.
        TaskSubsystem* const pTasks = engine::EngineScopeUtil::findSubsystem<TaskSubsystem>();
        if ( pTasks != nullptr )
            pTasks->ensureMainThread();
        _bEnabled.store( gv_assetLoadProfile != 0 ? SW_TRUE : SW_FALSE, std::memory_order_relaxed );
    }

    void AssetLoadProfilerSubsystem::setSceneUpdateActive( bool bActive )
    {
        _bSceneUpdateActive.store( bActive ? SW_TRUE : SW_FALSE, std::memory_order_relaxed );
    }

    void AssetLoadProfilerSubsystem::recordSyncLoad( const utf8* pType, string_view path, uint64 elapsedNanoseconds )
    {
        if ( isEnabled() == false || _bSceneUpdateActive.load( std::memory_order_relaxed ) == SW_FALSE )
            return;
        // 워커의 동기 로드(씬 로드 잡 · 병렬 틱)는 게임 스레드를 멈추지 않는다.
        const TaskSubsystem* const pTasks = engine::EngineScopeUtil::findSubsystem<TaskSubsystem>();
        if ( pTasks != nullptr && pTasks->isMainThread() == false )
            return;
        bool bReport = false;
        {
            ScopedLock<mutex> lock{ _mutex };
            ++_syncLoadTotal._count;
            _syncLoadTotal._nanoseconds += elapsedNanoseconds;
            bReport = elapsedNanoseconds >= kSyncLoadLogNanoseconds && _uniqueSyncLoadPath.insert( string( path ) ).second;
        }
        if ( bReport )
        {
            SW_LOG_INFO_ID( "AssetLoad.SyncInSceneUpdate", "[AssetLoad] %# '%#' was loaded synchronously on the game thread during the scene update (%# ms) - request it ahead (preload list) or asynchronously",
                            pType, path, AssetLoadProfilerSubsystemInternal::toMillis( elapsedNanoseconds ) );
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
        FrameProfilerSubsystem* const     pProfiler = engine::EngineScopeUtil::findSubsystem<FrameProfilerSubsystem>(); // 묶이기 전이면 nullptr
        {
            const ScopedDeferredLog deferredLog;
            ScopedLock<mutex>       lock{ _mutex };
            TypeEntry*              pEntry = nullptr;
            for ( TypeEntry& entry : _listType )
            {
                if ( entry._summary._type == record._type )
                {
                    pEntry = &entry;
                    break;
                }
            }
            if ( pEntry == nullptr )
            {
                TypeEntry entry{};
                entry._summary._type = record._type;
                for ( const AssetLoadPhase phase : EnumRange<AssetLoadPhase>{} )
                {
                    entry._arrProfilerSlot[phase] = FrameProfilerSubsystem::kInvalidSlot;
                    if ( pProfiler != nullptr )
                    {
                        StringBuilder<constant::buffer::kMax128> name;
                        name.appendFormat( "Asset.%#.%#", record._type.c_str(), EnumNameCache::getEnumName( phase ) );
                        entry._arrProfilerSlot[phase] = pProfiler->registerScope( name.c_str() );
                    }
                }
                _listType.push_back( entry );
                pEntry = &_listType.back();
            }
            AssetLoadTypeSummary& summary = pEntry->_summary;
            const uint64          total   = record.computeTotalNanoseconds();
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

            // 가장 느린 것들 — 자리가 있거나 가장 빠른 것보다 느리면 넣고 다시 줄 세운다.
            const bool bFits = _listSlowest.size() < kSlowestCount || total > _listSlowest.back().computeTotalNanoseconds();
            if ( bFits )
            {
                _listSlowest.push_back( record );
                VectorUtil::sort<SortStability::Stable>( _listSlowest, Descending<&AssetLoadRecord::computeTotalNanoseconds>{} );
                if ( _listSlowest.size() > kSlowestCount )
                    _listSlowest.resize( kSlowestCount );
            }
        }
        if ( pProfiler == nullptr )
            return;
        FrameProfilerSubsystem& profiler = *pProfiler;
        for ( const AssetLoadPhase phase : EnumRange<AssetLoadPhase>{} )
        {
            if ( record._arrPhaseNanos[phase] != 0 && arrSlot[phase] != FrameProfilerSubsystem::kInvalidSlot )
                profiler.addSample( arrSlot[phase], record._arrPhaseNanos[phase] );
        }
        static const uint32 s_bytesSlot = profiler.registerScope( "Asset.Bytes" );
        profiler.addCount( s_bytesSlot, record._bytes );
    }

    void AssetLoadProfilerSubsystem::collectSummaries( vector<AssetLoadTypeSummary>& outListSummary ) const
    {
        outListSummary.clear();
        {
            ScopedLock<mutex> lock{ _mutex };
            for ( const TypeEntry& entry : _listType )
            {
                if ( entry._summary._count != 0 ) // 비운 뒤 아직 받지 않은 종류
                    outListSummary.push_back( entry._summary );
            }
        }
        VectorUtil::sort<SortStability::Stable>( outListSummary, Descending<&AssetLoadTypeSummary::computeTotalNanoseconds>{} );
    }

    void AssetLoadProfilerSubsystem::collectSlowest( vector<AssetLoadRecord>& outListRecord ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        outListRecord = _listSlowest;
    }

    void AssetLoadProfilerSubsystem::report( const utf8* pTitle ) const
    {
        using Internal = AssetLoadProfilerSubsystemInternal;
        vector<AssetLoadTypeSummary> listSummary;
        vector<AssetLoadRecord>      listSlowest;
        collectSummaries( listSummary );
        collectSlowest( listSlowest );
        if ( listSummary.empty() )
        {
            SW_LOG_INFO_ID( "AssetLoadProfilerSubsystem.NoAssetLoadsRecorded", "[AssetLoad] %#: no asset loads recorded", pTitle );
            return;
        }
        SW_LOG_INFO_ID( "AssetLoadProfilerSubsystem.TypeCountAsyncFailed", "[AssetLoad] %# — type count async failed bytes total_ms io_ms decode_ms upload_ms max_ms", pTitle );
        for ( const AssetLoadTypeSummary& summary : listSummary )
        {
            SW_LOG_INFO_ID( "AssetLoadProfilerSubsystem.TypeSummary", "[AssetLoad]   %# %# %# %# %# %# %# %# %# %#", summary._type.c_str(), summary._count, summary._asyncCount, summary._failedCount,
                            summary._bytes, Internal::toMillis( summary.computeTotalNanoseconds() ),
                            Internal::toMillis( summary._arrPhaseNanos[AssetLoadPhase::IO] ), Internal::toMillis( summary._arrPhaseNanos[AssetLoadPhase::Decode] ),
                            Internal::toMillis( summary._arrPhaseNanos[AssetLoadPhase::Upload] ), Internal::toMillis( summary._maxTotalNanos ) );
        }
        const SyncLoadTotal syncLoads = getSceneUpdateSyncLoads();
        SW_LOG_INFO_ID( "AssetLoadProfilerSubsystem.SceneUpdateSyncLoads", "[AssetLoad] sync loads during scene updates: %# (%# ms)", syncLoads._count, Internal::toMillis( syncLoads._nanoseconds ) );
        SW_LOG_INFO_ID( "AssetLoadProfilerSubsystem.SlowestTotalMsIo", "[AssetLoad] slowest — total_ms io_ms decode_ms upload_ms bytes async type path" );
        for ( const AssetLoadRecord& record : listSlowest )
        {
            SW_LOG_INFO_ID( "AssetLoadProfilerSubsystem.SlowestLoad", "[AssetLoad]   %# %# %# %# %# %# %# %#", Internal::toMillis( record.computeTotalNanoseconds() ),
                            Internal::toMillis( record._arrPhaseNanos[AssetLoadPhase::IO] ), Internal::toMillis( record._arrPhaseNanos[AssetLoadPhase::Decode] ),
                            Internal::toMillis( record._arrPhaseNanos[AssetLoadPhase::Upload] ), record._bytes, record._bAsync != SW_FALSE ? "async" : "sync",
                            record._type.c_str(), record._path.c_str() );
        }
    }

    void AssetLoadProfilerSubsystem::reset()
    {
        ScopedLock<mutex> lock{ _mutex };
        // 프레임 프로파일러 구간 번호는 그대로 둔다(같은 이름은 같은 번호다) — 누적만 비운다.
        for ( TypeEntry& entry : _listType )
        {
            const hashed_string type = entry._summary._type;
            entry._summary           = AssetLoadTypeSummary{};
            entry._summary._type     = type;
        }
        _listSlowest.clear();
        _syncLoadTotal = SyncLoadTotal{};
        _uniqueSyncLoadPath.clear();
    }

    // 기록은 개발 도구가 들고, 엔진 창구 칸(`IAssetLoadListener` — 정의는 ScopedAssetLoad.cpp)에 엔진이 보는 면을 건다. 배포 구성은 이 줄이 없어 칸이 빈다.
    SW_ENGINE_SUBSYSTEM_SLOT( AssetLoadProfilerSubsystem );
    SW_ENGINE_SUBSYSTEM( AssetLoadProfilerSubsystem, Shared, []( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& /*build*/ )
    {
        AssetLoadProfilerSubsystem& profiler = scope.emplaceSubsystem<AssetLoadProfilerSubsystem>();
        [[maybe_unused]] const bool bExposed = scope.exposeMember<IAssetLoadListener>( profiler, profiler.getAssetLoadListener() );
        SW_ASSERT( bExposed );
    } );
} // namespace sw
