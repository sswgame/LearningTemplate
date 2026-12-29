#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/View/PassVisibilityReadback.h"

#include "Core/Base/EnumUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHIDrawIndexedIndirectCommand.h"

#include <cstddef>

namespace sw
{
    namespace
    {
        struct PassVisibilityReadbackInternal
        {
            static constexpr uint32 kArgsSize = static_cast<uint32>( sizeof( RHIDrawIndexedIndirectCommand ) );

            static constexpr uint8 typeBit( RenderPassVisibility type ) { return EnumUtil::bit<uint8>( type ); }

            static uint8 batchBits( const GPUScene::ScreenEffectBatch& batch )
            {
                return static_cast<uint8>( ( batch._bRefraction != SW_FALSE ? typeBit( RenderPassVisibility::Refraction ) : 0u ) |
                                           ( batch._bDistortion != SW_FALSE ? typeBit( RenderPassVisibility::Distortion ) : 0u ) );
            }

            /** @brief 되읽은 바이트에서 @p index 번째 간접 인자를 꺼낸다. 범위는 부르는 쪽이 본다. */
            static RHIDrawIndexedIndirectCommand readArguments( const vector<uint8>& bytes, uint32 index )
            {
                RHIDrawIndexedIndirectCommand command{};
                Memory::copy( &command, bytes.data() + static_cast<size_t>( index ) * kArgsSize, kArgsSize );
                return command;
            }
        };
    } // namespace

    void PassVisibilityReadback::poll()
    {
        // 나눈 수는 읽는 쪽(렌더 디버거 · 감시 값)이 요청한 뒤 잠시만 센다 — 컬링의 원자 연산 비용을 평소에 내지 않는다.
        if ( _bCullReasonsRequested.exchange( 0 ) != 0 )
        {
            _cullReasonFramesLeft = kCullReasonHoldFrames;
        }
        else if ( _cullReasonFramesLeft > 0 )
        {
            --_cullReasonFramesLeft;
            if ( _cullReasonFramesLeft == 0 )
                publishViewStats( {} ); // 더 세지 않는다 — 옛 수를 지금 값처럼 두지 않는다
        }
        vector<uint8>&            bytes  = _listScratchReadbackByte;
        uint64                    serial = 0;
        const ReadbackMeta* const pMeta  = _readback.takeLatest( bytes, serial );
        if ( pMeta != nullptr )
            applyReadback( bytes, *pMeta );
        // 마지막으로 되읽은 주 시점의 수를 프레임마다 낸다 — 도착한 프레임에만 더하면 되읽기가 건너뛴 프레임만큼 프레임 평균이 준다.
        // 프리패스 · 포워드가 이 수를 한 번씩 그린다. 그림자 시점은 들지 않는다(`copyViewCullStats`).
        if ( _bHasResult != SW_FALSE && FrameProfilerSubsystem::isEngineEnabled() )
        {
            const RenderCullStats stats = getCullStats();
            SW_PROFILE_COUNT( "RT.Cull.candidateInstances", stats._candidateInstances );
            SW_PROFILE_COUNT( "RT.Cull.visibleInstances", stats._visibleInstances );
            SW_PROFILE_COUNT( "RT.Cull.visibleTriangles", stats._visibleTriangles );
        }
    }

    void PassVisibilityReadback::applyReadback( const vector<uint8>& bytes, const ReadbackMeta& meta )
    {
        using Internal = PassVisibilityReadbackInternal;
        if ( bytes.size() < static_cast<size_t>( meta._batchCount ) * Internal::kArgsSize )
            return; // 고리를 다시 만든 사이의 늦은 값이다
        uint32 visibleInstances = 0;
        uint64 visibleTriangles = 0;
        for ( uint32 batchIndex = 0; batchIndex < meta._batchCount; ++batchIndex )
        {
            // 인덱스 수는 CPU 가 채운 배치의 값이 그대로 남는다(컬링은 인스턴스 수만 쓴다 — `GPUScene` 의 인자 채우기).
            const RHIDrawIndexedIndirectCommand command = Internal::readArguments( bytes, batchIndex );
            visibleInstances += command._instanceCount;
            visibleTriangles += static_cast<uint64>( command._indexCountPerInstance / 3u ) * command._instanceCount;
        }
        uint8 drawnMask = 0;
        for ( const GPUScene::ScreenEffectBatch& batch : meta._listBatch )
        {
            // 화면 효과 배치 번호는 같은 요청에서 센 배치 목록의 번호다(`requestReadback` 이 함께 적는다).
            SW_ASSERT( batch._batchIndex < meta._batchCount );
            if ( Internal::readArguments( bytes, batch._batchIndex )._instanceCount != 0 )
                drawnMask = static_cast<uint8>( drawnMask | Internal::batchBits( batch ) );
        }
        for ( uint32 typeIndex = 1; typeIndex < kTypeCount; ++typeIndex )
        {
            if ( ( drawnMask & Internal::typeBit( static_cast<RenderPassVisibility>( typeIndex ) ) ) != 0 )
                _arrLastSeenFrame[typeIndex] = MathUtil::max( _arrLastSeenFrame[typeIndex], meta._frameNumber );
        }
        // 그 프레임에 뺀 종류를 GPU 가 그렸으면 장면 사본 · 왜곡 누적 없이 그린 것이다.
        if ( ( drawnMask & meta._hiddenMask ) != 0 )
            _hiddenDrawnFrames.add();
        _bHasResult = SW_TRUE;
        RenderCullStats stats{};
        stats._visibleTriangles   = visibleTriangles;
        stats._visibleInstances   = visibleInstances;
        stats._candidateInstances = meta._candidateInstances;
        stats._batchCount         = meta._batchCount;
        stats._bValid             = SW_TRUE;
        // 컬링이 시점마다 센 빠진 수(gpu_cull.hlsl `countCulled` — `_indexCountPerInstance` 절두체 밖, `_instanceCount` 가림, meshlet_cull.hlsl — `_startIndexLocation` meshlet)
        vector<RenderViewCullStats> listViewStats;
        for ( const CullViewSlot& view : meta._listView )
        {
            const uint32 argsBase = view._cullSlot * meta._argsPerSlot;
            if ( bytes.size() < ( static_cast<size_t>( argsBase ) + meta._argsPerSlot ) * Internal::kArgsSize )
                continue;
            const RHIDrawIndexedIndirectCommand command = Internal::readArguments( bytes, argsBase + meta._statsArgumentIndex );
            RenderViewCullStats                 viewStats{};
            viewStats._type          = view._type;
            viewStats._index         = view._index;
            viewStats._frustumCulled = command._indexCountPerInstance;
            viewStats._occluded      = command._instanceCount;
            for ( uint32 batchIndex = 0; batchIndex < meta._batchCount; ++batchIndex )
            {
                viewStats._visibleInstances += Internal::readArguments( bytes, argsBase + batchIndex )._instanceCount;
            }
            listViewStats.push_back( viewStats );
            if ( view._cullSlot != kMainCullSlot )
                continue;
            stats._frustumCulled     = command._indexCountPerInstance;
            stats._occluded          = command._instanceCount;
            stats._meshletCulled     = command._startIndexLocation;
            stats._bCullReasonsValid = SW_TRUE;
        }
        publishStats( stats );
        if ( listViewStats.empty() == false && isCountingCullReasons() )
            publishViewStats( std::move( listViewStats ) );
    }

    void PassVisibilityReadback::publishViewStats( vector<RenderViewCullStats> listView )
    {
        scoped_lock<mutex> lock( _viewStatsMutex );
        _listViewStats = std::move( listView );
    }

    void PassVisibilityReadback::copyViewCullStats( vector<RenderViewCullStats>& outListView ) const
    {
        scoped_lock<mutex> lock( _viewStatsMutex );
        outListView = _listViewStats;
    }

    void PassVisibilityReadback::publishStats( const RenderCullStats& stats )
    {
        // 만든 스레드와 쓰는 스레드(렌더 스레드)가 달라 여러 쓰기 칸으로 둔다. 마지막 통계가 남아야 해서 겹치면 기다려 쓴다.
        _stats.writeRetrying( stats );
    }

    void PassVisibilityReadback::requestReadback( IRHIDevice& device, IRHICommandList& cmd, const GPUScene& gpuScene, bool bGPUCullingActive, uint64 frameNumber,
                                                  vector<CullViewSlot> listView )
    {
        using Internal                           = PassVisibilityReadbackInternal;
        const RHIBufferHandle       args         = gpuScene.getCullArgs()._buffer;
        const vector<GPUMeshBatch>& listBatch    = gpuScene.getAllBatches();
        const uint32                batchCount   = static_cast<uint32>( listBatch.size() );
        const bool                  bNoArguments = args == nullptr || batchCount == 0;
        if ( bGPUCullingActive == false || bNoArguments )
        {
            // 컬링이 없으면 인자는 전체 수다 — 판정을 멈춘다(모르면 빼지 않는다).
            if ( _readback.isInitialized() )
                release();
            return;
        }
        // 앞 구간 [0, 배치 수) 가 컬링이 쓴 배치마다의 인자다(압축 구간은 그 뒤 — gpu_cull.hlsl). 나눈 수를 세는 동안은 모든 슬롯의 구간을 통계 원소까지 읽는다.
        // 읽는 원소 수가 바뀌면 고리를 다시 만든다.
        const GPUCullLayout& layout       = gpuScene.getCullLayout();
        const uint32         elementCount = listView.empty() ? batchCount : layout.getArgsCount();
        if ( _readback.isInitialized() && _readback.getElementCount() != elementCount )
            _readback.shutdown();
        if ( _readback.isInitialized() == false && _readback.initialize( &device, Internal::kArgsSize, elementCount ) == false )
            return; // 이유는 initialize 가 남겼다 — 판정 없이 둔다
        ReadbackMeta meta{};
        meta._listBatch   = gpuScene.getScreenEffectBatches();
        meta._frameNumber = frameNumber;
        meta._batchCount  = batchCount;
        uint32 candidates = 0;
        for ( const GPUMeshBatch& batch : listBatch )
        {
            candidates += batch._instanceCount;
        }
        meta._candidateInstances = candidates;
        meta._hiddenMask         = _hiddenMaskFrame == frameNumber ? _hiddenMask : 0u;
        meta._listView           = std::move( listView );
        meta._argsPerSlot        = layout._argsPerSlot;
        meta._statsArgumentIndex = gpuScene.getCullStatsArgumentIndex();
        // false 면 읽기 버퍼가 모두 쓰이는 중이다. 이 프레임은 건너뛰고 판정은 앞 값으로 둔다(기다리지 않는다).
        std::ignore = _readback.request( cmd, args, RHIBufferState::IndirectArgument, std::move( meta ) );
    }

    void PassVisibilityReadback::release()
    {
        _readback.shutdown();
        _bHasResult = SW_FALSE;
        _hiddenMask = 0;
        publishStats( RenderCullStats{} );
        publishViewStats( {} );
    }

    uint8 PassVisibilityReadback::updateHiddenMask( const GPUScene& gpuScene, const Frustum& frustum, uint64 frameNumber, uint32 holdFrames )
    {
        using Internal   = PassVisibilityReadbackInternal;
        uint8 hiddenMask = 0;
        if ( _bHasResult != SW_FALSE )
        {
            for ( uint32 typeIndex = 1; typeIndex < kTypeCount; ++typeIndex )
            {
                if ( frameNumber > _arrLastSeenFrame[typeIndex] + holdFrames )
                    hiddenMask = static_cast<uint8>( hiddenMask | Internal::typeBit( static_cast<RenderPassVisibility>( typeIndex ) ) );
            }
        }
        // 되읽기가 숨었다고 한 종류라도 이번 프레임 절두체에 걸치는 배치가 있으면 켠다(되읽기는 다시 들어온 첫 프레임을 모른다). 씬에 없는 종류는 비트가 남지 않는다.
        uint8 presentMask = 0;
        uint8 frustumMask = 0;
        for ( const GPUScene::ScreenEffectBatch& batch : gpuScene.getScreenEffectBatches() )
        {
            const uint8 bits = Internal::batchBits( batch );
            presentMask      = static_cast<uint8>( presentMask | bits );
            if ( ( hiddenMask & bits & ~frustumMask ) != 0 && gpuScene.mayDrawInFrustum( batch._batchIndex, frustum ) )
                frustumMask = static_cast<uint8>( frustumMask | bits );
        }
        if ( ( hiddenMask & presentMask & frustumMask ) != 0 )
            _frustumOverrideFrames.add();
        _hiddenMask      = static_cast<uint8>( hiddenMask & presentMask & ~frustumMask );
        _hiddenMaskFrame = frameNumber;
        return _hiddenMask;
    }

    RenderCullStats PassVisibilityReadback::getCullStats() const
    {
        // 칸마다 따로 읽으면 다른 프레임의 보인 수 · 후보 수 · 나눈 수가 섞인다. 한 번에 쓴 한 벌만 받고, 쓰기와 겹치면 끝나기를 기다린다(첫 값은 빈 통계다).
        RenderCullStats stats{};
        _stats.readWaiting( stats );
        return stats;
    }
} // namespace sw
