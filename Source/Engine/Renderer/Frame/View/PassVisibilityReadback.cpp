#include "pch.h"

#include "Engine/Renderer/Frame/View/PassVisibilityReadback.h"

#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Graphics/RHI/IRHICommandList.h"
#include "Engine/Graphics/RHI/RHIIndirectCommand.h"

#include <cstddef>

namespace sw
{
    namespace
    {
        struct PassVisibilityReadbackInternal
        {
            static constexpr uint32 kArgsSize = static_cast<uint32>( sizeof( RHIDrawIndexedIndirectCommand ) );

            static constexpr uint8 kindBit( RenderPassVisibility kind ) { return static_cast<uint8>( 1u << static_cast<uint32>( kind ) ); }
        };
    } // namespace

    void PassVisibilityReadback::poll()
    {
        using Internal = PassVisibilityReadbackInternal;
        vector<uint8> bytes;
        uint64        serial = 0;
        if ( _readback.takeLatest( bytes, serial ) == false )
            return;
        const ReadbackMeta& meta = _arrMeta[serial % kReadbackMetaCount];
        if ( bytes.size() < static_cast<size_t>( meta._batchCount ) * Internal::kArgsSize )
            return; // 고리를 다시 만든 사이의 늦은 값이다
        uint32 visibleInstances = 0;
        for ( uint32 batchIndex = 0; batchIndex < meta._batchCount; ++batchIndex )
        {
            RHIDrawIndexedIndirectCommand command{};
            Memory::copy( &command, bytes.data() + static_cast<size_t>( batchIndex ) * Internal::kArgsSize, Internal::kArgsSize );
            visibleInstances += command._instanceCount;
        }
        for ( const GPUScene::ScreenEffectBatch& batch : meta._listBatch )
        {
            RHIDrawIndexedIndirectCommand command{};
            Memory::copy( &command, bytes.data() + static_cast<size_t>( batch._batchIndex ) * Internal::kArgsSize, Internal::kArgsSize );
            if ( command._instanceCount == 0 )
                continue;
            if ( batch._bRefraction != SW_FALSE )
                _arrLastSeenFrame[static_cast<uint32>( RenderPassVisibility::Refraction )] = MathUtil::max( _arrLastSeenFrame[static_cast<uint32>( RenderPassVisibility::Refraction )], meta._frameNumber );
            if ( batch._bDistortion != SW_FALSE )
                _arrLastSeenFrame[static_cast<uint32>( RenderPassVisibility::Distortion )] = MathUtil::max( _arrLastSeenFrame[static_cast<uint32>( RenderPassVisibility::Distortion )], meta._frameNumber );
        }
        _bHasResult = SW_TRUE;
        _packedStats.store( static_cast<uint64>( visibleInstances ) | ( static_cast<uint64>( meta._candidateInstances ) << 32 ) );
        _statsBatchCount.store( meta._batchCount );
        _bStatsValid.store( 1 );
    }

    void PassVisibilityReadback::requestReadback( IRHIDevice& device, IRHICommandList& cmd, const GPUScene& gpuScene, bool bGPUCullingActive, uint64 frameNumber )
    {
        using Internal                         = PassVisibilityReadbackInternal;
        const RHIBufferHandle       args       = gpuScene.getIndirectArgsBuffer();
        const vector<GPUMeshBatch>& listBatch  = gpuScene.getAllBatches();
        const uint32                batchCount = static_cast<uint32>( listBatch.size() );
        if ( bGPUCullingActive == false || args == 0 || batchCount == 0 )
        {
            // 컬링이 없으면 인자는 전체 수다 — 판정을 멈춘다(모르면 빼지 않는다).
            if ( _readback.isInitialized() )
                release();
            return;
        }
        // 앞 구간 [0, 배치 수) 가 컬링이 쓴 배치마다의 인자다(압축 구간은 그 뒤 — gpu_cull.hlsl). 배치 수가 바뀌면 고리를 다시 만든다.
        if ( _readback.isInitialized() && _readback.getElementCount() != batchCount )
            _readback.shutdown();
        if ( _readback.isInitialized() == false && _readback.initialize( &device, Internal::kArgsSize, batchCount ) == false )
            return; // 이유는 initialize 가 남겼다 — 판정 없이 둔다
        const uint64  next = _readbackSerial + 1;
        ReadbackMeta& meta = _arrMeta[next % kReadbackMetaCount];
        meta._listBatch    = gpuScene.getScreenEffectBatches();
        meta._frameNumber  = frameNumber;
        meta._batchCount   = batchCount;
        uint32 candidates  = 0;
        for ( const GPUMeshBatch& batch : listBatch )
            candidates += batch._instanceCount;
        meta._candidateInstances = candidates;
        if ( _readback.request( cmd, args, RHIBufferState::IndirectArgument, next ) )
            _readbackSerial = next;
    }

    void PassVisibilityReadback::release()
    {
        _readback.shutdown();
        _bHasResult  = SW_FALSE;
        _presentMask = 0;
        _bStatsValid.store( 0 );
    }

    void PassVisibilityReadback::markAllSeen( uint64 frameNumber )
    {
        for ( uint64& lastSeen : _arrLastSeenFrame )
            lastSeen = MathUtil::max( lastSeen, frameNumber );
    }

    uint8 PassVisibilityReadback::computeHiddenMask( uint8 presentMask, uint64 frameNumber, uint32 holdFrames )
    {
        using Internal = PassVisibilityReadbackInternal;
        // 처음 나타난 종류는 지금 보인 것으로 친다 — 되읽기가 그 배치를 셀 때까지 빼지 않는다.
        const uint8 arrivedMask = static_cast<uint8>( presentMask & ~_presentMask );
        _presentMask            = presentMask;
        uint8 hiddenMask        = 0;
        for ( uint32 kindIndex = 1; kindIndex < kKindCount; ++kindIndex )
        {
            const uint8 bit = Internal::kindBit( static_cast<RenderPassVisibility>( kindIndex ) );
            if ( ( arrivedMask & bit ) != 0 )
                _arrLastSeenFrame[kindIndex] = frameNumber;
            const bool bHidden = _bHasResult != SW_FALSE && ( presentMask & bit ) != 0 && frameNumber > _arrLastSeenFrame[kindIndex] + holdFrames;
            hiddenMask         = static_cast<uint8>( hiddenMask | ( bHidden ? bit : 0u ) );
        }
        return hiddenMask;
    }

    PassVisibilityReadback::CullStats PassVisibilityReadback::getCullStats() const
    {
        CullStats    stats{};
        const uint64 packed       = _packedStats.load();
        stats._visibleInstances   = static_cast<uint32>( packed & 0xFFFFFFFFull );
        stats._candidateInstances = static_cast<uint32>( packed >> 32 );
        stats._batchCount         = _statsBatchCount.load();
        stats._bValid             = _bStatsValid.load() != 0 ? SW_TRUE : SW_FALSE;
        return stats;
    }
} // namespace sw
