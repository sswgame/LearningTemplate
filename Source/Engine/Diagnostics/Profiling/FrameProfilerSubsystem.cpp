#include "pch.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"

#include "Core/Base/Constants.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Diagnostics/SampleStats.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"
#include "Core/Math/BitUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/ProfileStatGroup.h"
#include "Engine/Diagnostics/Profiling/ProfilerBackend.h"

#include <chrono>

namespace sw
{
    namespace
    {
        [[maybe_unused]] constexpr int32 kScopeNameColumnWidth = 32;
        [[maybe_unused]] constexpr int32 kProfileTenthScale    = 10; ///< 소수 첫째 자리까지 정수로 든다

        /** @brief 값이 들어갈 칸입니다. 옥타브 = floor(log2) 이고, 그 안을 상위 비트로 등분합니다. 한 옥타브 미만은 값 그대로입니다. */
        uint32 getBucketOf( uint64 nanos )
        {
            if ( nanos < FrameProfilerSubsystem::kSubBucketCount )
                return static_cast<uint32>( nanos );
            const uint32 octave   = BitUtil::getBitWidth( nanos ) - 1u; // 위 갈래를 지난 값은 0 이 아니다
            const uint32 mantissa = static_cast<uint32>( nanos >> ( octave - FrameProfilerSubsystem::kSubBucketBit ) ) & FrameProfilerSubsystem::kSubBucketMask;
            return ( octave << FrameProfilerSubsystem::kSubBucketBit ) + mantissa;
        }

        /** @brief 칸의 아래 끝 값입니다. 백분위는 이 값으로 답합니다. 표본보다 작거나 같고, 차이는 한 칸 안입니다. */
        uint64 getBucketLowerNanos( uint32 bucket )
        {
            if ( bucket < FrameProfilerSubsystem::kSubBucketCount )
                return bucket;
            const uint32 octave   = bucket >> FrameProfilerSubsystem::kSubBucketBit;
            const uint64 mantissa = bucket & FrameProfilerSubsystem::kSubBucketMask;
            return ( static_cast<uint64>( FrameProfilerSubsystem::kSubBucketCount ) + mantissa ) << ( octave - FrameProfilerSubsystem::kSubBucketBit );
        }

        // 이것은 report() 의 표 출력에만 쓰인다. 배포본에서는 SW_LOG_INFO 가 사라져 report()
        // 본문이 통째로 빠지므로 여기도 같은 조건으로 묶는다. 묶지 않으면 쓰이지 않는 함수 경고가 난다.
#if SW_LOG_LEVEL_COMPILED( SW_LOG_VERBOSITY_INFO )
        /** @brief 표가 어긋나지 않게 이름을 고정 폭으로 맞춥니다. */
        void padRight( fixed_string<constant::buffer::kMax64>& outValue, const utf8* pText, size_t width )
        {
            outValue.clear();
            outValue.appendTruncated( pText != nullptr ? pText : "" );
            while ( outValue.size() < width && outValue.size() + 1 < outValue.capacity() )
            {
                outValue.append( " " );
            }
        }
#endif
    } // namespace

    uint32 FrameProfilerSubsystem::registerScope( const utf8* pName, const ProfileStatGroup* pGroup )
    {
        if ( pName == nullptr )
            return kInvalidSlot;

        // 같은 이름이 이미 있으면 그 슬롯을 쓴다. 등록은 최초 1회뿐이라 선형 탐색으로 충분하다.
        // 표가 꽉 찬 뒤에도 아래 `fetch_add` 는 카운터를 계속 올리므로 `getScopeCount` 가 `kMaxScope` 로 자른다.
        const uint32 count = getScopeCount();
        for ( uint32 index = 0; index < count; ++index )
        {
            // 슬롯을 잡는 것, 쪽을 올리는 것, 이름을 적는 것은 별개의 세 단계라 아직 아무것도 없는 칸일 수 있다.
            const ScopedProfile* pScope = findScope( index );
            if ( pScope == nullptr )
                continue;
            const utf8* pExisting  = pScope->_pName.load( std::memory_order_acquire );
            const bool  bSameGroup = pExisting != nullptr && pScope->_pGroup == pGroup;
            if ( bSameGroup && StringUtil::equals( pExisting, pName ) )
                return index;
        }

        const uint32 slot = _scopeCount.fetch_add( 1, std::memory_order_acq_rel );
        if ( slot >= kMaxScope )
        {
            // 넘친 뒤에는 카운터를 표 크기로 고정해 둔다. 그러지 않으면 등록 시도마다 계속 자라고,
            // 오래 돌면 `uint32` 를 한 바퀴 돌아 0 이 되어 남의 슬롯을 내주게 된다.
            _scopeCount.store( kMaxScope, std::memory_order_release );

            // 측정이 실행을 막으면 안 된다. 한 번만 알리고 조용히 무시한다. 여러 스레드가 함께 넘칠 수 있어 원자로 한 번을 고른다.
            SW_LOG_WARNING_ONCE_ID( "FrameProfilerSubsystem.FrameProfilerMoreScopesIgnoring", "FrameProfilerSubsystem: more than %# scopes - ignoring '%#' and later ones (a scope name built per instance grows without bound).", kMaxScope, pName );
            return kInvalidSlot;
        }

        // 부른 쪽의 포인터가 아니라 intern 한 사본을 든다(`registerScope` 설명). intern 아레나는 프로세스 끝까지 그대로다.
        const hashed_string stableName{ string_view( pName ) };
        ScopedProfile&      scope = requireScope( slot );
        scope._pGroup             = pGroup;
        scope._device             = pGroup != nullptr ? pGroup->_device : ProcessorType::CPU;
        scope._pName.store( stableName.c_str(), std::memory_order_release );
        return slot;
    }

    FrameProfilerSubsystem::ScopedProfile* FrameProfilerSubsystem::findScope( uint32 slot ) const
    {
        return _scopeTable.find( slot );
    }

    FrameProfilerSubsystem::ScopedProfile& FrameProfilerSubsystem::requireScope( uint32 slot )
    {
        // 같은 쪽의 슬롯을 다른 스레드도 동시에 잡을 수 있다. 표가 잠금 없이 하나만 세운다.
        ScopedProfile* const pScope = _scopeTable.getOrCreate( slot );
        SW_ASSERT( pScope != nullptr );
        return *pScope;
    }

    ProfileScopeID FrameProfilerSubsystem::registerScopeSite( const utf8* pName, [[maybe_unused]] source_location location, const ProfileStatGroup* pGroup )
    {
        ProfileScopeID scopeID{};
        scopeID._slot = registerScope( pName, pGroup );
#if SW_PROFILER_BACKEND_COMPILED
        scopeID._pSite = ProfilerBackend::registerZoneSite( pName, location.function_name(), location.file_name(), location.line() );
#endif
        return scopeID;
    }

    ProfileScopeID FrameProfilerSubsystem::registerNamedScopeSite( const utf8* pPrefix, const utf8* pName, source_location location, const ProfileStatGroup* pGroup )
    {
        StringBuilder<constant::buffer::kMax128> scopeName; // 등록 이름이 곧 찾는 키라 자르지 않는다
        scopeName.append( pPrefix );
        scopeName.append( pName );
        return registerScopeSite( scopeName.c_str(), location, pGroup );
    }

    ProfileScopeID FrameProfilerSubsystem::registerEngineScopeSite( const utf8* pName, source_location location )
    {
        return engine::EngineScopeUtil::getSubsystem<FrameProfilerSubsystem>().registerScopeSite( pName, location );
    }

    ProfileScopeID FrameProfilerSubsystem::registerEngineNamedScope( const utf8* pPrefix, const utf8* pName, const ProfileStatGroup* pGroup, source_location location )
    {
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() == false )
            return ProfileScopeID{};
        return engine::EngineScopeUtil::getSubsystem<FrameProfilerSubsystem>().registerNamedScopeSite( pPrefix, pName, location, pGroup );
    }

    uint32 FrameProfilerSubsystem::registerEngineCounter( const utf8* pName )
    {
        return engine::EngineScopeUtil::getSubsystem<FrameProfilerSubsystem>().registerScope( pName );
    }

    void FrameProfilerSubsystem::addEngineCount( uint32 slot, uint64 count )
    {
        engine::EngineScopeUtil::getSubsystem<FrameProfilerSubsystem>().addCount( slot, count );
    }

    bool FrameProfilerSubsystem::isEngineEnabled()
    {
        return engine::EngineScopeUtil::getSubsystem<FrameProfilerSubsystem>().isEnabled();
    }

    uint32 FrameProfilerSubsystem::getScopeCount() const
    {
        return MathUtil::min( _scopeCount.load( std::memory_order_acquire ), kMaxScope );
    }

    const utf8* FrameProfilerSubsystem::findScopeName( uint32 slot ) const
    {
        if ( slot >= getScopeCount() )
            return nullptr;
        const ScopedProfile* pScope = findScope( slot );
        return pScope != nullptr ? pScope->_pName.load( std::memory_order_acquire ) : nullptr;
    }

    bool FrameProfilerSubsystem::isCounterScope( uint32 slot ) const
    {
        const ScopedProfile* pScope = findScope( slot );
        return pScope != nullptr && pScope->_bCounter.load( std::memory_order_relaxed );
    }

    const ProfileStatGroup* FrameProfilerSubsystem::findScopeGroup( uint32 slot ) const
    {
        // 이름을 acquire 로 본 뒤에야 그룹이 실린 것이 보장된다.
        if ( findScopeName( slot ) == nullptr )
            return nullptr;
        return findScope( slot )->_pGroup; // 이름이 실렸으면 쪽이 올라와 있다
    }

    ProcessorType FrameProfilerSubsystem::getScopeDevice( uint32 slot ) const
    {
        if ( findScopeName( slot ) == nullptr )
            return ProcessorType::CPU;
        return findScope( slot )->_device;
    }

    uint64 FrameProfilerSubsystem::getLastFrameNanos( uint32 slot ) const
    {
        const ScopedProfile* pScope = findScope( slot );
        return pScope != nullptr ? pScope->_lastNanos.load( std::memory_order_relaxed ) : 0;
    }

    float64 FrameProfilerSubsystem::getLastFrameMilliseconds( uint32 slot ) const
    {
        return static_cast<float64>( getLastFrameNanos( slot ) ) / static_cast<float64>( constant::time::kNanosecondsPerMillisecond );
    }

    uint64 FrameProfilerSubsystem::getLastFrameCount( uint32 slot ) const
    {
        const ScopedProfile* pScope = findScope( slot );
        return pScope != nullptr ? pScope->_lastCalls.load( std::memory_order_relaxed ) : 0;
    }

    uint64 FrameProfilerSubsystem::getLastFrameIdleWorkerNanos( uint32 slot ) const
    {
        const ScopedProfile* pScope = findScope( slot );
        return pScope != nullptr ? pScope->_lastIdleWorkerNanos.load( std::memory_order_relaxed ) : 0;
    }

    int64 FrameProfilerSubsystem::computeIdleWorkersX10( uint64 idleWorkerNanos, uint64 nanos )
    {
        return nanos > 0 ? static_cast<int64>( idleWorkerNanos * static_cast<uint64>( kProfileTenthScale ) / nanos ) : 0;
    }

    void FrameProfilerSubsystem::addSample( uint32 slot, uint64 nanos, uint64 idleWorkerNanos )
    {
        ScopedProfile* const pScope = findScope( slot );
        if ( pScope == nullptr )
            return;
        pScope->_frameNanos.fetch_add( nanos, std::memory_order_relaxed );
        pScope->_frameCalls.fetch_add( 1, std::memory_order_relaxed );
        if ( idleWorkerNanos > 0 )
            pScope->_frameIdleWorkerNanos.fetch_add( idleWorkerNanos, std::memory_order_relaxed );
    }

    void FrameProfilerSubsystem::addCount( uint32 slot, uint64 count )
    {
        ScopedProfile* const pScope = findScope( slot );
        if ( pScope == nullptr || isEnabled() == false )
            return;
        // 표시만 한 번 세운다. 매번 store 하면 워커 여럿이 같은 캐시 줄을 두드린다.
        if ( pScope->_bCounter.load( std::memory_order_relaxed ) == false )
            pScope->_bCounter.store( true, std::memory_order_relaxed );
        pScope->_frameCalls.fetch_add( count, std::memory_order_relaxed );
    }

    void FrameProfilerSubsystem::addParallelForCounts( span<const ParallelForSiteStats> listSite )
    {
        if ( isEnabled() == false )
            return;
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag };
        for ( const ParallelForSiteStats& site : listSite )
        {
            if ( site._siteIndex >= _listParallelForSlots.size() )
                _listParallelForSlots.resize( static_cast<size_t>( site._siteIndex ) + 1 );
            ParallelForSlots& slots = _listParallelForSlots[site._siteIndex];
            if ( StringUtil::equals( slots._siteName.c_str(), site._pName ) == false )
            {
                StringBuilder<constant::buffer::kMax128> counterName;
                counterName.appendFormat( "Task.CallerChunks.%#", site._pName );
                slots._callerSlot = registerScope( counterName.c_str() );
                counterName.clear();
                counterName.appendFormat( "Task.WorkerChunks.%#", site._pName );
                slots._workerSlot = registerScope( counterName.c_str() );
                slots._siteName   = site._pName;
            }
            if ( site._callerChunkCount > 0 )
                addCount( slots._callerSlot, site._callerChunkCount );
            if ( site._workerChunkCount > 0 )
                addCount( slots._workerSlot, site._workerChunkCount );
        }
    }

    void FrameProfilerEnableRequest::set( FrameProfilerSubsystem& profiler, bool bHeld )
    {
        profiler.getEnableCount().set( *this, bHeld );
    }

    void FrameProfilerEnableRequest::Count::set( FrameProfilerEnableRequest& request, bool bHeld )
    {
        if ( request.isHeld() == bHeld )
            return;
        request._bHeld = bHeld ? SW_TRUE : SW_FALSE;
        if ( bHeld )
        {
            _heldCount.fetch_add( 1u, std::memory_order_relaxed );
            return;
        }
        [[maybe_unused]] const uint32 previous = _heldCount.fetch_sub( 1u, std::memory_order_relaxed );
        SW_ASSERT( previous > 0u );
    }

    void FrameProfilerSubsystem::beginFrame()
    {
        // 여기서 누적을 지우지 않는다. 지우면 `endFrame` 과 이 호출 사이에 렌더 스레드가 더한 샘플이 통째로 버려진다.
        // 렌더 스레드는 게임 스레드와 다른 박자로 돌기 때문에 그 구간에 걸리는 스코프가 매 프레임 같은 것들이라, 그 스코프만
        // 골라 표에서 사라지거나(sampledFrames=0) 중첩된 구간의 합이 바깥 구간보다 커지는 표가 나온다.
        //
        // `endFrame` 이 exchange 로 읽으면서 0 으로 바꾼다. 창이 닫힌 뒤 더해진 샘플은
        // 버려지지 않고 다음 창으로 넘어간다. 그래서 이 함수는 창이 열렸다는 표시일 뿐이다.
        // 타임라인의 프레임 경계만 남긴다(기록 중일 때).
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag };
        if ( isEnabled() )
            _timeline.recordFrameBegin( static_cast<uint64>( MonotonicClock::now().count() ) );
    }

    void FrameProfilerSubsystem::endFrame()
    {
        if ( isEnabled() == false )
            return;
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag };

#if SW_PROFILER_BACKEND_COMPILED
        // 카운터는 외부 출력에 프레임당 합의 그래프로 나간다(시간 구간은 스코프가 직접 남긴다).
        IProfilerBackend* pBackend = ProfilerBackend::getActiveBackend();
#endif
        const uint32 count = getScopeCount();
        for ( uint32 index = 0; index < count; ++index )
        {
            ScopedProfile* const pScope = findScope( index );
            if ( pScope == nullptr )
                continue;
            ScopedProfile& scope = *pScope;
            // 읽기와 비우기가 한 연산이어야 한다. 그 사이에 렌더 스레드가 더한 값이 사라지면 안 된다.
            const uint64 calls           = scope._frameCalls.exchange( 0, std::memory_order_relaxed );
            const uint64 nanos           = scope._frameNanos.exchange( 0, std::memory_order_relaxed );
            const uint64 idleWorkerNanos = scope._frameIdleWorkerNanos.exchange( 0, std::memory_order_relaxed );
            scope._lastIdleWorkerNanos.store( idleWorkerNanos, std::memory_order_relaxed );
            scope._lastCalls.store( calls, std::memory_order_relaxed );
            scope._lastNanos.store( nanos, std::memory_order_relaxed );
#if SW_PROFILER_BACKEND_COMPILED
            if ( pBackend != nullptr && scope._bCounter.load( std::memory_order_relaxed ) )
                plotCounter( *pBackend, scope, calls );
#endif
            if ( calls == 0 )
                continue;

            scope._totalNanos += nanos;
            scope._totalCalls += calls;
            scope._totalIdleWorkerNanos += idleWorkerNanos;
            if ( scope._sampledFrames == 0 || nanos < scope._minNanos )
                scope._minNanos = nanos;
            scope._maxNanos = MathUtil::max( nanos, scope._maxNanos );
            ++scope._arrBucket[getBucketOf( nanos )];
            ++scope._sampledFrames;
        }
        _frameCount.fetch_add( 1, std::memory_order_relaxed );
    }

    uint64 FrameProfilerSubsystem::getPercentileNanos( uint32 slot, uint32 percent ) const
    {
        const ScopedProfile* const pScope = findScope( slot );
        if ( pScope == nullptr || percent == 0 )
            return 0;
        const ScopedProfile& scope = *pScope;
        if ( scope._sampledFrames == 0 )
            return 0;

        // 순위 규칙은 `SampleStats` 하나다(1 부터, 올림 — p99 는 100 프레임 중 99 번째). 100 을 넘는 백분위는 100 으로 본다.
        const uint64 rank       = SampleStats::getNearestRank( scope._sampledFrames, percent );
        uint64       cumulative = 0;
        for ( uint32 bucket = 0; bucket < kBucketCount; ++bucket )
        {
            cumulative += scope._arrBucket[bucket];
            if ( cumulative >= rank )
                return getBucketLowerNanos( bucket );
        }
        return scope._maxNanos;
    }

    void FrameProfilerSubsystem::report( [[maybe_unused]] const utf8* pTitle ) const
    {
        // 보고는 Info 로그로만 나간다. 배포본에서는 SW_LOG_INFO 가 사라지므로 아래 전부가 출력
        // 없는 계산이 되므로 로그가 컴파일될 때만 돈다.
#if SW_LOG_LEVEL_COMPILED( SW_LOG_VERBOSITY_INFO )
        const uint64 frames = _frameCount.load( std::memory_order_relaxed );
        if ( frames == 0 )
        {
            SW_LOG_INFO_ID( "FrameProfilerSubsystem.NoFramesCollected", "[Profile] %# - no frames were collected.", pTitle != nullptr ? pTitle : "" );
            return;
        }

        fixed_string<constant::buffer::kMax64> nameColumn;
        padRight( nameColumn, "scope", kScopeNameColumnWidth );

        SW_LOG_INFO_ID( "FrameProfilerSubsystem.Frames", "[Profile] ===== %# — %# frames =====", pTitle != nullptr ? pTitle : "", frames );
        SW_LOG_INFO_ID( "FrameProfilerSubsystem.AvgUsP50Us", "[Profile] %#  avg_us   p50_us   p99_us   min_us   max_us   per_frame   frames", nameColumn.c_str() );

        vector<FrameProfileScopeSummary> listSummary;
        collectScopeSummaries( listSummary );
        for ( const FrameProfileScopeSummary& summary : listSummary )
        {
            // 시간이 0 인 구간은 순수 카운터(SW_PROFILE_COUNT)다. 시간 열은 의미가 없다.
            padRight( nameColumn, summary._name.c_str(), kScopeNameColumnWidth );
            SW_LOG_INFO_ID( "FrameProfilerSubsystem.ScopeRow", "[Profile] %#  %#   %#   %#   %#   %#   %#.%#   %#", nameColumn.c_str(), summary._avgMicro, summary._p50Micro,
                            summary._p99Micro, summary._minMicro, summary._maxMicro, summary._callsPerFrameX10 / kProfileTenthScale, summary._callsPerFrameX10 % kProfileTenthScale, summary._sampledFrames );
        }
#endif
    }

    void FrameProfilerSubsystem::collectScopeSummaries( vector<FrameProfileScopeSummary>& outListSummary ) const
    {
        const auto toMicro = []( uint64 nanos )
        { return static_cast<int64>( nanos / constant::time::kNanosecondsPerMicrosecond ); };
        const uint32 count = getScopeCount();
        for ( uint32 index = 0; index < count; ++index )
        {
            const ScopedProfile* const pScope = findScope( index );
            if ( pScope == nullptr )
                continue;
            const ScopedProfile& scope      = *pScope;
            const utf8*          pScopeName = scope._pName.load( std::memory_order_acquire );
            if ( scope._sampledFrames == 0 || pScopeName == nullptr )
                continue;
            FrameProfileScopeSummary summary;
            summary._name             = pScopeName;
            summary._sampledFrames    = static_cast<int64>( scope._sampledFrames );
            summary._avgMicro         = toMicro( scope._totalNanos / scope._sampledFrames );
            summary._p50Micro         = toMicro( getPercentileNanos( index, SampleStats::kPercentMedian ) );
            summary._p99Micro         = toMicro( getPercentileNanos( index, SampleStats::kPercentTail ) );
            summary._minMicro         = toMicro( scope._minNanos );
            summary._maxMicro         = toMicro( scope._maxNanos );
            summary._callsPerFrameX10 = static_cast<int64>( ( scope._totalCalls * kProfileTenthScale ) / scope._sampledFrames );
            summary._idleWorkersX10   = computeIdleWorkersX10( scope._totalIdleWorkerNanos, scope._totalNanos );
            outListSummary.push_back( std::move( summary ) );
        }
    }

    void FrameProfilerSubsystem::collectLastFrameScopes( vector<FrameStatsScopeSample>& outListScope ) const
    {
        outListScope.clear();
        if ( isEnabled() == false )
            return;
        const uint32 scopeCount = getScopeCount();
        outListScope.reserve( scopeCount );
        for ( uint32 slot = 0; slot < scopeCount; ++slot )
        {
            const utf8* const pName = findScopeName( slot );
            const uint64      calls = getLastFrameCount( slot );
            if ( pName == nullptr || calls == 0 )
                continue;
            outListScope.push_back( FrameStatsScopeSample{ pName, getLastFrameNanos( slot ), calls, getLastFrameIdleWorkerNanos( slot ) } );
        }
    }

    void FrameProfilerSubsystem::fillFrameScopeSummary( const FrameStatsScopeSample& sample, FrameProfileScopeSummary& outRow )
    {
        const int64 micro        = static_cast<int64>( sample._nanos / constant::time::kNanosecondsPerMicrosecond );
        outRow._name             = sample._pName;
        outRow._sampledFrames    = 1;
        outRow._avgMicro         = micro;
        outRow._p50Micro         = micro;
        outRow._p99Micro         = micro;
        outRow._minMicro         = micro;
        outRow._maxMicro         = micro;
        outRow._callsPerFrameX10 = static_cast<int64>( sample._calls * kProfileTenthScale );
        outRow._idleWorkersX10   = computeIdleWorkersX10( sample._idleWorkerNanos, sample._nanos );
    }

    void FrameProfilerSubsystem::reset()
    {
        const uint32 count = getScopeCount();
        for ( uint32 index = 0; index < count; ++index )
        {
            ScopedProfile* const pScope = findScope( index );
            if ( pScope == nullptr )
                continue;
            ScopedProfile& scope = *pScope;
            scope._frameNanos.store( 0, std::memory_order_relaxed );
            scope._frameCalls.store( 0, std::memory_order_relaxed );
            scope._frameIdleWorkerNanos.store( 0, std::memory_order_relaxed );
            scope._lastIdleWorkerNanos.store( 0, std::memory_order_relaxed );
            scope._lastNanos.store( 0, std::memory_order_relaxed );
            scope._lastCalls.store( 0, std::memory_order_relaxed );
            scope._totalNanos           = 0;
            scope._totalCalls           = 0;
            scope._totalIdleWorkerNanos = 0;
            scope._minNanos             = 0;
            scope._maxNanos             = 0;
            scope._sampledFrames        = 0;
            Memory::set( scope._arrBucket, 0, sizeof( scope._arrBucket ) );
        }
        _frameCount.store( 0, std::memory_order_relaxed );
    }

    void FrameProfilerSubsystem::plotCounter( IProfilerBackend& backend, ScopedProfile& scope, uint64 value )
    {
        // 그래프 이름은 프로세스 수명 사본이어야 한다 — 뷰어는 이름을 나중에 묻고, 구간 이름 intern 풀은 엔진 종료 때 내린다.
        const utf8* pPlotName = scope._pPlotName.load( std::memory_order_acquire );
        if ( pPlotName == nullptr )
        {
            pPlotName = ProfilerBackend::internName( scope._pName.load( std::memory_order_acquire ) );
            if ( pPlotName == nullptr )
                return;
            scope._pPlotName.store( pPlotName, std::memory_order_release );
        }
        backend.plotValue( pPlotName, static_cast<float64>( value ) );
    }

    // 외부 프로파일러 출력(`ProfilerBackend`)은 프레임 프로파일러 바로 앞에, 엔진 범위가 모두 사라진 뒤에 내린다 — 할당 관찰을 떼고 출력을 비운다.
    // 켜는 쪽은 개발 도구다(실행 인자 `-gv_tracy` 는 `ProfilerLaunchSubsystem`, 에디터의 "Tracy 열기" 는 `TracyProfilerBackend::start`). 출력 객체(Tracy)는 프로세스 수명이라 남은 구간을 닫을 수 있다.
    SW_ENGINE_SUBSYSTEM( FrameProfilerSubsystem, Shared, []( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& /*build*/ )
    {
        (void)scope.emplaceSubsystem<FrameProfilerSubsystem>();
        static constexpr const utf8* kArrDependency[] = { FrameProfilerSubsystem::kSubsystemName };
        (void)scope.getScope().addStep( "ProfilerBackend", MemoryTag::EngineMisc, kArrDependency, nullptr, []()
        { ProfilerBackend::shutdown(); } );
    } );
} // namespace sw
