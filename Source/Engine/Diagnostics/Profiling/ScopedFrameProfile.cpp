#include "pch.h"

#include "Engine/Diagnostics/Profiling/ScopedFrameProfile.h"

#include "Core/Math/MathUtil.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Diagnostics/Profiling/ProfilerBackend.h"

namespace sw
{
    namespace
    {
        /** @brief 이 스레드에서 지금 열린 계측 구간 수입니다(타임라인의 겹). */
        thread_local uint16 t_profileScopeDepth = 0;

#if SW_PROFILER_BACKEND_COMPILED
        /** @brief 단조 시각 @p nanos 까지 워커들이 놀던 시간의 합입니다. 태스크 서비스가 서기 전 · 내린 뒤의 구간은 0 입니다. */
        int64 readIdleWorkerNanos( uint64 nanos ) noexcept
        {
            // 조회 창구 대신 칸을 바로 읽는다: 원자 하나를 읽을 뿐이라 태스크 서비스의 초기화에 기대지 않는다. 창구로 물으면 다른 서브시스템의 초기화 안에서 연 계측 구간이
            // "선언하지 않은 의존" 으로 기동을 멈춘다(계측을 켠 네트워크 플레이의 서버 · 클라이언트).
            using Slot                        = SubsystemSlotOf<TaskSubsystem>;
            const TaskSubsystem* const pTasks = static_cast<const Slot::Access*>( Slot::getSlot()._pBound );
            return pTasks != nullptr ? pTasks->getWorkerIdleNanos( MonotonicNanoseconds{ static_cast<int64>( nanos ) } ) : 0;
        }
#endif
    } // namespace

    ScopedFrameProfile::ScopedFrameProfile( const ProfileScopeID& scopeID ) noexcept
        : _startNanos{ 0 }
#if SW_PROFILER_BACKEND_COMPILED
        , _startIdleWorkerNanos{ 0 }
        , _pBackend{ nullptr }
        , _zoneToken{ 0 }
#endif
        , _slot{ scopeID._slot }
        , _depth{ 0 }
    {
#if SW_PROFILER_BACKEND_COMPILED
        // 외부 구간을 먼저 연다 — 닫을 때는 역순(시간 누적 뒤)이라 외부 구간이 이 표의 측정을 감싼다.
        IProfilerBackend* pBackend = ProfilerBackend::getActiveBackend();
        if ( pBackend != nullptr && scopeID._pSite != nullptr )
        {
            _pBackend  = pBackend;
            _zoneToken = pBackend->beginZone( *scopeID._pSite );
        }
#endif
        if ( _slot < FrameProfilerSubsystem::kMaxScope && engine::EngineScopeUtil::getSubsystem<FrameProfilerSubsystem>().isEnabled() )
        {
            _depth      = t_profileScopeDepth++;
            _startNanos = static_cast<uint64>( MonotonicClock::now().count() );
#if SW_PROFILER_BACKEND_COMPILED
            _startIdleWorkerNanos = readIdleWorkerNanos( _startNanos );
#endif
        }
        else
        {
            _slot = FrameProfilerSubsystem::kInvalidSlot;
        }
    }

    ScopedFrameProfile::~ScopedFrameProfile() noexcept
    {
        if ( _slot < FrameProfilerSubsystem::kMaxScope )
        {
            const uint64            endNanos = static_cast<uint64>( MonotonicClock::now().count() );
            FrameProfilerSubsystem& profiler = engine::EngineScopeUtil::getSubsystem<FrameProfilerSubsystem>();
#if SW_PROFILER_BACKEND_COMPILED
            // 시각을 읽은 뒤 칸을 읽기 전에 다른 워커가 놀기 시작 · 끝낼 수 있어 짧은 구간은 차가 음수일 수 있다.
            const uint64 idleWorkerNanos = static_cast<uint64>( MathUtil::max( readIdleWorkerNanos( endNanos ) - _startIdleWorkerNanos, int64{ 0 } ) );
#else
            constexpr uint64 idleWorkerNanos = 0;
#endif
            profiler.addSample( _slot, endNanos - _startNanos, idleWorkerNanos );
            --t_profileScopeDepth;
            // 타임라인은 켤 때만 남긴다 — 꺼져 있으면 bool 하나 읽기다.
            profiler.getTimeline().recordEvent( _slot, _startNanos, endNanos, _depth );
        }
#if SW_PROFILER_BACKEND_COMPILED
        if ( _pBackend != nullptr )
            _pBackend->endZone( _zoneToken );
#endif
    }
} // namespace sw
