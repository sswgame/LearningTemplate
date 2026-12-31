#include "pch.h"

#include "Engine/Rendering/Renderer/VFX/VFXEmitterBufferPool.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/VFX/GPUParticle.h"

#include "shared/effects/vfx_simulate.hlsli"

namespace sw
{
    VFXEmitterPage::VFXEmitterPage()
        : _stateBuffer{}
        , _particleBuffer{}
        , _argsBuffer{}
        , _particleSpans{}
        , _argsSpans{}
        , _frameSlot{ constant::InvalidIndex::kUint32 }
        , _bSimulated{ SW_FALSE }
        , _bRead{ SW_FALSE }
    {
    }

    VFXEmitterBufferPool::VFXEmitterBufferPool()
        : _listPage{}
    {
    }

    VFXEmitterBufferPool::~VFXEmitterBufferPool() = default;

    bool VFXEmitterBufferPool::tryAllocate( IRHIDevice& device, uint32 particleCount, uint32 argsWordCount, VFXEmitterSpan& outSpan )
    {
        if ( particleCount == 0 || argsWordCount == 0 )
            return false; // 빈 구간은 어느 페이지에도 들지 않는다 — 새 페이지를 만들지 않는다
        for ( const unique_ptr<VFXEmitterPage>& pPage : _listPage )
        {
            if ( tryAllocateFrom( *pPage, particleCount, argsWordCount, outSpan ) )
                return true;
        }

        const uint32               pageParticleCount = MathUtil::max( kPageParticleCount, particleCount );
        const uint32               pageArgsWordCount = MathUtil::max( kPageParticleCount * kPageArgsWordsPerParticle, argsWordCount );
        constexpr RHIBufferUsage   kArgsUsage        = RHIBufferUsage::UnorderedAccess | RHIBufferUsage::IndirectArgs | RHIBufferUsage::Raw | RHIBufferUsage::ShaderResource;
        constexpr uint32           kStateStride      = static_cast<uint32>( sizeof( shadermath::VFXParticleState ) );
        constexpr uint32           kParticleStride   = static_cast<uint32>( sizeof( shadermath::GPUParticle ) );
        unique_ptr<VFXEmitterPage> pNew              = sw::make_unique<VFXEmitterPage>();
        // 시작 내용은 올리지 않는다 — 방출기의 첫 디스패치(SW_VFX_FLAG_RESET)가 자기 구간의 인자 · 수 · 빈 칸 스택을 쓴 뒤에만 읽고 그린다.
        const bool bStateReady    = pNew->_stateBuffer.ensureCapacity( &device, kStateStride, pageParticleCount * SW_VFX_STATE_HALF_COUNT, kRHIStructuredReadWriteUsage, false, true, nullptr );
        const bool bParticleReady = pNew->_particleBuffer.ensureCapacity( &device, kParticleStride, pageParticleCount, kRHIStructuredReadWriteUsage, true, true, nullptr );
        // 인자 버퍼는 정렬 · 메시 인스턴스 쓰기가 살아 있는 수를 읽으므로 SRV 도 둔다.
        const bool bArgsReady = pNew->_argsBuffer.ensureCapacity( &device, static_cast<uint32>( sizeof( uint32 ) ), pageArgsWordCount, kArgsUsage, true, true, nullptr );
        const bool bPageReady = bStateReady && bParticleReady && bArgsReady;
        if ( bPageReady == false )
        {
            releasePage( *pNew, &device );
            return false;
        }
        pNew->_particleSpans.reset( pageParticleCount );
        pNew->_argsSpans.reset( pageArgsWordCount );
        VFXEmitterPage& page = *pNew;
        _listPage.push_back( std::move( pNew ) );
        return tryAllocateFrom( page, particleCount, argsWordCount, outSpan );
    }

    bool VFXEmitterBufferPool::tryAllocateFrom( VFXEmitterPage& page, uint32 particleCount, uint32 argsWordCount, VFXEmitterSpan& outSpan )
    {
        const uint32 particleFirst = page._particleSpans.allocate( particleCount );
        if ( particleFirst == SpanAllocator::kInvalidOffset )
            return false;
        const uint32 argsFirst = page._argsSpans.allocate( argsWordCount );
        if ( argsFirst == SpanAllocator::kInvalidOffset )
        {
            page._particleSpans.free( particleFirst, particleCount );
            return false;
        }
        outSpan = VFXEmitterSpan{ &page, particleFirst, particleCount, argsFirst, argsWordCount };
        return true;
    }

    void VFXEmitterBufferPool::free( VFXEmitterSpan& inoutSpan )
    {
        if ( inoutSpan._pPage == nullptr )
            return;
        inoutSpan._pPage->_particleSpans.free( inoutSpan._particleFirst, inoutSpan._particleCount );
        inoutSpan._pPage->_argsSpans.free( inoutSpan._argsFirst, inoutSpan._argsWordCount );
        inoutSpan = VFXEmitterSpan{};
    }

    void VFXEmitterBufferPool::releaseEmptyPages( IRHIDevice& device )
    {
        bool bKeptEmptyPage = false;
        VectorUtil::removeIf( _listPage, [&device, &bKeptEmptyPage]( const unique_ptr<VFXEmitterPage>& pPage )
        {
            if ( pPage->_particleSpans.getAllocatedCount() > 0 )
                return false;
            const bool bKeep = bKeptEmptyPage == false && pPage->_particleSpans.getCapacity() == kPageParticleCount;
            bKeptEmptyPage   = bKeptEmptyPage || bKeep;
            if ( bKeep )
                return false;
            releasePage( *pPage, &device );
            return true; } );
    }

    void VFXEmitterBufferPool::release( IRHIDevice* pDevice )
    {
        for ( const unique_ptr<VFXEmitterPage>& pPage : _listPage )
        {
            releasePage( *pPage, pDevice );
        }
        _listPage.clear();
    }

    void VFXEmitterBufferPool::releasePage( VFXEmitterPage& page, IRHIDevice* pDevice )
    {
        page._stateBuffer.release( pDevice );
        page._particleBuffer.release( pDevice );
        page._argsBuffer.release( pDevice );
    }

    void VFXEmitterBufferPool::resetFrameUse()
    {
        for ( const unique_ptr<VFXEmitterPage>& pPage : _listPage )
        {
            pPage->_frameSlot  = constant::InvalidIndex::kUint32;
            pPage->_bSimulated = SW_FALSE;
            pPage->_bRead      = SW_FALSE;
        }
    }

    void VFXEmitterBufferPool::assignFrameSlots()
    {
        uint32 simulatedCount = 0;
        uint32 readCount      = 0;
        for ( const unique_ptr<VFXEmitterPage>& pPage : _listPage )
        {
            if ( pPage->_bSimulated != SW_FALSE )
                pPage->_frameSlot = simulatedCount++;
            else if ( pPage->_bRead != SW_FALSE )
                pPage->_frameSlot = readCount++;
        }
    }
} // namespace sw
