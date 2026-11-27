#include "pch.h"

#include "Engine/Renderer/Frame/Timeline/GPUPassTimeline.h"

#include "Engine/Graphics/RHI/Diagnostics/RHITimestampFrame.h"
#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/RHI/IRHITimestampProvider.h"
#include "Engine/Graphics/RHI/RHIBackendInfo.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Profiling/ProfilerBackend.h"
#include "Engine/Renderer/Frame/Timeline/GPUTimestampSlotLayout.h"
#include "Engine/Renderer/Pipeline/RenderGraphPassDesc.h"

namespace sw
{
    // 로그 접두어는 옮기기 전과 같게 둔다(로그를 읽는 스크립트와 사람이 같은 이름으로 찾는다).
    GPUPassTimeline::GPUPassTimeline()
        : _listPassScope{}
        , _listFramePassScope{}
        , _exporter{}
        , _listPassSite{}
        , _listFramePassSite{}
        , _pProfiler{ nullptr }
        , _pFailedDevice{ nullptr }
        , _computeScopeSlot{ FrameProfilerSubsystem::kInvalidSlot }
        , _frameScopeSlot{ FrameProfilerSubsystem::kInvalidSlot }
    {
    }

    void GPUPassTimeline::bindProfiler( FrameProfilerSubsystem* pProfiler )
    {
        if ( pProfiler == _pProfiler )
            return;
        // 슬롯 번호는 그 프로파일러의 것이다. 다른 프로파일러에 옛 번호로 더하면 엉뚱한 구간에 쌓인다.
        _pProfiler        = pProfiler;
        _computeScopeSlot = FrameProfilerSubsystem::kInvalidSlot;
        _frameScopeSlot   = FrameProfilerSubsystem::kInvalidSlot;
        for ( PassScope& scope : _listPassScope )
        {
            scope._profilerSlot = FrameProfilerSubsystem::kInvalidSlot;
        }
        for ( PassScope& scope : _listFramePassScope )
        {
            scope._profilerSlot = FrameProfilerSubsystem::kInvalidSlot;
        }
    }

    bool GPUPassTimeline::isRecording() const
    {
        return _pProfiler != nullptr && _pProfiler->isEnabled();
    }

    uint32 GPUPassTimeline::getOrCreateScopeSlot( size_t passIndex, const string& passName )
    {
        if ( passIndex >= _listPassScope.size() )
            _listPassScope.resize( passIndex + 1 );
        PassScope& scope = _listPassScope[passIndex];
        if ( scope._profilerSlot != FrameProfilerSubsystem::kInvalidSlot && scope._passName == passName )
            return scope._profilerSlot;

        // 프로파일러는 이름 포인터를 가지고 있으므로 제자리에 머무는 곳에 둔다. intern 아레나는 프로세스가 끝날 때까지 그대로다.
        // 패스 이름은 유한한 집합이라 intern 이 늘어나지 않는다.
        StringBuilder<constant::buffer::kMax128> scopeText;
        scopeText.appendFormat( "GPU.%#", passName );
        const hashed_string scopeName{ scopeText.view() };
        scope._passName     = passName;
        scope._profilerSlot = _pProfiler->registerScope( scopeName.c_str() );
#if SW_PROFILER_BACKEND_COMPILED
        // Tracy GPU 타임라인에는 패스 이름 그대로 보인다(GPU 줄이라 `GPU.` 접두어가 필요 없다). 줄 번호는 패스 번호다.
        scope._pZoneSite = ProfilerBackend::registerZoneSite( passName.c_str(), "GPU pass", "Engine/Renderer", static_cast<uint32>( passIndex ) );
#endif
        return scope._profilerSlot;
    }

    uint32 GPUPassTimeline::getOrCreateFrameScopeSlot( size_t framePassIndex, const string& passName )
    {
        if ( framePassIndex >= _listFramePassScope.size() )
            _listFramePassScope.resize( framePassIndex + 1 );
        PassScope& scope = _listFramePassScope[framePassIndex];
        if ( scope._profilerSlot != FrameProfilerSubsystem::kInvalidSlot && scope._passName == passName )
            return scope._profilerSlot;
        // 이름 포인터를 프로파일러가 쥐므로 intern 아레나에 둔다(getOrCreateScopeSlot 과 같다).
        StringBuilder<constant::buffer::kMax128> scopeText;
        scopeText.appendFormat( "GPU.%#", passName );
        const hashed_string scopeName{ scopeText.view() };
        scope._passName     = passName;
        scope._profilerSlot = _pProfiler->registerScope( scopeName.c_str() );
#if SW_PROFILER_BACKEND_COMPILED
        // Tracy 에서는 프레임 그래프 구간의 자식으로 보인다(`GPUTimelineExporter::exportFrame`). 줄 번호는 뷰 패스 칸 뒤의 프레임 패스 번호다.
        scope._pZoneSite = ProfilerBackend::registerZoneSite( passName.c_str(), "GPU frame pass", "Engine/Renderer",
                                                              GPUTimestampSlotLayout::kTimedPassCapacity + static_cast<uint32>( framePassIndex ) );
#endif
        return scope._profilerSlot;
    }

    void GPUPassTimeline::reportAndExport( [[maybe_unused]] IRHIDevice* pDevice, [[maybe_unused]] const RHITimestampFrame& frame,
                                           [[maybe_unused]] const vector<RenderGraphPassDesc>& listPass, [[maybe_unused]] const vector<RenderGraphPassDesc>& listFramePass )
    {
#if SW_PROFILE_COMPILED
        // 계측 스위치는 `GPUFrameClock::readBack` 이 맞춘다. 자동 배율만 켠 프레임(프로파일러 꺼짐)은 패스 슬롯이 없어 보고하지 않는다.
        if ( isRecording() == false )
            return;
        reportFrame( frame, listPass, listFramePass );

        // 같은 값을 Tracy GPU 타임라인으로도 내보낸다. 쿼리를 따로 만들지 않는다.
        exportToExternalTimeline( pDevice, frame );
#endif
    }

    void GPUPassTimeline::reportFrame( const RHITimestampFrame& frame, const vector<RenderGraphPassDesc>& listPass, const vector<RenderGraphPassDesc>& listFramePass )
    {
        if ( _pProfiler == nullptr )
            return;
        FrameProfilerSubsystem& profiler              = *_pProfiler;
        const vector<float32>&  listGPUTimestampMicro = frame._listMicro;

        // 한 구간을 프로파일러에 넣는다. 음수는 그 슬롯이 이번 프레임에 기록되지 않았다는 표시다(패스를
        // 건너뛰었거나 첫 사이클). 한쪽만 음수여도 구간이 성립하지 않으므로 둘 다 본다.
        auto reportSpan = [&]( uint32 profilerSlot, size_t beginSlot, size_t endSlot ) -> float32
        {
            if ( endSlot >= listGPUTimestampMicro.size() )
                return -1.0f;
            const float32 beginMicro         = listGPUTimestampMicro[beginSlot];
            const float32 endMicro           = listGPUTimestampMicro[endSlot];
            const bool    bInvalidTimestamps = beginMicro < 0.0f || endMicro < 0.0f || endMicro < beginMicro;
            if ( bInvalidTimestamps )
                return -1.0f;
            const float32 micro = endMicro - beginMicro;
            profiler.addSample( profilerSlot, static_cast<uint64>( micro * constant::time::kNanosecondsPerMicrosecond ) );
            return endMicro;
        };

        float32 lastEndMicro{ -1.0f };
        for ( size_t passIndex = 0; passIndex < listPass.size(); ++passIndex )
        {
            if ( passIndex >= GPUTimestampSlotLayout::kTimedPassCapacity )
                break;
            const size_t  beginSlot = passIndex * 2;
            const float32 endMicro  = reportSpan( getOrCreateScopeSlot( passIndex, listPass[passIndex]._name ), beginSlot, beginSlot + 1 );
            if ( endMicro > lastEndMicro )
                lastEndMicro = endMicro;
        }
        // 프레임 패스(컬링 · 그리드 · 스킨 …)는 프레임 그래프 안이라 `GPU.Compute` 구간의 안쪽 조각이다 — 마지막 패스 끝(GPU.Frame)에는 넣지 않는다.
        for ( size_t framePassIndex = 0; framePassIndex < listFramePass.size(); ++framePassIndex )
        {
            const uint32 beginSlot = GPUTimestampSlotLayout::findFramePassSlot( framePassIndex );
            if ( beginSlot == constant::invalid_index::kUint32 )
                break;
            std::ignore = reportSpan( getOrCreateFrameScopeSlot( framePassIndex, listFramePass[framePassIndex]._name ), beginSlot, beginSlot + 1u );
        }

        // 패스 밖의 GPU 시간. `GPU.Frame` 은 프레임의 첫 명령부터 마지막 패스 끝까지다. 패스 합과의
        // 차이가 프레임 그래프, 업로드, 배리어다. 이것이 없으면 "패스는 270µs 인데 펜스는 왜 400µs 를
        // 기다리나" 에 답할 수 없다(프레임 사이 유휴는 여기 잡히지 않는다. 그건 CPU 쪽 RT.Frame 과의 차이다).
        if ( _computeScopeSlot == FrameProfilerSubsystem::kInvalidSlot )
            _computeScopeSlot = profiler.registerScope( "GPU.Compute" );
        if ( _frameScopeSlot == FrameProfilerSubsystem::kInvalidSlot )
            _frameScopeSlot = profiler.registerScope( "GPU.Frame" );
        reportSpan( _computeScopeSlot, GPUTimestampSlotLayout::kComputeBegin, GPUTimestampSlotLayout::kComputeEnd );
        if ( lastEndMicro >= 0.0f && GPUTimestampSlotLayout::kFrameBegin < listGPUTimestampMicro.size() )
        {
            const float32 frameBegin = listGPUTimestampMicro[GPUTimestampSlotLayout::kFrameBegin];
            if ( frameBegin >= 0.0f && lastEndMicro >= frameBegin )
                profiler.addSample( _frameScopeSlot, static_cast<uint64>( ( lastEndMicro - frameBegin ) * constant::time::kNanosecondsPerMicrosecond ) );
        }
    }

    void GPUPassTimeline::exportToExternalTimeline( [[maybe_unused]] IRHIDevice* pDevice, [[maybe_unused]] const RHITimestampFrame& frame )
    {
#if SW_PROFILER_BACKEND_COMPILED
        IProfilerBackend*      pBackend    = ProfilerBackend::getActiveBackend();
        IRHITimestampProvider* pTimestamps = pDevice != nullptr ? pDevice->findTimestampProvider() : nullptr;
        if ( pBackend == nullptr || pTimestamps == nullptr )
            return;

        if ( _exporter.isContextOpenFor( pDevice, pBackend ) == false )
        {
            // GPU 시계를 읽지 못하는 디바이스는 다시 묻지 않는다(DX11 과 Vulkan 의 읽기는 큐를 기다린다).
            if ( _pFailedDevice == pDevice )
                return;
            int64      gpuNow{ 0 };
            const bool bClockRead = pTimestamps->readGPUClockNanos( gpuNow );
            // 뷰어가 큐 이름 옆에 GPU API 종류를 보여 준다.
            const RHIBackendInfo* pInfo = RHIBackendInfoTable::find( pDevice->getBackendType() );
            // 비동기 컴퓨트 큐를 재는 백엔드(DX12 · Vulkan)는 그 큐의 줄을 따로 연다 — 그래픽스 큐와 겹치는 구간은 한 트리에 담을 수 없다.
            StringBuilder<constant::buffer::kMax128> computeQueueName;
            computeQueueName.appendFormat( "%# async compute", pDevice->getBackendName() );
            const bool bOpened = bClockRead && pInfo != nullptr &&
                                 _exporter.openContext( *pBackend, pInfo->_profilerAPI, pDevice->getBackendName(),
                                                        pTimestamps->isComputeQueueTimestampComparable() ? computeQueueName.c_str() : nullptr, pDevice, gpuNow );
            if ( bOpened == false )
            {
                _pFailedDevice = pDevice;
                SW_LOG_WARNING_ID( "FrameRenderer.GPUTimelineExternalProfiler", "GPU timeline for the external profiler is unavailable on %# (GPU clock read %#)", pDevice->getBackendName(),
                                   bClockRead ? "ok" : "failed" );
                return;
            }
            SW_LOG_INFO_ID( "FrameRenderer.GPUTimelineExternalProfiler2", "GPU timeline for the external profiler opened on %#", pDevice->getBackendName() );
        }
        else if ( pTimestamps->isGPUClockReadCheap() && _exporter.advanceAndCheckResync() )
        {
            int64 gpuNow{ 0 };
            if ( pTimestamps->readGPUClockNanos( gpuNow ) )
                _exporter.resyncClock( *pBackend, gpuNow );
        }

        static const ProfileZoneSite* const s_pFrameSite   = ProfilerBackend::registerZoneSite( "GPU Frame", "GPU frame", "Engine/Renderer", 0u );
        static const ProfileZoneSite* const s_pComputeSite = ProfilerBackend::registerZoneSite( "Compute prepass", "GPU frame", "Engine/Renderer", 1u );
        if ( s_pFrameSite == nullptr || s_pComputeSite == nullptr )
            return;

        _listPassSite.clear();
        for ( const PassScope& scope : _listPassScope )
        {
            _listPassSite.push_back( scope._pZoneSite );
        }
        _listFramePassSite.clear();
        for ( const PassScope& scope : _listFramePassScope )
        {
            _listFramePassSite.push_back( scope._pZoneSite );
        }
        std::ignore = _exporter.exportFrame( *pBackend, frame, *s_pFrameSite, *s_pComputeSite, _listPassSite, _listFramePassSite );
#endif
    }

    void GPUPassTimeline::clearDevice()
    {
        _exporter.removeContext();
        _pFailedDevice = nullptr;
    }
} // namespace sw
