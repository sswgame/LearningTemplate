#include "pch.h"

#include "Engine/Renderer/Frame/View/PassVisibilityReadback.h"

#include "Core/Base/EnumUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Graphics/RHI/IRHICommandList.h"
#include "Engine/Graphics/RHI/RHIDrawIndexedIndirectCommand.h"

#include <cstddef>

namespace sw
{
    namespace
    {
        struct PassVisibilityReadbackInternal
        {
            static constexpr uint32 kArgsSize = static_cast<uint32>( sizeof( RHIDrawIndexedIndirectCommand ) );

            static constexpr uint8 kindBit( RenderPassVisibility kind ) { return EnumUtil::bit<uint8>( kind ); }

            static uint8 batchBits( const GPUScene::ScreenEffectBatch& batch )
            {
                return static_cast<uint8>( ( batch._bRefraction != SW_FALSE ? kindBit( RenderPassVisibility::Refraction ) : 0u ) |
                                           ( batch._bDistortion != SW_FALSE ? kindBit( RenderPassVisibility::Distortion ) : 0u ) );
            }
        };
    } // namespace

    void PassVisibilityReadback::poll()
    {
        // 나눈 수는 읽는 쪽(렌더 디버거 · 감시 값)이 요청한 뒤 잠시만 센다 — 컬링의 원자 연산 비용을 평소에 내지 않는다.
        if ( _bCullReasonsRequested.exchange( 0 ) != 0 )
            _cullReasonFramesLeft = kCullReasonHoldFrames;
        else if ( _cullReasonFramesLeft > 0 )
            --_cullReasonFramesLeft;
        vector<uint8> bytes;
        uint64        serial = 0;
        if ( _readback.takeLatest( bytes, serial ) )
            applyReadback( bytes, serial );
    }

    void PassVisibilityReadback::applyReadback( const vector<uint8>& bytes, uint64 serial )
    {
        using Internal            = PassVisibilityReadbackInternal;
        const ReadbackMeta* pMeta = findMeta( serial );
        if ( pMeta == nullptr || bytes.size() < static_cast<size_t>( pMeta->_batchCount ) * Internal::kArgsSize )
            return; // 고리를 다시 만든 사이의 늦은 값이다
        const ReadbackMeta& meta             = *pMeta;
        uint32              visibleInstances = 0;
        for ( uint32 batchIndex = 0; batchIndex < meta._batchCount; ++batchIndex )
        {
            RHIDrawIndexedIndirectCommand command{};
            Memory::copy( &command, bytes.data() + static_cast<size_t>( batchIndex ) * Internal::kArgsSize, Internal::kArgsSize );
            visibleInstances += command._instanceCount;
        }
        uint8 drawnMask = 0;
        for ( const GPUScene::ScreenEffectBatch& batch : meta._listBatch )
        {
            // 화면 효과 배치 번호는 같은 요청에서 센 배치 목록의 번호다(`requestReadback` 이 함께 적는다).
            SW_ASSERT( batch._batchIndex < meta._batchCount );
            RHIDrawIndexedIndirectCommand command{};
            Memory::copy( &command, bytes.data() + static_cast<size_t>( batch._batchIndex ) * Internal::kArgsSize, Internal::kArgsSize );
            if ( command._instanceCount != 0 )
                drawnMask = static_cast<uint8>( drawnMask | Internal::batchBits( batch ) );
        }
        for ( uint32 kindIndex = 1; kindIndex < kKindCount; ++kindIndex )
        {
            if ( ( drawnMask & Internal::kindBit( static_cast<RenderPassVisibility>( kindIndex ) ) ) != 0 )
                _arrLastSeenFrame[kindIndex] = MathUtil::max( _arrLastSeenFrame[kindIndex], meta._frameNumber );
        }
        // 그 프레임에 뺀 종류를 GPU 가 그렸으면 장면 사본 · 왜곡 누적 없이 그린 것이다.
        if ( ( drawnMask & meta._hiddenMask ) != 0 )
            _hiddenDrawnFrames.add();
        _bHasResult = SW_TRUE;
        CullStats stats{};
        stats._visibleInstances   = visibleInstances;
        stats._candidateInstances = meta._candidateInstances;
        stats._batchCount         = meta._batchCount;
        stats._bValid             = SW_TRUE;
        // 컬링이 센 빠진 수(gpu_cull.hlsl `countCulled` — `_indexCountPerInstance` 절두체 밖, `_instanceCount` 가림)
        const bool bCullReasons = meta._bCullReasons != SW_FALSE && bytes.size() >= ( static_cast<size_t>( meta._statsArgumentIndex ) + 1 ) * Internal::kArgsSize;
        if ( bCullReasons )
        {
            RHIDrawIndexedIndirectCommand command{};
            Memory::copy( &command, bytes.data() + static_cast<size_t>( meta._statsArgumentIndex ) * Internal::kArgsSize, Internal::kArgsSize );
            stats._frustumCulled     = command._indexCountPerInstance;
            stats._occluded          = command._instanceCount;
            stats._bCullReasonsValid = SW_TRUE;
        }
        publishStats( stats );
    }

    const PassVisibilityReadback::ReadbackMeta* PassVisibilityReadback::findMeta( uint64 serial ) const
    {
        // 칸 수보다 늦게 도착한 값의 칸은 뒤 요청이 덮었다. 다른 요청의 배치 목록 · 프레임으로 읽지 않는다.
        const ReadbackMeta& meta = _arrMeta[serial % kReadbackMetaCount];
        return meta._serial == serial ? &meta : nullptr;
    }

    PassVisibilityReadback::PassVisibilityReadback()
    {
        publishStats( CullStats{} ); // 되읽기 전에 읽어도 빈 통계가 온다
    }

    void PassVisibilityReadback::publishStats( const CullStats& stats )
    {
        // 만든 스레드와 쓰는 스레드(렌더 스레드)가 달라 여러 쓰기 칸으로 둔다. 마지막 통계가 남아야 해서 겹치면 기다려 쓴다.
        _stats.writeRetrying( stats );
    }

    void PassVisibilityReadback::requestReadback( IRHIDevice& device, IRHICommandList& cmd, const GPUScene& gpuScene, bool bGPUCullingActive, uint64 frameNumber )
    {
        using Internal                           = PassVisibilityReadbackInternal;
        const RHIBufferHandle       args         = gpuScene.getIndirectArgsBuffer();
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
        // 앞 구간 [0, 배치 수) 가 컬링이 쓴 배치마다의 인자다(압축 구간은 그 뒤 — gpu_cull.hlsl). 나눈 수를 세는 동안은 끝의 통계 원소까지 읽는다.
        // 읽는 원소 수가 바뀌면 고리를 다시 만든다.
        const bool   bCullReasons       = isCountingCullReasons();
        const uint32 statsArgumentIndex = gpuScene.getCullStatsArgumentIndex();
        const uint32 elementCount       = bCullReasons ? statsArgumentIndex + 1u : batchCount;
        if ( _readback.isInitialized() && _readback.getElementCount() != elementCount )
            _readback.shutdown();
        if ( _readback.isInitialized() == false && _readback.initialize( &device, Internal::kArgsSize, elementCount ) == false )
            return; // 이유는 initialize 가 남겼다 — 판정 없이 둔다
        const uint64  next = _readbackSerial + 1;
        ReadbackMeta& meta = _arrMeta[next % kReadbackMetaCount];
        meta._serial       = next;
        meta._listBatch    = gpuScene.getScreenEffectBatches();
        meta._frameNumber  = frameNumber;
        meta._batchCount   = batchCount;
        uint32 candidates  = 0;
        for ( const GPUMeshBatch& batch : listBatch )
        {
            candidates += batch._instanceCount;
        }
        meta._candidateInstances = candidates;
        meta._hiddenMask         = _hiddenMaskFrame == frameNumber ? _hiddenMask : 0u;
        meta._bCullReasons       = bCullReasons ? SW_TRUE : SW_FALSE;
        meta._statsArgumentIndex = statsArgumentIndex;
        if ( _readback.request( cmd, args, RHIBufferState::IndirectArgument, next ) )
            _readbackSerial = next;
    }

    void PassVisibilityReadback::release()
    {
        _readback.shutdown();
        _bHasResult = SW_FALSE;
        _hiddenMask = 0;
        publishStats( CullStats{} );
    }

    uint8 PassVisibilityReadback::computeHiddenMask( const GPUScene& gpuScene, const Frustum& frustum, uint64 frameNumber, uint32 holdFrames )
    {
        using Internal   = PassVisibilityReadbackInternal;
        uint8 hiddenMask = 0;
        if ( _bHasResult != SW_FALSE )
        {
            for ( uint32 kindIndex = 1; kindIndex < kKindCount; ++kindIndex )
            {
                if ( frameNumber > _arrLastSeenFrame[kindIndex] + holdFrames )
                    hiddenMask = static_cast<uint8>( hiddenMask | Internal::kindBit( static_cast<RenderPassVisibility>( kindIndex ) ) );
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

    PassVisibilityReadback::CullStats PassVisibilityReadback::getCullStats() const
    {
        // 칸마다 따로 읽으면 다른 프레임의 보인 수 · 후보 수 · 나눈 수가 섞인다. 한 번에 쓴 한 벌만 받고, 끝내 겹치면 빈 통계(`_bValid` 거짓)다.
        CullStats stats{};
        if ( _stats.readRetrying( stats ) == false )
            return CullStats{};
        return stats;
    }
} // namespace sw
