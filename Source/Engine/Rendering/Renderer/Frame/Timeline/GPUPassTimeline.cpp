#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/Timeline/GPUPassTimeline.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Diagnostics/Profiling/ProfileStatGroup.h"
#include "Engine/Diagnostics/Profiling/ProfilerBackend.h"
#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHITimestampFrame.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Renderer/Frame/Timeline/GPUFrameTimer.h"
#include "Engine/Rendering/Renderer/Frame/Timeline/GPUTimestampSlotLayout.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderGraphPassDesc.h"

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

    void GPUPassTimeline::linkProfiler( FrameProfilerSubsystem* pProfiler )
    {
        if ( pProfiler == _pProfiler )
            return;
        // 슬롯 번호는 그 프로파일러의 것이다. 다른 프로파일러에 옛 번호로 더하면 엉뚱한 구간에 쌓인다.
        _pProfiler        = pProfiler;
        _computeScopeSlot = FrameProfilerSubsystem::kInvalidSlot;
        _frameScopeSlot   = FrameProfilerSubsystem::kInvalidSlot;
        for ( vector<ScopedPass>* pList : { &_listPassScope, &_listFramePassScope } )
        {
            for ( ScopedPass& scope : *pList )
            {
                scope._profilerSlot = FrameProfilerSubsystem::kInvalidSlot;
                scope._overlapSlot  = FrameProfilerSubsystem::kInvalidSlot;
            }
        }
    }

    string GPUPassTimeline::makePassScopeName( string_view passName )
    {
        // 앞머리는 보고 표에서 같은 이름의 CPU 구간과 눈으로 가르는 라벨이다. 무엇의 구간인지는 그룹(`ProfileStatGroup::kGPUPass`)이 든다.
        string scopeName{ "GPU." };
        scopeName += string{ passName };
        return scopeName;
    }

    bool GPUPassTimeline::isRecording() const
    {
        return _pProfiler != nullptr && _pProfiler->isEnabled();
    }

    uint32 GPUPassTimeline::getOrCreateSlot( vector<ScopedPass>& list, size_t index, const hashed_string& passName, [[maybe_unused]] const utf8* pCategory,
                                             [[maybe_unused]] uint32 line )
    {
        if ( index >= list.size() )
            list.resize( index + 1 );
        ScopedPass& scope = list[index];
        if ( scope._profilerSlot != FrameProfilerSubsystem::kInvalidSlot && scope._passName == passName )
            return scope._profilerSlot;

        scope._passName     = passName;
        scope._overlapSlot  = FrameProfilerSubsystem::kInvalidSlot;
        scope._profilerSlot = _pProfiler->registerScope( makePassScopeName( passName.view() ).c_str(), &ProfileStatGroup::kGPUPass );
#if SW_PROFILER_BACKEND_COMPILED
        // Tracy GPU 타임라인에는 패스 이름 그대로 보인다(GPU 줄이라 구분 라벨이 필요 없다).
        scope._pZoneSite = ProfilerBackend::registerZoneSite( passName.c_str(), pCategory, "Engine/Rendering/Renderer", line );
#endif
        return scope._profilerSlot;
    }

    void GPUPassTimeline::reportAndExport( [[maybe_unused]] IRHIDevice* pDevice, [[maybe_unused]] const RHITimestampFrame& frame,
                                           [[maybe_unused]] const vector<RenderGraphPassDesc>& listPass, [[maybe_unused]] const vector<RenderGraphPassDesc>& listFramePass )
    {
#if SW_PROFILE_COMPILED
        // 계측 스위치는 `GPUFrameTimer::readBack` 이 맞춘다. 자동 배율만 켠 프레임(프로파일러 꺼짐)은 패스 슬롯이 없어 보고하지 않는다.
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
        // 프레임 합계 · 프레임 그래프 구간은 제출 조각 사이의 빈 구간을 뺀다(`GPUFrameTimer::measureBusyMicro`). 패스 구간은 한 조각 안이라 그대로다.
        auto reportBusy = [&]( uint32 profilerSlot, float32 beginMicro, float32 endMicro )
        {
            const float32 micro = GPUFrameTimer::measureBusyMicro( listGPUTimestampMicro, beginMicro, endMicro );
            profiler.addSample( profilerSlot, static_cast<uint64>( micro * constant::time::kNanosecondsPerMicrosecond ) );
        };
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

        // 그래픽스 큐 패스 칸(뷰 패스 · 컴퓨트 큐가 아닌 프레임 패스)과 [begin, end] 가 겹친 시간. 타임스탬프가 앞 일이 끝난 뒤에 적혀(BOTTOM_OF_PIPE) 같은 큐의 구간은
        // 서로 겹치지 않는다. 칸 없는 그래픽스 일(업로드 · 추가 뷰)은 세지 않는다.
        auto computeGraphicsOverlap = [&]( float32 beginMicro, float32 endMicro ) -> float32
        {
            float32 overlapMicro = 0.0f;
            auto    addSlotPair  = [&]( uint32 slot )
            {
                const bool bNoPair = slot == constant::InvalidIndex::kUint32 || slot + 1u >= listGPUTimestampMicro.size() || frame._computeQueueMask.test( slot );
                if ( bNoPair )
                    return;
                const float32 otherBegin = listGPUTimestampMicro[slot];
                const float32 otherEnd   = listGPUTimestampMicro[slot + 1u];
                if ( otherBegin >= 0.0f && otherEnd >= 0.0f )
                    overlapMicro += MathUtil::max( 0.0f, MathUtil::min( endMicro, otherEnd ) - MathUtil::max( beginMicro, otherBegin ) );
            };
            for ( size_t passIndex = 0; passIndex < listPass.size(); ++passIndex )
            {
                addSlotPair( GPUTimestampSlotLayout::findPassSlot( passIndex ) );
            }
            for ( size_t framePassIndex = 0; framePassIndex < listFramePass.size(); ++framePassIndex )
            {
                addSlotPair( GPUTimestampSlotLayout::findFramePassSlot( framePassIndex ) );
            }
            return overlapMicro;
        };

        float32 lastEndMicro{ -1.0f };
        for ( size_t passIndex = 0; passIndex < listPass.size(); ++passIndex )
        {
            const uint32 beginSlot = GPUTimestampSlotLayout::findPassSlot( passIndex );
            if ( beginSlot == constant::InvalidIndex::kUint32 )
                break;
            // 줄 번호는 패스 번호다.
            const uint32  slot     = getOrCreateSlot( _listPassScope, passIndex, listPass[passIndex]._name, "GPU pass", static_cast<uint32>( passIndex ) );
            const float32 endMicro = reportSpan( slot, beginSlot, beginSlot + 1u );
            lastEndMicro           = MathUtil::max( lastEndMicro, endMicro );
        }
        // 프레임 패스(컬링 · 그리드 · 스킨 …)는 프레임 그래프 안이라 컴퓨트 구간의 안쪽 조각이다. 마지막 패스 끝(프레임 합계)에는 넣지 않는다.
        for ( size_t framePassIndex = 0; framePassIndex < listFramePass.size(); ++framePassIndex )
        {
            const uint32 beginSlot = GPUTimestampSlotLayout::findFramePassSlot( framePassIndex );
            if ( beginSlot == constant::InvalidIndex::kUint32 )
                break;
            // Tracy 에서는 프레임 그래프 구간의 자식으로 보인다(`GPUTimelineExporter::exportFrame`). 줄 번호는 뷰 패스 칸 뒤의 프레임 패스 번호다.
            const uint32  slot     = getOrCreateSlot( _listFramePassScope, framePassIndex, listFramePass[framePassIndex]._name, "GPU frame pass",
                                                      GPUTimestampSlotLayout::kTimedPassCapacity + static_cast<uint32>( framePassIndex ) );
            const float32 endMicro = reportSpan( slot, beginSlot, beginSlot + 1u );
            // 비동기 컴퓨트 큐의 패스 시간은 그래픽스 큐와 GPU 를 나눠 쓴 벽시계 시간이라 비용과 다르다 — 겹친 시간을 따로 낸다(그 패스 시간에서 빼지 않는다).
            if ( endMicro < 0.0f || frame._computeQueueMask.test( beginSlot ) == false )
                continue;
            ScopedPass& scope = _listFramePassScope[framePassIndex];
            if ( scope._overlapSlot == FrameProfilerSubsystem::kInvalidSlot )
            {
                string overlapName{ listFramePass[framePassIndex]._name.view() };
                overlapName += " (graphics overlap)";
                scope._overlapSlot = profiler.registerScope( makePassScopeName( overlapName ).c_str(), &ProfileStatGroup::kGPUPass );
            }
            const float32 overlapMicro = computeGraphicsOverlap( listGPUTimestampMicro[beginSlot], endMicro );
            profiler.addSample( scope._overlapSlot, static_cast<uint64>( overlapMicro * constant::time::kNanosecondsPerMicrosecond ) );
        }

        // 패스 밖의 GPU 시간. 프레임 합계는 프레임의 첫 명령부터 마지막 패스 끝까지다. 패스 합과의
        // 차이가 프레임 그래프, 업로드, 배리어다. 이것이 없으면 "패스는 270µs 인데 펜스는 왜 400µs 를
        // 기다리나" 에 답할 수 없다(프레임 사이 유휴는 여기 잡히지 않는다. 그건 CPU 쪽 RT.Frame 과의 차이다).
        if ( _computeScopeSlot == FrameProfilerSubsystem::kInvalidSlot )
            _computeScopeSlot = profiler.registerScope( "GPU.Compute", &ProfileStatGroup::kGPUCompute );
        if ( _frameScopeSlot == FrameProfilerSubsystem::kInvalidSlot )
            _frameScopeSlot = profiler.registerScope( ProfileKey::kGPUFrame.c_str(), &ProfileStatGroup::kGPUFrame );
        if ( GPUTimestampSlotLayout::kFrameBegin >= listGPUTimestampMicro.size() )
            return;
        const float32 computeBegin = listGPUTimestampMicro[GPUTimestampSlotLayout::kComputeBegin];
        const float32 computeEnd   = listGPUTimestampMicro[GPUTimestampSlotLayout::kComputeEnd];
        if ( computeBegin >= 0.0f && computeEnd >= computeBegin )
            reportBusy( _computeScopeSlot, computeBegin, computeEnd );
        const float32 frameBegin = listGPUTimestampMicro[GPUTimestampSlotLayout::kFrameBegin];
        if ( frameBegin >= 0.0f && lastEndMicro >= frameBegin )
            reportBusy( _frameScopeSlot, frameBegin, lastEndMicro );
    }

    void GPUPassTimeline::exportToExternalTimeline( [[maybe_unused]] IRHIDevice* pDevice, [[maybe_unused]] const RHITimestampFrame& frame )
    {
#if SW_PROFILER_BACKEND_COMPILED
        IProfilerBackend* pBackend = ProfilerBackend::getActiveBackend();
        if ( pBackend == nullptr || pDevice == nullptr )
            return;

        if ( _exporter.isContextOpenFor( pDevice, pBackend ) == false )
        {
            // GPU 시계를 읽지 못하는 디바이스는 다시 묻지 않는다(DX11 과 Vulkan 의 읽기는 큐를 기다린다).
            if ( _pFailedDevice == pDevice )
                return;
            int64      gpuNow{ 0 };
            const bool bClockRead = pDevice->readGPUClockNanos( gpuNow );
            // 뷰어가 큐 이름 옆에 GPU API 종류를 보여 준다.
            // 비동기 컴퓨트 큐를 재는 백엔드(DX12 · Vulkan)는 그 큐의 줄을 따로 연다 — 그래픽스 큐와 겹치는 구간은 한 트리에 담을 수 없다.
            StringBuilder<constant::buffer::kMax128> computeQueueName;
            computeQueueName.appendFormat( "%# async compute", pDevice->getBackendName() );
            const bool bOpened = bClockRead &&
                                 _exporter.openContext( *pBackend, pDevice->getBackendType(), pDevice->getBackendName(),
                                                        pDevice->isComputeQueueTimestampComparable() ? computeQueueName.c_str() : nullptr, pDevice, gpuNow );
            if ( bOpened == false )
            {
                _pFailedDevice = pDevice;
                SW_LOG_WARNING_ID( "FrameRenderer.GPUTimelineExternalProfiler", "GPU timeline for the external profiler is unavailable on %# (GPU clock read %#)", pDevice->getBackendName(),
                                   bClockRead ? "ok" : "failed" );
                return;
            }
            SW_LOG_INFO_ID( "FrameRenderer.GPUTimelineExternalProfiler2", "GPU timeline for the external profiler opened on %#", pDevice->getBackendName() );
        }
        else if ( pDevice->isGPUClockReadCheap() && _exporter.advanceAndCheckResync() )
        {
            int64 gpuNow{ 0 };
            if ( pDevice->readGPUClockNanos( gpuNow ) )
                _exporter.resyncClock( *pBackend, gpuNow );
        }

        static const ProfileZoneSite* const s_pFrameSite   = ProfilerBackend::registerZoneSite( "GPU Frame", "GPU frame", "Engine/Rendering/Renderer", 0u );
        static const ProfileZoneSite* const s_pComputeSite = ProfilerBackend::registerZoneSite( "Compute prepass", "GPU frame", "Engine/Rendering/Renderer", 1u );
        if ( s_pFrameSite == nullptr || s_pComputeSite == nullptr )
            return;

        auto collectSites = []( const vector<ScopedPass>& listScope, vector<const ProfileZoneSite*>& listSite )
        {
            listSite.clear();
            for ( const ScopedPass& scope : listScope )
            {
                listSite.push_back( scope._pZoneSite );
            }
        };
        collectSites( _listPassScope, _listPassSite );
        collectSites( _listFramePassScope, _listFramePassSite );
        std::ignore = _exporter.exportFrame( *pBackend, frame, *s_pFrameSite, *s_pComputeSite, _listPassSite, _listFramePassSite );
#endif
    }

    void GPUPassTimeline::clearDevice()
    {
        _exporter.removeContext();
        _pFailedDevice = nullptr;
    }
} // namespace sw
