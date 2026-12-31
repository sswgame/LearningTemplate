#include "pch.h"

#include "Engine/Diagnostics/Profiling/ScopedFrameProfile.h"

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
    } // namespace

    ScopedFrameProfile::ScopedFrameProfile( const ProfileScopeID& scopeID ) noexcept
        : _startNanos{ 0 }
#if SW_PROFILER_BACKEND_COMPILED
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
            profiler.addSample( _slot, endNanos - _startNanos );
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
