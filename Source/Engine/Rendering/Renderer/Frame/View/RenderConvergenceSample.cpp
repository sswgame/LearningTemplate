#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/View/RenderConvergenceSample.h"

#include "Core/Base/atomic.h"
#include "Core/Concurrency/SeqlockCell.h"
#include "Core/Math/BitUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"

namespace sw
{
    /**
     * @class RenderConvergenceStatusSubsystem
     * @brief 주 렌더러의 마지막 정착 값(렌더 스레드가 쓰고 게임 스레드가 읽는다)을 엔진 범위에서 듭니다 — 엔진을 다시 세우면 새로 선다(`FrameFogVolumeSubsystem` 와 같은 모양).
     * @details 갱신기가 읽는 실시간 GI 조건의 문턱도 여기 든다. 다른 렌더 정착 조건의 문턱은 개발 도구가 든다(`RenderStabilityWatches.cpp`).
     */
    class RenderConvergenceStatusSubsystem final : public Subsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "RenderConvergenceStatus", MemoryTag::RenderCPU );

        /// @brief 마지막 정착 값입니다. 렌더 스레드를 켜고 끄면 쓰는 스레드가 바뀌어 여러 쓰기 칸으로 둔다. 마지막 표본이 남아야 해서 겹치면 기다려 쓴다. 올리기 전에는 비어 있다.
        SeqlockCell<optional<RenderConvergenceSample>, SeqlockWriters::Multiple> _sample;
        atomic<uint64>                                                           _presentedFrameCount; ///< 장치의 프레임 끝에 넘긴 프레임 수(`RenderPresentCounter`)
        /// @brief 실시간 GI 조건의 문턱(`_mapConditionThreshold.RenderRealtimeGI`)의 `float32` 비트입니다. 렌더 스레드도 읽어 원자 값이다. 싣지 않았으면 0(실을 수 있는 값은 0 보다 크다)
        atomic<uint32> _maxGIErrorBits;

        RenderConvergenceStatusSubsystem()
            : _sample{ optional<RenderConvergenceSample>{} }
            , _presentedFrameCount{ 0 }
            , _maxGIErrorBits{ 0 }
        {
        }

    private:
        SW_SUBSYSTEM_SLOT( RenderConvergenceStatusSubsystem, Required, HostOnly );
    };

    uint32 RenderConvergenceSample::advanceStillFrames( uint32 previous, bool bTAAHistoryReset, bool bCameraStill, bool bObjectMotion )
    {
        const bool bStill = bTAAHistoryReset == false && bCameraStill && bObjectMotion == false;
        return bStill ? previous + 1u : 0u;
    }

    bool RenderConvergenceSample::isAccumulationReset( bool bHistoryReset, bool bTAAThisFrame, bool bTAAHistoryReset )
    {
        return bHistoryReset || ( bTAAThisFrame && bTAAHistoryReset );
    }

    float32 RenderConvergenceSample::advanceExposureError( float32 previous, bool bReset, bool bMoved, float32 rangeEv, float32 slowerAdaptRate )
    {
        const float32 range = MathUtil::max( 0.0f, rangeEv );
        if ( bReset || range <= 0.0f )
            return 0.0f;
        const float32 start = bMoved ? range : MathUtil::min( previous, range );
        return start * ( 1.0f - MathUtil::clamp( slowerAdaptRate, 0.0f, 1.0f ) );
    }

    void RenderConvergenceSample::addTemporalView( uint32 cameraStillFrameCount, uint32 nextJitterSampleIndex )
    {
        _cameraStillFrameCount = _bTemporalAccumulation == SW_TRUE ? MathUtil::min( _cameraStillFrameCount, cameraStillFrameCount ) : cameraStillFrameCount;
        _temporalJitterPhase   = MathUtil::max( _temporalJitterPhase, nextJitterSampleIndex );
        _bTemporalAccumulation = SW_TRUE;
    }

    void RenderConvergenceSample::addFixedWeightHistory( uint32 frames, float32 firstSampleShare )
    {
        if ( _bFixedWeightHistory == SW_FALSE || firstSampleShare > _historyShare )
        {
            _historyShare  = firstSampleShare;
            _historyFrames = frames;
        }
        _bFixedWeightHistory = SW_TRUE;
    }

    void RenderConvergenceSample::publish( const optional<RenderConvergenceSample>& sample )
    {
        engine::EngineScopeUtil::getSubsystem<RenderConvergenceStatusSubsystem>()._sample.writeRetrying( sample );
    }

    optional<RenderConvergenceSample> RenderConvergenceSample::readPublished()
    {
        // 한 번에 올린 값 한 벌을 읽는다(정착 조건이 여러 칸을 한 표본으로 본다). 쓰기와 겹치면 끝나기를 기다린다.
        optional<RenderConvergenceSample> sample{};
        engine::EngineScopeUtil::getSubsystem<RenderConvergenceStatusSubsystem>()._sample.readWaiting( sample );
        return sample;
    }

    float32 RenderConvergenceSample::readMaxGIError()
    {
        return BitUtil::bitsToFloat( engine::EngineScopeUtil::getSubsystem<RenderConvergenceStatusSubsystem>()._maxGIErrorBits.load( std::memory_order_relaxed ) );
    }

    void RenderConvergenceSample::setMaxGIErrorThreshold( float32 maxError )
    {
        engine::EngineScopeUtil::getSubsystem<RenderConvergenceStatusSubsystem>()._maxGIErrorBits.store( BitUtil::floatToBits( maxError ), std::memory_order_relaxed );
    }

    void RenderPresentCounter::addOne()
    {
        engine::EngineScopeUtil::getSubsystem<RenderConvergenceStatusSubsystem>()._presentedFrameCount.fetch_add( 1, std::memory_order_relaxed );
    }

    uint64 RenderPresentCounter::read()
    {
        return engine::EngineScopeUtil::getSubsystem<RenderConvergenceStatusSubsystem>()._presentedFrameCount.load( std::memory_order_relaxed );
    }

    SW_ENGINE_SUBSYSTEM( RenderConvergenceStatusSubsystem, Shared, engine::kDefaultSubsystemFactory );
} // namespace sw
