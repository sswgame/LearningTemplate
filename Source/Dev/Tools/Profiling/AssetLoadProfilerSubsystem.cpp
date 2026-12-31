#include "pch.h"

#include "Dev/Tools/Profiling/AssetLoadProfilerSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Base/DevCallTable.h"
#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/IGameplayReadListener.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        float64 toMillis( uint64 nanos )
        {
            return static_cast<float64>( nanos ) / constant::time::kNanosecondsPerMillisecond;
        }

        /** @brief 로드 하나(`AssetLoadRecord`)나 종류 누적(`AssetLoadTypeSummary`)의 단계 시간 합입니다. */
        template <typename TLoad>
        uint64 sumPhases( const TLoad& load )
        {
            uint64 total = 0;
            for ( const uint64 nanos : load._arrPhaseNanos )
            {
                total += nanos;
            }
            return total;
        }

        /** @brief 단계 시간 합이 긴 것을 앞에 두는 차례입니다. */
        template <typename TLoad>
        bool isSlower( const TLoad& lhs, const TLoad& rhs )
        {
            return sumPhases( lhs ) > sumPhases( rhs );
        }

        /**
         * @brief `-gv_assetLoadProfile=0` — 에셋 로드 기록을 끕니다(기본 켬, 로드마다 시계 몇 번이라 싸다).
         * @details 익명 이름공간이다 — 로드 워커 · 렌더 스레드(업로드 구간)는 이 변수를 보지 못하고 게임 스레드가 뜬 사본(`AssetLoadProfilerSubsystem::_bEnabled`)만 읽는다.
         */
        SW_TEST_GLOBAL_VARIABLE( int32, gv_assetLoadProfile, 1, "에셋 로드 시간 · 바이트 기록 (0=끄기)" );

        /** @brief 스레드마다의 구간 깊이와 도는 읽기의 시작입니다. 게임 스레드만 구간을 열므로 워커의 읽기는 저절로 빠진다. */
        struct GameplayReadThreadState
        {
            uint32               _gameplayDepth{ 0 };
            uint32               _allowanceDepth{ 0 };
            uint32               _readDepth{ 0 }; ///< 에셋 계층이 알린 읽기의 깊이. 가장 바깥 하나만 센다
            MonotonicNanoseconds _readStart{};

            bool isWatching() const { return _gameplayDepth != 0 && _allowanceDepth == 0; }
            /** @brief `_readStart` 부터 지금까지를 @p path 의 동기 읽기로 기록부에 넘깁니다. @p bTimed 가 false 면 시간은 0 입니다. */
            void submitRead( string_view path, bool bTimed ) const
            {
                AssetLoadProfilerSubsystem* const pProfiler = engine::EngineScopeUtil::findSubsystem<AssetLoadProfilerSubsystem>();
                if ( pProfiler != nullptr )
                    pProfiler->recordSyncRead( path, bTimed ? static_cast<uint64>( ( MonotonicClock::now() - _readStart ).toNanoseconds() ) : 0 );
            }
        };
        thread_local GameplayReadThreadState t_gameplayRead{};

        /** @class GameplayReadRecorder @brief 허용하지 않은 플레이 프레임의 읽기만 재어 기록부에 넘깁니다. 상태는 스레드의 것이라 잠금이 없다. */
        class GameplayReadRecorder final : public IGameplayReadListener
        {
        public:
            void onGameplayFrameChanged( bool bEntered ) const override { changeDepth( t_gameplayRead._gameplayDepth, bEntered ); }
            void onSyncReadAllowanceChanged( bool bEntered ) const override { changeDepth( t_gameplayRead._allowanceDepth, bEntered ); }
            void onSyncReadStarted() const override
            {
                if ( t_gameplayRead._readDepth == 0 && t_gameplayRead.isWatching() )
                    t_gameplayRead._readStart = MonotonicClock::now();
                changeDepth( t_gameplayRead._readDepth, true ); // 구간 밖에서도 센다 — 읽는 동안 구간이 바뀌어도 짝이 맞는다
            }
            void onSyncReadFinished( string_view path ) const override
            {
                changeDepth( t_gameplayRead._readDepth, false );
                if ( t_gameplayRead._readDepth == 0 && t_gameplayRead.isWatching() )
                    t_gameplayRead.submitRead( path, true );
            }

        private:
            static void changeDepth( uint32& depth, bool bEntered )
            {
                SW_ASSERT( bEntered || depth != 0 ); // 구간을 연 스레드가 닫아야 한다
                depth = bEntered ? depth + 1 : depth - 1;
            }
        };

        const GameplayReadRecorder                                            s_gameplayReadRecorder{};
        const DevCallRegistration<&DevCallTable::_gameplayRead>::AutoRegister s_gameplayReadRecorderAutoRegister{ &s_gameplayReadRecorder };
    } // namespace

    AssetLoadProfilerSubsystem::AssetLoadProfilerSubsystem()
        : _mutex{}
        , _listType{}
        , _listSlowest{}
        , _syncReadTotal{}
        , _uniqueSyncReadPath{}
        , _bEnabled{ SW_TRUE }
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

    void AssetLoadProfilerSubsystem::recordSyncRead( string_view path, uint64 elapsedNanoseconds )
    {
        if ( isEnabled() == false )
            return;
        {
            scoped_lock<mutex> lock{ _mutex };
            ++_syncReadTotal._count;
            _syncReadTotal._nanoseconds += elapsedNanoseconds;
            if ( _uniqueSyncReadPath.insert( string( path ) ).second == false )
                return;
        }
        if ( DeterministicRunUtil::getRunPolicy().shouldFinishAssetJobsEachFrame() )
            SW_LOG_INFO_ID( "AssetLoad.SyncReadInDeterministicRun", "[AssetLoad] 결정적 실행의 플레이 프레임에서 '%#' 를 동기로 읽었다(%# ms)", path, toMillis( elapsedNanoseconds ) );
        else
            SW_LOG_WARNING_ID( "AssetLoad.SyncReadInGameplay", "[AssetLoad] 플레이 중 게임 스레드가 '%#' 를 동기로 읽었다(%# ms) - 미리 읽거나 비동기로 요청한다", path, toMillis( elapsedNanoseconds ) );
    }

    void AssetLoadProfilerSubsystem::recordDeviceReadStarted()
    {
        if ( t_gameplayRead._readDepth == 0 && t_gameplayRead.isWatching() )
            t_gameplayRead._readStart = MonotonicClock::now();
    }

    void AssetLoadProfilerSubsystem::recordFileRead( string_view path, size_t byteCount )
    {
        if ( t_gameplayRead._readDepth == 0 && t_gameplayRead.isWatching() )
            t_gameplayRead.submitRead( path, byteCount != 0 );
    }

    AssetLoadProfilerSubsystem::SyncReadTotal AssetLoadProfilerSubsystem::getSyncReadTotal() const
    {
        scoped_lock<mutex> lock{ _mutex };
        return _syncReadTotal;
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
            scoped_lock<mutex>      lock{ _mutex };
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
            const uint64          total   = sumPhases( record );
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
            const bool bFits = _listSlowest.size() < kSlowestCount || total > sumPhases( _listSlowest.back() );
            if ( bFits )
            {
                _listSlowest.push_back( record );
                VectorUtil::sort<SortStability::Stable>( _listSlowest, isSlower<AssetLoadRecord> );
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
            scoped_lock<mutex> lock{ _mutex };
            for ( const TypeEntry& entry : _listType )
            {
                if ( entry._summary._count != 0 ) // 비운 뒤 아직 받지 않은 종류
                    outListSummary.push_back( entry._summary );
            }
        }
        VectorUtil::sort<SortStability::Stable>( outListSummary, isSlower<AssetLoadTypeSummary> );
    }

    void AssetLoadProfilerSubsystem::collectSlowest( vector<AssetLoadRecord>& outListRecord ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        outListRecord = _listSlowest;
    }

    void AssetLoadProfilerSubsystem::report( const utf8* pTitle ) const
    {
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
                            summary._bytes, toMillis( sumPhases( summary ) ),
                            toMillis( summary._arrPhaseNanos[AssetLoadPhase::IO] ), toMillis( summary._arrPhaseNanos[AssetLoadPhase::Decode] ),
                            toMillis( summary._arrPhaseNanos[AssetLoadPhase::Upload] ), toMillis( summary._maxTotalNanos ) );
        }
        const SyncReadTotal syncReads = getSyncReadTotal();
        SW_LOG_INFO_ID( "AssetLoadProfilerSubsystem.GameplaySyncReads", "[AssetLoad] 플레이 프레임의 동기 읽기: %# (%# ms)", syncReads._count, toMillis( syncReads._nanoseconds ) );
        SW_LOG_INFO_ID( "AssetLoadProfilerSubsystem.SlowestTotalMsIo", "[AssetLoad] slowest — total_ms io_ms decode_ms upload_ms bytes async type path" );
        for ( const AssetLoadRecord& record : listSlowest )
        {
            SW_LOG_INFO_ID( "AssetLoadProfilerSubsystem.SlowestLoad", "[AssetLoad]   %# %# %# %# %# %# %# %#", toMillis( sumPhases( record ) ),
                            toMillis( record._arrPhaseNanos[AssetLoadPhase::IO] ), toMillis( record._arrPhaseNanos[AssetLoadPhase::Decode] ),
                            toMillis( record._arrPhaseNanos[AssetLoadPhase::Upload] ), record._bytes, record._bAsync != SW_FALSE ? "async" : "sync",
                            record._type.c_str(), record._path.c_str() );
        }
    }

    // 기록은 개발 도구가 들고, 엔진 창구 칸(`IAssetLoadListener` — 정의는 ScopedAssetLoad.cpp)에 엔진이 보는 면을 건다. 배포 구성은 이 줄이 없어 칸이 빈다.
    SW_ENGINE_SUBSYSTEM( AssetLoadProfilerSubsystem, Shared, []( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& /*build*/ )
    {
        AssetLoadProfilerSubsystem& profiler = scope.emplaceSubsystem<AssetLoadProfilerSubsystem>();
        [[maybe_unused]] const bool bExposed = scope.exposeMember<IAssetLoadListener>( profiler, profiler.getAssetLoadListener() );
        SW_ASSERT( bExposed );
    } );
} // namespace sw
