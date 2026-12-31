#include "pch.h"

#include "Engine/Rendering/Renderer/VFX/VFXGPUMeshReadback.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHIDrawIndexedIndirectCommand.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIBufferTransition.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneSnapshot.h"

#include "shared/effects/vfx_simulate.hlsli"

#include <cstddef>

namespace sw
{
    namespace
    {
        constexpr uint32 kVFXGPUMeshReadbackWordBytes = static_cast<uint32>( sizeof( uint32 ) );
        /** @brief 간접 인자 원소 안 인스턴스 수의 바이트 위치입니다. */
        constexpr uint32 kInstanceCountOffset = static_cast<uint32>( offsetof( RHIDrawIndexedIndirectCommand, _instanceCount ) );
    } // namespace

    VFXGPUMeshReadback::VFXGPUMeshReadback()
        : _probeBuffer{}
        , _readback{}
        , _listSource{}
        , _listPollBytes{}
        , _listBefore{}
        , _listAfter{}
        , _emitterCount{ 0 }
        , _bHasValue{ 0 }
        , _packedCounts{ 0 }
    {
    }

    VFXGPUMeshReadback::~VFXGPUMeshReadback() = default;

    void VFXGPUMeshReadback::requestReadback( IRHIDevice& device, IRHICommandList& cmd, const VFXGPUSimulation& simulation, const vector<GPUInstance>& listInstance,
                                              RHIBufferHandle mainIndirectArgs, bool bGPUCullingActive )
    {
        // 컬링이 돌지 않은 프레임의 인자는 CPU 가 채운 배치 전체 수다 — 그린 수가 아니라 되읽지 않는다(진단 gv_gpuCulling=0).
        if ( bGPUCullingActive == false || mainIndirectArgs == nullptr )
            return;
        simulation.collectMeshProbeSources( _listSource );
        if ( _listSource.empty() )
        {
            _readback.discardPending(); // 0 을 바로 냈으니 그 앞 요청의 사본은 받지 않는다
            publish( 0, 0, 0 );
            return;
        }
        constexpr uint32 kWordCount = kMaxEmitters * kWordsPerEmitter;
        if ( _probeBuffer.isValid() == false )
        {
            const array<uint32, kWordCount> arrZero{};
            if ( _probeBuffer.ensureCapacity( &device, kVFXGPUMeshReadbackWordBytes, kWordCount, kRHIStructuredReadUsage, true, false, arrZero.data() ) == false )
                return; // 이유는 ensureCapacity 가 남겼다
        }
        if ( _readback.isInitialized() == false && _readback.initialize( &device, kVFXGPUMeshReadbackWordBytes, kWordCount ) == false )
            return;

        ReadbackMeta meta{};
        _listBefore.clear();
        _listAfter.clear();
        _listBefore.push_back( RHIBufferTransition{ _probeBuffer._buffer, RHIBufferState::CopyDestination } );
        _listBefore.push_back( RHIBufferTransition{ mainIndirectArgs, RHIBufferState::CopySource } );
        _listAfter.push_back( RHIBufferTransition{ mainIndirectArgs, RHIBufferState::IndirectArgument } ); // 그리기가 읽던 상태로 되돌린다
        for ( const VFXGPUSimulation::MeshProbeSource& source : _listSource )
        {
            const bool bKnownSlot = source._instanceSlot < listInstance.size();
            if ( meta._emitterCount >= kMaxEmitters || bKnownSlot == false )
                continue;
            meta._arrBatch[meta._emitterCount] = listInstance[source._instanceSlot]._meshBatchIndex;
            ++meta._emitterCount;
            if ( VectorUtil::findBy<&RHIBufferTransition::_buffer>( _listBefore, source._argsBuffer ) != nullptr )
                continue; // 방출기들이 버퍼 하나를 나눠 쓴다 — 전이는 버퍼마다 한 번이다
            _listBefore.push_back( RHIBufferTransition{ source._argsBuffer, RHIBufferState::CopySource } );
            _listAfter.push_back( RHIBufferTransition{ source._argsBuffer, RHIBufferState::IndirectArgument } ); // 프레임 그래프 표의 등록 접근(프레임 시작이자 끝 — `VFXGPUSimulation::registerFrameResources`)
        }
        if ( meta._emitterCount == 0 )
            return;
        cmd.transitionBuffers( _listBefore.data(), static_cast<uint32>( _listBefore.size() ) );
        uint32 emitterIndex = 0;
        for ( const VFXGPUSimulation::MeshProbeSource& source : _listSource )
        {
            if ( emitterIndex >= meta._emitterCount || source._instanceSlot >= listInstance.size() )
                continue;
            const uint64 wordOffset = static_cast<uint64>( emitterIndex ) * kWordsPerEmitter * kVFXGPUMeshReadbackWordBytes;
            const uint64 batchArgs  = static_cast<uint64>( meta._arrBatch[emitterIndex] ) * sizeof( RHIDrawIndexedIndirectCommand );
            cmd.copyBufferRegion( _probeBuffer._buffer, wordOffset, source._argsBuffer, ( static_cast<uint64>( source._argsFirst ) + SW_VFX_ARGS_WORD_ALIVE ) * kVFXGPUMeshReadbackWordBytes, kVFXGPUMeshReadbackWordBytes );
            cmd.copyBufferRegion( _probeBuffer._buffer, wordOffset + kVFXGPUMeshReadbackWordBytes, mainIndirectArgs, batchArgs + kInstanceCountOffset, kVFXGPUMeshReadbackWordBytes );
            ++emitterIndex;
        }
        cmd.transitionBuffers( _listAfter.data(), static_cast<uint32>( _listAfter.size() ) );
        if ( _readback.request( cmd, _probeBuffer._buffer, RHIBufferState::CopyDestination, meta ) == false )
            return; // 읽기 버퍼가 모두 쓰이는 중이다. 이 프레임은 건너뛰고 앞 값을 둔다(기다리지 않는다).
    }

    void VFXGPUMeshReadback::poll()
    {
        uint64                    serial = 0;
        const ReadbackMeta* const pMeta  = _readback.takeLatest( _listPollBytes, serial );
        if ( pMeta == nullptr )
            return;
        const ReadbackMeta& meta     = *pMeta;
        const uint32        needWord = meta._emitterCount * kWordsPerEmitter;
        if ( _listPollBytes.size() < static_cast<size_t>( needWord ) * kVFXGPUMeshReadbackWordBytes )
            return;
        array<uint32, size_t{ kMaxEmitters } * kWordsPerEmitter> arrWord{}; // requestReadback 이 방출기 수를 kMaxEmitters 로 자른다
        if ( needWord > arrWord.size() )
            return;
        Memory::copy( arrWord.data(), _listPollBytes.data(), static_cast<size_t>( needWord ) * kVFXGPUMeshReadbackWordBytes );
        uint32 aliveCount = 0;
        uint32 drawnCount = 0;
        for ( uint32 emitterIndex = 0; emitterIndex < meta._emitterCount; ++emitterIndex )
        {
            aliveCount += arrWord[static_cast<size_t>( emitterIndex ) * kWordsPerEmitter];
            // 같은 배치를 앞 방출기가 이미 셌으면 넘긴다 — 배치의 수는 그 배치 전체다.
            bool bCounted = false;
            for ( uint32 earlier = 0; earlier < emitterIndex; ++earlier )
            {
                bCounted = bCounted || meta._arrBatch[earlier] == meta._arrBatch[emitterIndex];
            }
            if ( bCounted == false )
                drawnCount += arrWord[static_cast<size_t>( emitterIndex ) * kWordsPerEmitter + 1];
        }
        publish( meta._emitterCount, aliveCount, drawnCount );
    }

    void VFXGPUMeshReadback::publish( uint32 emitterCount, uint32 aliveCount, uint32 drawnCount )
    {
        _emitterCount.store( emitterCount );
        _packedCounts.store( static_cast<uint64>( aliveCount ) | ( static_cast<uint64>( drawnCount ) << 32 ) );
        _bHasValue.store( 1 );
    }

    void VFXGPUMeshReadback::release( IRHIDevice* pDevice )
    {
        _readback.shutdown();
        _probeBuffer.release( pDevice );
    }
} // namespace sw
