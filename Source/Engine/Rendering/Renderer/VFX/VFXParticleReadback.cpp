#include "pch.h"

#include "Engine/Rendering/Renderer/VFX/VFXParticleReadback.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Renderer/VFX/VFXGPUSimulation.h"

namespace sw
{
    namespace
    {
        constexpr uint32 kParticleReadbackWordBytes = static_cast<uint32>( sizeof( uint32 ) );
        constexpr uint32 kParticleReadbackHeadBytes = VFXParticleReadback::kMaxEmitters * kParticleReadbackWordBytes;
        constexpr uint32 kParticleReadbackWordCount =
            VFXParticleReadback::kMaxEmitters + VFXParticleReadback::kMaxParticles * static_cast<uint32>( sizeof( GPUParticle ) / sizeof( uint32 ) );
    } // namespace

    VFXParticleReadback::VFXParticleReadback()
        : _mutex{}
        , _listWatched{}
        , _nextWatchID{ 0 }
        , _probeBuffer{}
        , _readback{}
        , _listPollBytes{}
        , _listBefore{}
        , _listAfter{}
    {
    }

    VFXParticleReadback::~VFXParticleReadback() = default;

    bool VFXParticleReadback::tryCopyParticles( const shared_ptr<const VFXGPURunToken>& pRunToken, vector<GPUParticle>& outListParticle ) const
    {
        if ( pRunToken == nullptr )
            return false;
        scoped_lock<mutex> lock{ _mutex };
        for ( const WatchedRun& run : _listWatched )
        {
            if ( run._pRunToken.lock() != pRunToken )
                continue;
            if ( run._bHasSample == SW_FALSE )
                return false;
            outListParticle = run._listParticle;
            return true;
        }
        WatchedRun& run = _listWatched.emplace_back();
        run._pRunToken  = pRunToken;
        run._watchID    = ++_nextWatchID;
        return false;
    }

    void VFXParticleReadback::requestReadback( IRHIDevice& device, IRHICommandList& cmd, const VFXGPUSimulation& simulation )
    {
        ReadbackMeta                                               meta{};
        array<VFXGPUSimulation::ParticleProbeSource, kMaxEmitters> arrSource{};
        uint32                                                     particleCount = 0;
        {
            scoped_lock<mutex> lock{ _mutex };
            VectorUtil::removeIf( _listWatched, []( const WatchedRun& run )
            { return run._pRunToken.use_count() == 0; } );
            for ( const WatchedRun& run : _listWatched )
            {
                const shared_ptr<const VFXGPURunToken> pRunToken = run._pRunToken.lock();
                VFXGPUSimulation::ParticleProbeSource  source{};
                if ( pRunToken == nullptr || simulation.tryGetParticleProbeSource( *pRunToken, source ) == false )
                    continue;
                if ( meta._emitterCount == kMaxEmitters || particleCount + source._particleCount > kMaxParticles )
                {
                    SW_LOG_ERROR_ONCE_ID( "VFXParticleReadback.OverLimit", "되읽는 입자가 상한(재생 %#, 입자 %#)을 넘었다 - 넘는 방출기의 입자는 감시 값에 나오지 않는다", kMaxEmitters, kMaxParticles );
                    continue;
                }
                arrSource[meta._emitterCount]      = source;
                meta._arrEntry[meta._emitterCount] = ReadbackEntry{ run._watchID, particleCount, source._particleCount };
                particleCount += source._particleCount;
                ++meta._emitterCount;
            }
        }
        if ( meta._emitterCount == 0 )
            return;
        // 이유는 ensureCapacity · initialize 가 남긴다.
        // 원시 버퍼다: 입자(원소 64 바이트)와 머리 단어(4 바이트)를 한 버퍼에 모은다. D3D11 은 원소 크기가 다른 구조 버퍼끼리 복사하지 못한다.
        if ( _probeBuffer.ensureCapacity( &device, kParticleReadbackWordBytes, kParticleReadbackWordCount, RHIBufferUsage::Raw, false, false, nullptr ) == false )
            return;
        if ( _readback.isInitialized() == false && _readback.initialize( &device, kParticleReadbackWordBytes, kParticleReadbackWordCount ) == false )
            return;

        // 되돌리는 상태는 프레임 그래프 표의 등록 접근이다(`VFXGPUSimulation::registerFrameResources`).
        _listBefore.clear();
        _listAfter.clear();
        _listBefore.push_back( RHIBufferTransition{ _probeBuffer._buffer, RHIBufferState::CopyDestination } );
        for ( uint32 emitterIndex = 0; emitterIndex < meta._emitterCount; ++emitterIndex )
        {
            const VFXGPUSimulation::ParticleProbeSource& source = arrSource[emitterIndex];
            if ( VectorUtil::findBy<&RHIBufferTransition::_buffer>( _listBefore, source._argsBuffer ) != nullptr )
                continue; // 방출기들이 버퍼 한 벌을 나눠 쓴다 — 전이는 버퍼마다 한 번이다
            _listBefore.push_back( RHIBufferTransition{ source._argsBuffer, RHIBufferState::CopySource } );
            _listBefore.push_back( RHIBufferTransition{ source._particleBuffer, RHIBufferState::CopySource } );
            _listAfter.push_back( RHIBufferTransition{ source._argsBuffer, RHIBufferState::IndirectArgument } );
            _listAfter.push_back( RHIBufferTransition{ source._particleBuffer, RHIBufferState::ShaderResource } );
        }
        cmd.transitionBuffers( _listBefore.data(), static_cast<uint32>( _listBefore.size() ) );
        for ( uint32 emitterIndex = 0; emitterIndex < meta._emitterCount; ++emitterIndex )
        {
            const VFXGPUSimulation::ParticleProbeSource& source = arrSource[emitterIndex];
            const ReadbackEntry&                         entry  = meta._arrEntry[emitterIndex];
            cmd.copyBufferRegion( _probeBuffer._buffer, static_cast<uint64>( emitterIndex ) * kParticleReadbackWordBytes, source._argsBuffer,
                                  ( static_cast<uint64>( source._argsFirst ) + SW_VFX_ARGS_WORD_ALIVE ) * kParticleReadbackWordBytes, kParticleReadbackWordBytes );
            cmd.copyBufferRegion( _probeBuffer._buffer, kParticleReadbackHeadBytes + static_cast<uint64>( entry._firstParticle ) * sizeof( GPUParticle ), source._particleBuffer,
                                  static_cast<uint64>( source._particleFirst ) * sizeof( GPUParticle ),
                                  static_cast<uint64>( entry._particleCount ) * sizeof( GPUParticle ) );
        }
        cmd.transitionBuffers( _listAfter.data(), static_cast<uint32>( _listAfter.size() ) );
        if ( _readback.request( cmd, _probeBuffer._buffer, RHIBufferState::CopyDestination, meta ) == false )
            return; // 읽기 버퍼가 모두 쓰이는 중이다. 이 프레임은 건너뛰고 앞 사본을 둔다(기다리지 않는다).
    }

    void VFXParticleReadback::poll()
    {
        uint64                    serial = 0;
        const ReadbackMeta* const pMeta  = _readback.takeLatest( _listPollBytes, serial );
        if ( pMeta == nullptr || _listPollBytes.size() < static_cast<size_t>( kParticleReadbackWordCount ) * kParticleReadbackWordBytes )
            return;
        scoped_lock<mutex> lock{ _mutex };
        for ( uint32 emitterIndex = 0; emitterIndex < pMeta->_emitterCount; ++emitterIndex )
        {
            const ReadbackEntry& entry      = pMeta->_arrEntry[emitterIndex];
            uint32               aliveCount = 0;
            Memory::copy( &aliveCount, _listPollBytes.data() + static_cast<size_t>( emitterIndex ) * kParticleReadbackWordBytes, kParticleReadbackWordBytes );
            aliveCount = MathUtil::min( aliveCount, entry._particleCount );
            for ( WatchedRun& run : _listWatched )
            {
                if ( run._watchID != entry._watchID )
                    continue;
                run._bHasSample = SW_TRUE;
                run._listParticle.resize( aliveCount );
                if ( aliveCount == 0 )
                    continue;
                const uint8* const pSource = _listPollBytes.data() + kParticleReadbackHeadBytes + static_cast<size_t>( entry._firstParticle ) * sizeof( GPUParticle );
                Memory::copy( run._listParticle.data(), pSource, static_cast<size_t>( aliveCount ) * sizeof( GPUParticle ) );
            }
        }
    }

    void VFXParticleReadback::release( IRHIDevice* pDevice )
    {
        _readback.shutdown();
        _probeBuffer.release( pDevice );
    }
} // namespace sw
