/**
 * @file FrameProfileSessionSubsystem.cpp
 * @brief FrameProfileSessionSubsystem 구현입니다(워밍업 판정과 보고 시점).
 */
#include "pch.h"

#include "Dev/Tools/Profiling/FrameProfileSessionSubsystem.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Diagnostics/CacheStats.h"
#include "Core/Diagnostics/CallStackCapture.h"
#include "Core/Diagnostics/MemoryProfiler.h"
#include "Core/Diagnostics/SampleStats.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/DevToolsVariables.h"
#include "Dev/Tools/Profiling/Memory/MemorySnapshotSources.h"
#include "Dev/Tools/Profiling/Memory/MemoryTagReport.h"
#include "Dev/Tools/Profiling/Memory/RHIMemoryReport.h"
#include "Dev/Tools/Profiling/TraceRecorder.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Observability/ProcessMetrics.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Platform/Window/FramePacer.h"
#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIMemoryTracker.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHI.h"
#include "Engine/Rendering/Renderer/Interface/IEngineRenderer.h"

namespace sw
{
    namespace
    {
        /** @brief 프레임 간격 백분위 읽기와 캐시 계측(`CacheStats`) 보고입니다 — 측정 창 보고만 쓴다(개발 도구 전용이라 배포 엔진에 두지 않는다). */
        struct FrameProfileSessionSubsystemInternal
        {
            static constexpr int32 kTenthScale = 10; ///< 소수 첫째 자리까지 정수로 든다

            /** @brief 프레임 간격 히스토그램(칸 폭은 `FrameProfileSessionSubsystem::getPacingBinLowerMicro`)에서 누적이 @p rank(1 부터)에 처음 닿는 칸의 가운데 값(마이크로초)입니다. */
            static int64 computeBinMiddleMicroseconds( const uint32* pArrBin, uint32 binCount, uint64 rank )
            {
                uint64 seen     = 0;
                uint32 binIndex = 0;
                for ( ; binIndex < binCount; ++binIndex )
                {
                    seen += pArrBin[binIndex];
                    if ( seen >= rank )
                        break;
                }
                return ( FrameProfileSessionSubsystemInternal::getPacingBinLowerMicro( binIndex ) + FrameProfileSessionSubsystemInternal::getPacingBinLowerMicro( binIndex + 1 ) ) / 2;
            }

            static constexpr uint32 kItemCountTextSize = 24; ///< 항목 수 글 칸(int64 열 자리 + 부호)

            /**
             * @brief 캐시 계측(`CacheStats`)의 센 값과 `AssetManager` 의 캐시 목록을 합쳐 캐시마다 한 줄로 남기는 보고입니다.
             * @details 한 줄은 이름 · 항목 수 · 적중 · 실패 · 적중률 · 비우기 횟수입니다. 줄은 메모리 스냅숏의 캐시 시트와 같다(`MemorySnapshotSources::collectCacheRows`).
             *          계측에 칸이 없는 캐시는 적중 · 실패 자리에 사유를 찍는다. `-gv_profileFrames=N` 측정 창 보고 프레임에 GPU 메모리 표와 함께 나온다.
             *          적중 · 실패는 창 시작(워밍업 뒤, `CacheStats::markWindowStart`)부터의 값입니다.
             * @param pTitle 첫 줄에 찍는 보고 이름입니다(문자열 상수).
             */
            static void logReport( const utf8* pTitle )
            {
                const vector<MemorySnapshotSources::CacheRow> listRow = MemorySnapshotSources::collectEngineSources( 0 ).collectCacheRows();

                SW_LOG_INFO_ID( "CacheStats.CachesHitMissClear", "[CacheStats] %# - %# caches (hit / miss / clear counted since the measure window started; 'no counters' = the cache has no lookup to count)", pTitle,
                                listRow.size() );
                for ( const MemorySnapshotSources::CacheRow& row : listRow )
                {
                    utf8 arrItemCount[kItemCountTextSize]{};
                    formatstring( arrItemCount, static_cast<uint32>( sizeof( arrItemCount ) ), "%#", row._itemCount );
                    const utf8* pItemCount = row._bItemCountKnown ? arrItemCount : "?";
                    if ( row._bCounted == false )
                    {
                        SW_LOG_INFO_ID( "CacheStats.ItemsNoCounters", "[CacheStats]   %#  items %#  no counters (%#)", row._name, pItemCount,
                                        row._uncountedReason.empty() ? "declared counted but has no counter slot" : row._uncountedReason.c_str() );
                        continue;
                    }
                    const uint64 lookupCount = row._hitCount + row._missCount;
                    if ( lookupCount == 0 )
                    {
                        SW_LOG_INFO_ID( "CacheStats.ItemsHitMissRate", "[CacheStats]   %#  items %#  hit %#  miss %#  rate -  clear %#", row._name, pItemCount, row._hitCount, row._missCount, row._clearCount );
                        continue;
                    }
                    const float64 ratePercent = constant::ratio::kPercent<float64> * static_cast<float64>( row._hitCount ) / static_cast<float64>( lookupCount );
                    SW_LOG_INFO_ID( "CacheStats.ItemsHitMissRate2", "[CacheStats]   %#  items %#  hit %#  miss %#  rate %.1f%%  clear %#", row._name, pItemCount, row._hitCount, row._missCount, ratePercent,
                                    row._clearCount );
                }
            }

            /** @brief 워커마다 @p now 까지 놀던 시간(ns)입니다. 번호는 워커 번호다. */
            static vector<int64> collectWorkerIdleNanos( MonotonicNanoseconds now )
            {
                const TaskSubsystem& tasks = engine::EngineScopeUtil::getSubsystem<TaskSubsystem>();
                vector<int64>        listIdleNanos( tasks.getWorkerCount() );
                for ( uint32 workerIndex = 0; workerIndex < tasks.getWorkerCount(); ++workerIndex )
                {
                    listIdleNanos[workerIndex] = tasks.getWorkerIdleNanos( workerIndex, now );
                }
                return listIdleNanos;
            }

            /** @brief 칸 @p binIndex 의 아래 끝(마이크로초)입니다. */
            static int64 getPacingBinLowerMicro( uint32 binIndex )
            {
                if ( binIndex < FrameProfileSessionSubsystem::kPacingFineBinCount )
                    return static_cast<int64>( binIndex ) * FrameProfileSessionSubsystem::kPacingBinMicro;
                return FrameProfileSessionSubsystem::kPacingBinMicro * FrameProfileSessionSubsystem::kPacingFineBinCount + static_cast<int64>( binIndex - FrameProfileSessionSubsystem::kPacingFineBinCount ) * FrameProfileSessionSubsystem::kPacingCoarseBinMicro;
            }
        };
    } // namespace

    /**
     * @brief `-gv_profileFrames=N`: 워밍업 뒤 N 프레임을 재고 보고한 다음 종료합니다. 부하 시나리오(`<Load frames>`)는 실행기가 넣는다(`AutomationRunner::startLoadWindow`).
     * @details 선언이 여기 있는 이유: 이 스위치를 해석하고 판정하는 코드가 모두 이 파일에 있습니다.
     */
    SW_TEST_GLOBAL_VARIABLE_RANGE( int32, gv_profileFrames, 0, "프레임 프로파일 측정 프레임 수 (0=사용 안 함)", 0, MathUtil::kMaxInt32 );
    /**
     * @brief `-gv_profileSeconds=S`: 워밍업 뒤 S 초를 재고 보고한 다음 종료합니다. `-gv_profileFrames` 와 함께 주면 먼저 닿는 쪽이 끝냅니다.
     * @details 장시간 실행(soak)이 쓴다. 프레임 상한이 없으면 같은 프레임 수가 장면마다 몇 초인지 모른다. 부하 시나리오(`<Load>`)는 프레임 수로 끊는다.
     */
    SW_TEST_GLOBAL_VARIABLE_RANGE( int32, gv_profileSeconds, 0, "프레임 프로파일 측정 시간(초, 0=사용 안 함)", 0, MathUtil::kMaxInt32 );
    /**
     * @brief `-gv_profileAllocSites=N`: 측정 구간의 할당을 콜스택별로 세어 상위 N 곳을 보고합니다 (0=끄기).
     * @details 프레임당 할당 횟수는 시간 표에 보이지 않는 비용입니다. 잡았다 놓는 것은 살아 있는 양에 남지 않습니다.
     *          할당마다 콜스택을 잡으므로 느립니다. 숫자를 읽는 용도이지 프레임 시간을 같이 측정하는 용도가 아닙니다.
     */
    SW_TEST_GLOBAL_VARIABLE_RANGE( int32, gv_profileAllocSites, 0, "측정 구간의 할당을 콜스택별로 세어 상위 N 곳을 보고 (0=끄기)", 0, MathUtil::kMaxInt32 );
    /**
     * @brief `-gv_profileTracePath=<경로>`: 측정 창(워밍업 뒤 ~ 보고) 전체를 트레이스로 저장합니다(비면 끄기).
     * @details 성능 회귀 스크립트가 진 게임을 한 번 더 돌려 "어느 스레드의 어느 구간이 늘었나" 를 볼 파일을 남길 때 씁니다.
     *          긴 캡처가 사건마다 24 B 를 쓰므로 숫자를 측정하는 판에는 켜지 않습니다.
     */
    SW_TEST_GLOBAL_VARIABLE( sw::GlobalDiskPath, gv_profileTracePath, "", "측정 창 전체를 이 경로에 트레이스로 저장 (비면 끄기)" );
    /**
     * @brief `-gv_profileReportPath=<경로>`: 측정 창의 보고를 JSON 으로도 씁니다(비면 끄기). 회귀 스크립트가 로그 글을 긁지 않고 칸으로 읽는다.
     */
    SW_TEST_GLOBAL_VARIABLE( sw::GlobalDiskPath, gv_profileReportPath, "", "측정 창의 보고를 이 경로에 JSON 으로 저장 (비면 끄기)" );

    FrameProfileSessionSubsystem::FrameProfileSessionSubsystem( IEngineRenderer* pEngineRenderer, TraceRecorder& traceRecorder )
        : _pEngineRenderer{ pEngineRenderer }
        , _traceRecorder{ traceRecorder }
        , _frameTarget{ 0 }
        , _secondsTarget{ 0 }
        , _window{}
        , _report{}
        , _loadScale{ 0 }
        , _bActive{ SW_FALSE }
        , _bReported{ SW_FALSE }
        , _bExitOnCompletion{ SW_TRUE }
        , _bPacingOverridden{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    bool FrameProfileSessionSubsystem::isMeasureWindowDone( uint64 frames, uint64 frameTarget, int64 elapsedMicro, int64 secondsTarget )
    {
        const bool bFramesDone  = frameTarget > 0 && frames >= frameTarget;
        const bool bSecondsDone = secondsTarget > 0 && elapsedMicro >= secondsTarget * constant::time::kMicrosecondsPerSecond;
        return bFramesDone || bSecondsDone;
    }

    void FrameProfileSessionSubsystem::begin()
    {
        _frameTarget                     = static_cast<uint64>( gv_profileFrames );
        _secondsTarget                   = static_cast<int64>( gv_profileSeconds );
        _bActive                         = SW_TRUE;
        _window                          = MeasureWindow{}; // 앞 창(같은 프로세스가 앞서 잰 규모)의 히치 · 간격 · 회차가 이 창의 보고에 섞이지 않게 한다
        FrameProfilerSubsystem& profiler = engine::EngineScopeUtil::getSubsystem<FrameProfilerSubsystem>();
        _profilerRequest.set( profiler, true );
        profiler.reset(); // 워밍업을 지금부터 센다
        // 배경 창의 상한(`gv_backgroundFrameRate`)이 측정을 흐리지 않게 한다. 실행 인자가 고른 페이싱은 그대로 둔다.
        if ( gv_framePacing == FramePacingRequest::Auto )
        {
            gv_framePacing     = FramePacingRequest::FullSpeed;
            _bPacingOverridden = SW_TRUE;
        }
        SW_LOG_INFO_ID( "FrameProfileSessionSubsystem.ProfilingEnabledWarmupMeasure", "[Profile] Profiling enabled - warmup %# + measure %# frames / %# seconds (0 = no such criterion)", kWarmupFrames, _frameTarget, _secondsTarget );
    }

    EngineFrameExit FrameProfileSessionSubsystem::onFrameEnd( string_view activeSceneID )
    {
        if ( _bReported == SW_TRUE )
            return kEngineFrameRunning;
        if ( _bActive == SW_FALSE )
        {
            // 실행 인자로 준 목표는 첫 프레임 끝에, 부하 시나리오의 `<BeginLoadWindow/>` 프레임에 넣은 목표는 그 프레임 끝에 연다.
            if ( gv_profileFrames > 0 || gv_profileSeconds > 0 )
                begin();
            return kEngineFrameRunning;
        }
        if ( advance() == false )
            return kEngineFrameRunning;
        reportEngineTables( activeSceneID );
        return _bExitOnCompletion == SW_TRUE ? ProcessExitCode::Passed : kEngineFrameRunning;
    }

    bool FrameProfileSessionSubsystem::advance()
    {
        FrameProfilerSubsystem& profiler = engine::EngineScopeUtil::getSubsystem<FrameProfilerSubsystem>();
        const uint64            frames   = profiler.getFrameCount();

        // 워밍업(셰이더 컴파일·PSO 생성·트랜지언트 할당)이 첫 프레임들을 크게 부풀린다.
        // 그 구간을 통계에 섞으면 평균이 의미를 잃으므로 버리고 다시 센다.
        if ( _window._bWarmedUp == false )
        {
            if ( frames < kWarmupFrames )
                return false;

            // reset() 은 프레임 카운터도 0 으로 되돌린다. 플래그가 없으면 이 조건이 60
            // 프레임마다 다시 참이 되어 영원히 워밍업만 한다.
            _window._bWarmedUp                  = true;
            _window._measureStart               = MonotonicClock::now();
            _window._lastFrameEnd               = _window._measureStart;
            _window._listWorkerIdleNanosAtStart = FrameProfileSessionSubsystemInternal::collectWorkerIdleNanos( _window._measureStart );
            profiler.reset();
            _window._listWorstFrameScope.reserve( profiler.getScopeCount() ); // 재는 쪽의 할당이 프레임당 할당 수에 들지 않게 세기 전에 잡는다
            CacheStats::markWindowStart();                                    // 캐시 적중 · 실패는 워밍업(첫 로드가 모두 실패)을 빼고 센다
            SW_LOG_INFO_ID( "FrameProfileSessionSubsystem.DiscardedWarmupFramesMeasuring", "[Profile] Discarded %# warmup frames. Measuring %# frames from now.", kWarmupFrames,
                            _frameTarget );
            if ( gv_profileTracePath.get().empty() == false )
            {
                const DevCommandResult started  = _traceRecorder.startRecording( Duration::zero(), gv_profileTracePath.getPath(), 0 );
                _window._bTraceRecordingStarted = started.has_value();
                if ( started.has_value() == false )
                    SW_LOG_WARNING_ID( "FrameProfileSessionSubsystem.TraceCaptureNotStarted", "[Profile] trace capture not started: %#", started.error()._reason );
            }
            // 할당 횟수도 같은 측정 구간에서 센다. 시간 표에는 보이지 않는 비용이다. 프로파일러가 없는 구성도 있다.
            MemoryProfiler* pMemory = engine::EngineScopeUtil::findSubsystem<MemoryProfiler>();
            if ( pMemory != nullptr )
            {
                _window._bTrackingWasEnabled    = pMemory->isTrackingEnabled();
                _window._bDetailedTrackingWasOn = pMemory->isDetailedTrackingEnabled();
                pMemory->setTrackingEnabled( true );
                pMemory->resetPeaks();
                if ( gv_profileAllocSites > 0 )
                    pMemory->setDetailedTrackingEnabled( true );
                // 회차 자리를 세기 전에 모두 잡는다 — 재는 쪽의 할당이 프레임당 할당 수와 기울기에 들지 않게.
                _window._listTagCurve.assign( kMemoryTagCount, MemoryCurve{} );
                for ( MemoryCurve& curve : _window._listTagCurve )
                {
                    curve._listRound.reserve( kMemoryRoundCount );
                }
                _window._gpuCurve._listRound.reserve( kMemoryRoundCount );
                _window._allocationCountAtStart     = pMemory->getTotalAllocationCount();
                _window._bAllocationTrackingStarted = true;
            }
            return false;
        }

        const MonotonicNanoseconds frameEnd = MonotonicClock::now();
        recordFrameInterval( ( frameEnd - _window._lastFrameEnd ).toMicroseconds(), profiler );
        _window._lastFrameEnd                      = frameEnd;
        const MemoryProfiler* const pTrackedMemory = _window._bAllocationTrackingStarted ? engine::EngineScopeUtil::findSubsystem<MemoryProfiler>() : nullptr;
        const optional<uint32>      memoryRound    = findMemoryRound( frames, _frameTarget );
        if ( pTrackedMemory != nullptr && memoryRound.has_value() )
            recordMemoryRound( *pTrackedMemory, *memoryRound );
        if ( isMeasureWindowDone( frames, _frameTarget, ( frameEnd - _window._measureStart ).toMicroseconds(), _secondsTarget ) == false )
            return false;

        _bReported = SW_TRUE;
        profiler.report( "frame breakdown" );
        // 측정 구간의 벽시계 시간이다. 프레임이 실제로 몇 us 마다 나왔는지(처리량)를 본다. 구간 표만으로는 병목이 어디서 기다리는지 알 수 없다.
        // 보고를 먼저 채우고 로그 줄은 그 값을 찍는다(로그와 JSON 이 같은 수를 낸다).
        fillReport( profiler, frames, ( frameEnd - _window._measureStart ).toMicroseconds() );
        SW_LOG_INFO_ID( "FrameProfileSessionSubsystem.WallFramesMsUs", "[Profile] wall  %# frames in %# ms  = %# us/frame", frames, _report._elapsedMicro / constant::time::kMicrosecondsPerMillisecond, _report._microPerFrame );
        reportHitches();
        reportAllocations( frames );
        closeMeasureWindow( profiler );
        return true;
    }

    void FrameProfileSessionSubsystem::resetMeasureWindow()
    {
        if ( _bActive == SW_TRUE && _bReported == SW_FALSE )
            closeMeasureWindow( engine::EngineScopeUtil::getSubsystem<FrameProfilerSubsystem>() ); // 앞 시나리오가 창을 다 채우기 전에 졌다
        _bActive   = SW_FALSE;
        _bReported = SW_FALSE;
    }

    void FrameProfileSessionSubsystem::closeMeasureWindow( FrameProfilerSubsystem& profiler )
    {
        // 제가 연 기록만 닫는다 — 시작이 실패했으면(이미 다른 `profile.trace record` 가 돈다) 그 기록을 일찍 끊지 않는다.
        if ( _window._bTraceRecordingStarted )
            (void)_traceRecorder.finishRecording(); // 저장 경로 · 실패 이유는 finishRecording 이 로그로 남긴다
        _profilerRequest.set( profiler, false );
        MemoryProfiler* const pMemory = engine::EngineScopeUtil::findSubsystem<MemoryProfiler>();
        if ( _window._bAllocationTrackingStarted && pMemory != nullptr )
        {
            pMemory->setDetailedTrackingEnabled( _window._bDetailedTrackingWasOn );
            pMemory->setTrackingEnabled( _window._bTrackingWasEnabled );
        }
        if ( _bPacingOverridden == SW_FALSE )
            return;
        _bPacingOverridden = SW_FALSE;
        // 측정 중에 다른 쪽(콘솔 · 시나리오)이 고른 값이면 그 선택을 둔다 — 이 세션이 넣은 값일 때만 되돌린다.
        if ( gv_framePacing == FramePacingRequest::FullSpeed )
            gv_framePacing = FramePacingRequest::Auto;
    }

    void FrameProfileSessionSubsystem::reportEngineTables( string_view activeSceneID )
    {
        // CPU 메모리 태그 표 옆에 GPU 메모리 표를 둔다. 렌더러가 없는 호스트(전용 서버)는 표가 없다.
        RHI* const        pRHI       = _pEngineRenderer != nullptr ? _pEngineRenderer->findRHI() : nullptr;
        const bool        bHasDevice = pRHI != nullptr && pRHI->hasDevice();
        const string_view rhiBackend = bHasDevice ? string_view( pRHI->getDevice().getBackendName() ) : string_view{};
        if ( bHasDevice )
            RHIMemoryReport::logTypeTable( pRHI->getDevice().getMemoryTracker(), pRHI->getDevice().getBackendName() );
        // 캐시 적중 · 실패 표도 같은 자리에서 남긴다.
        FrameProfileSessionSubsystemInternal::logReport( "profile window" );
        // 기계 판독 보고(`-gv_profileReportPath`). 실패는 `saveToFile` 이 오류로 남긴다.
        if ( gv_profileReportPath.get().empty() )
            return;
        _report._rhiBackend = string( rhiBackend );
        _report._scene      = string( activeSceneID );
        (void)_report.saveToFile( gv_profileReportPath.getPath() );
    }

    void FrameProfileSessionSubsystem::fillReport( const FrameProfilerSubsystem& profiler, uint64 frames, int64 elapsedMicro )
    {
        FrameProfileReport& report = _report;
        report                     = FrameProfileReport{};
        report._build              = build::kConfigName;
        report._platform           = build::kPlatformName;
        report._target             = build::kTargetName;
        report._scale              = _loadScale;
        report._warmupFrames       = static_cast<int64>( kWarmupFrames );
        report._frames             = static_cast<int64>( frames );
        report._elapsedMicro       = elapsedMicro;
        report._microPerFrame      = elapsedMicro / static_cast<int64>( frames == 0 ? 1 : frames );
        report._listWorstFrameMicro.assign( std::begin( _window._arrWorstFrameMicro ), std::end( _window._arrWorstFrameMicro ) );
        for ( uint32 index = 0; index < static_cast<uint32>( SW_COUNT_OF( kArrHitchThresholdMicro ) ); ++index )
        {
            FrameProfileHitchCount hitch{};
            hitch._thresholdMicro = kArrHitchThresholdMicro[index];
            hitch._frameCount     = _window._arrHitchCount[index];
            report._listHitchCount.push_back( hitch );
        }
        const FramePacing pacing     = computePacing( _window._arrPacingBin, kPacingBinCount );
        report._pacingMedianMicro    = pacing._medianMicro;
        report._pacingOverOneAndHalf = pacing._overOneAndHalfMedian;
        report._pacingOverTwoAndHalf = pacing._overTwoAndHalfMedian;
        report._p95FrameMicro        = pacing._p95Micro;
        uint64 residentBytes         = 0;
        uint64 peakResidentBytes     = 0;
        if ( ProcessMetrics::tryGetResidentBytes( residentBytes, peakResidentBytes ) )
            report._peakResidentBytes = static_cast<int64>( peakResidentBytes );
        const MemoryProfiler* const pMemory             = engine::EngineScopeUtil::findSubsystem<MemoryProfiler>();
        const bool                  bAllocationsTracked = _window._bAllocationTrackingStarted && pMemory != nullptr;
        if ( bAllocationsTracked && frames > 0 )
        {
            const uint64 allocationCount   = pMemory->getTotalAllocationCount() - _window._allocationCountAtStart;
            report._allocationCount        = static_cast<int64>( allocationCount );
            report._allocationsPerFrameX10 = static_cast<int64>( ( allocationCount * FrameProfileSessionSubsystemInternal::kTenthScale ) / frames );
            report._allocationTracked      = 1;
            report._bMemoryBaseline        = _window._bTrackingWasEnabled;
            // 모든 태그를 쓴다. 비교기(`load-budget`)는 엔진 설정 `_memoryBudget` 의 범주를 칸 이름으로 찾고, 행이 없으면 결함으로 진다.
            // 최고치 0 인 태그(편집기 시나리오의 Navigation 등)를 거르면 예산이 아직 걸리지 않은 호스트에서 그 행이 빠진다.
            for ( uint32 tagIndex = 0; tagIndex < kMemoryTagCount; ++tagIndex )
            {
                const MemoryTag          tag   = static_cast<MemoryTag>( tagIndex );
                const MemoryProfileStats stats = pMemory->getStats( tag );
                FrameProfileMemoryTag    row{};
                row._name        = Memory::getMemoryTagName( tag );
                row._peakBytes   = static_cast<int64>( stats._peakAllocatedBytes );
                row._budgetBytes = static_cast<int64>( stats._budgetBytes );
                _window._listTagCurve[tagIndex].writeTo( row );
                report._listMemoryTag.push_back( std::move( row ) );
            }
            if ( _window._gpuCurve._listRound.empty() == false )
            {
                FrameProfileMemoryTag row{};
                row._name      = kGPUMemoryTagName;
                row._peakBytes = static_cast<int64>( _window._gpuCurve._peakBytes );
                _window._gpuCurve.writeTo( row );
                report._listMemoryTag.push_back( std::move( row ) );
            }
        }
        const vector<int64> listIdleNanos = FrameProfileSessionSubsystemInternal::collectWorkerIdleNanos( _window._measureStart + Duration::fromMicroseconds( elapsedMicro ) );
        for ( size_t workerIndex = 0; workerIndex < listIdleNanos.size(); ++workerIndex )
        {
            const int64 idleMicro = ( listIdleNanos[workerIndex] - _window._listWorkerIdleNanosAtStart[workerIndex] ) / constant::time::kNanosecondsPerMicrosecond;
            report._listWorkerBusyMicro.push_back( MathUtil::clamp( elapsedMicro - idleMicro, int64{ 0 }, elapsedMicro ) );
        }
        profiler.collectScopeSummaries( report._listScope );
        report._listWorstFrameScope.resize( _window._listWorstFrameScope.size() );
        for ( size_t index = 0; index < _window._listWorstFrameScope.size(); ++index )
        {
            FrameProfilerSubsystem::fillFrameScopeSummary( _window._listWorstFrameScope[index], report._listWorstFrameScope[index] );
        }
    }

    void FrameProfileSessionSubsystem::MemoryCurve::record( uint32 roundIndex, const LeakCurvePoint& live )
    {
        _peakBytes = MathUtil::max( _peakBytes, live._bytes );
        if ( _listRound.size() <= roundIndex )
            _listRound.resize( static_cast<size_t>( roundIndex ) + 1, live ); // 회차의 첫 프레임
        LeakCurvePoint& lowest = _listRound[roundIndex];
        lowest._bytes          = MathUtil::min( lowest._bytes, live._bytes );
        lowest._blockCount     = MathUtil::min( lowest._blockCount, live._blockCount );
    }

    void FrameProfileSessionSubsystem::MemoryCurve::writeTo( FrameProfileMemoryTag& outRow ) const
    {
        if ( _listRound.empty() )
            return;
        LeakCurveCriteria criteria;
        criteria._warmupRounds      = kMemoryWarmupRoundCount;
        const LeakCurveResult slope = criteria.evaluate( _listRound ); // 평평한지의 판정은 읽는 쪽(예산 대조)이 제 문턱으로 한다
        outRow._liveBytesFirst      = static_cast<int64>( _listRound.front()._bytes );
        outRow._liveBytesLast       = static_cast<int64>( _listRound.back()._bytes );
        outRow._slopeBytesPerRound  = MathUtil::roundToIntClamped<int64>( slope._slopeBytesPerRound );
        outRow._slopeBlocksPerRound = MathUtil::roundToIntClamped<int64>( slope._slopeBlocksPerRound );
    }

    optional<uint32> FrameProfileSessionSubsystem::findMemoryRound( uint64 frameNumber, uint64 frameTarget )
    {
        const bool bRoundsKnown = frameTarget >= kMemoryRoundCount && frameNumber > 0;
        if ( bRoundsKnown == false )
            return nullopt;
        return static_cast<uint32>( MathUtil::min<uint64>( ( frameNumber - 1 ) * kMemoryRoundCount / frameTarget, kMemoryRoundCount - 1 ) );
    }

    void FrameProfileSessionSubsystem::recordMemoryRound( const MemoryProfiler& memory, uint32 roundIndex )
    {
        for ( uint32 tagIndex = 0; tagIndex < kMemoryTagCount; ++tagIndex )
        {
            const MemoryProfileStats stats = memory.getStats( static_cast<MemoryTag>( tagIndex ) );
            _window._listTagCurve[tagIndex].record( roundIndex, LeakCurvePoint{ stats._currentAllocatedBytes, stats._currentAllocationCount } );
        }
        RHI* const pRHI = _pEngineRenderer != nullptr ? _pEngineRenderer->findRHI() : nullptr;
        if ( pRHI == nullptr || pRHI->hasDevice() == false )
            return;
        const RHIMemorySummary gpu = pRHI->getDevice().getMemoryTracker().makeSummary();
        _window._gpuCurve.record( roundIndex, LeakCurvePoint{ gpu._trackedBytes, gpu._liveCount } );
    }

    void FrameProfileSessionSubsystem::recordFrameInterval( int64 intervalMicro, const FrameProfilerSubsystem& profiler )
    {
        if ( intervalMicro > _window._arrWorstFrameMicro[0] )
            profiler.collectLastFrameScopes( _window._listWorstFrameScope );
        for ( uint32 index = 0; index < static_cast<uint32>( SW_COUNT_OF( kArrHitchThresholdMicro ) ); ++index )
        {
            if ( intervalMicro > kArrHitchThresholdMicro[index] )
                ++_window._arrHitchCount[index];
        }
        ++_window._arrPacingBin[findPacingBinIndex( intervalMicro )];
        // 큰 순으로 다섯 칸 — 들어갈 자리부터 뒤로 민다.
        for ( uint32 index = 0; index < FrameProfileReport::kWorstFrameCount; ++index )
        {
            if ( intervalMicro <= _window._arrWorstFrameMicro[index] )
                continue;
            for ( uint32 moveIndex = FrameProfileReport::kWorstFrameCount - 1; moveIndex > index; --moveIndex )
            {
                _window._arrWorstFrameMicro[moveIndex] = _window._arrWorstFrameMicro[moveIndex - 1];
            }
            _window._arrWorstFrameMicro[index] = intervalMicro;
            return;
        }
    }

    void FrameProfileSessionSubsystem::reportHitches() const
    {
        StringBuilder<constant::buffer::kMax256> worst;
        for ( const int64 micro : _report._listWorstFrameMicro )
        {
            worst.appendFormat( "%# ", micro );
        }
        StringBuilder<constant::buffer::kMax256> over;
        for ( const FrameProfileHitchCount& hitch : _report._listHitchCount )
        {
            over.appendFormat( "  over%#us %#", hitch._thresholdMicro, hitch._frameCount );
        }
        SW_LOG_INFO_ID( "FrameProfileSessionSubsystem.HitchWorstUsOver", "[Profile] hitch  worst %#us%#", worst.view(), over.view() );
        // VSync 를 켠 실행이면 중앙 간격이 화면 주기라 over1.5x 가 주기를 하나 이상 놓친 프레임 수다.
        SW_LOG_INFO_ID( "FrameProfileSessionSubsystem.PacingMedianUsOver1", "[Profile] pacing  median %# us  over1.5x %#  over2.5x %#", _report._pacingMedianMicro, _report._pacingOverOneAndHalf, _report._pacingOverTwoAndHalf );
    }

    uint32 FrameProfileSessionSubsystem::findPacingBinIndex( int64 intervalMicro )
    {
        constexpr int64 kFineEndMicro = kPacingBinMicro * kPacingFineBinCount;
        const int64     binIndex      = intervalMicro < kFineEndMicro ? intervalMicro / kPacingBinMicro : kPacingFineBinCount + ( intervalMicro - kFineEndMicro ) / kPacingCoarseBinMicro;
        return static_cast<uint32>( MathUtil::clamp<int64>( binIndex, 0, static_cast<int64>( kPacingBinCount ) - 1 ) );
    }

    FrameProfileSessionSubsystem::FramePacing FrameProfileSessionSubsystem::computePacing( const uint32* pArrBin, uint32 binCount )
    {
        FramePacing pacing{};
        uint64      total = 0;
        for ( uint32 index = 0; index < binCount; ++index )
        {
            total += pArrBin[index];
        }
        if ( total == 0 )
            return pacing;

        // 순위는 다른 프레임 통계와 같은 최근접 순위다(`SampleStats`).
        pacing._medianMicro = FrameProfileSessionSubsystemInternal::computeBinMiddleMicroseconds( pArrBin, binCount, SampleStats::getNearestRank( total, SampleStats::kPercentMedian ) );
        pacing._p95Micro    = FrameProfileSessionSubsystemInternal::computeBinMiddleMicroseconds( pArrBin, binCount, SampleStats::getNearestRank( total, SampleStats::kPercentHigh ) );

        // 칸 아래 끝이 문턱 이상인 칸만 센다 — 문턱이 걸친 칸을 빼서 놓침을 부풀리지 않는다.
        const int64 oneAndHalf = pacing._medianMicro * 3 / 2;
        const int64 twoAndHalf = pacing._medianMicro * 5 / 2;
        for ( uint32 index = 0; index < binCount; ++index )
        {
            const int64 lowerMicro = FrameProfileSessionSubsystemInternal::getPacingBinLowerMicro( index );
            if ( lowerMicro >= oneAndHalf )
                pacing._overOneAndHalfMedian += pArrBin[index];
            if ( lowerMicro >= twoAndHalf )
                pacing._overTwoAndHalfMedian += pArrBin[index];
        }
        return pacing;
    }

    void FrameProfileSessionSubsystem::reportAllocations( uint64 frames ) const
    {
        // `fillReport` 가 추적 · 프로파일러 · 프레임 수를 보고 할당 칸을 채웠다.
        MemoryProfiler* pMemory = engine::EngineScopeUtil::findSubsystem<MemoryProfiler>();
        if ( _report._allocationTracked == 0 || pMemory == nullptr )
            return;

        MemoryTagReport::log( *pMemory, "profile window" );

        const int64 perFrameX10 = _report._allocationsPerFrameX10;
        SW_LOG_INFO_ID( "FrameProfileSessionSubsystem.AllocFrameSwAllocations", "[Profile] alloc/frame  %#.%#   (%# sw allocations / %# frames - std allocator and direct CRT calls excluded)",
                        perFrameX10 / FrameProfileSessionSubsystemInternal::kTenthScale, perFrameX10 % FrameProfileSessionSubsystemInternal::kTenthScale, _report._allocationCount, frames );

        if ( gv_profileAllocSites > 0 )
        {
            const vector<CallStackAllocationStats> listSite = pMemory->getTopCallStacks( MemoryProfiler::TopCallStackOrder::TotalCount );
            const size_t                           shown    = MathUtil::min<size_t>( listSite.size(), static_cast<size_t>( gv_profileAllocSites ) );
            SW_LOG_INFO_ID( "FrameProfileSessionSubsystem.TopAllocationSitesCount", "[Profile] Top %# allocation sites (by count in the measure window, of %# sites):", shown, listSite.size() );
            for ( size_t index = 0; index < shown; ++index )
            {
                const CallStackAllocationStats& site       = listSite[index];
                const uint64                    countX10   = ( site._totalCount * FrameProfileSessionSubsystemInternal::kTenthScale ) / frames;
                const uint64                    bytesFrame = site._totalBytes / frames;
                SW_LOG_INFO_ID( "FrameProfileSessionSubsystem.FrameBFrameTotal", "[Profile]  #%#  [%#]  %#.%# /frame  %# B/frame  (total %#)", index + 1, Memory::getMemoryTagName( site._tag ),
                                countX10 / FrameProfileSessionSubsystemInternal::kTenthScale, countX10 % FrameProfileSessionSubsystemInternal::kTenthScale, bytesFrame, site._totalCount );
                SW_LOG_INFO_ID( "FrameProfileSessionSubsystem.CallSite", "%#", CallStackCapture::symbolize( site._stack ).c_str() );
            }
        }
    }
} // namespace sw
