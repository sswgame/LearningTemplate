#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Resource/RHIStructuredBuffer.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/IShaderResourceSink.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHIUploadPhase.h"

namespace sw
{
    namespace
    {
        struct RHIStructuredBufferInternal
        {
            /** @brief 다음 세대 번호입니다. 1 부터 나오고 0 은 아직 안 만든 버퍼다. 렌더 스레드와 로딩 스레드가 함께 만들어 원자판이다. */
            static uint64 takeNextGeneration()
            {
                static IDAllocator<uint64, IDPolicy::AtomicMonotonic> s_generations{};
                return s_generations.allocate();
            }

            /** @brief 원본 · 목적 오프셋이 같은 두 조각 사이가 @p gapBytes 이하면 @p inoutLast 를 @p region 끝까지 늘리고 true 입니다. @p region 은 @p inoutLast 보다 앞서 시작하지 않는다. */
            static bool mergeDirtyRegion( RHIBufferCopyRegion& inoutLast, const RHIBufferCopyRegion& region, uint64 gapBytes )
            {
                // 사이 바이트는 사본에서 그대로 읽어야 맞다. 임시 배열에 모은 원본(오프셋이 다르다)의 사이 내용은 다른 자리의 것이다.
                const bool   bBothMirrored = inoutLast._sourceOffset == inoutLast._destinationOffset && region._sourceOffset == region._destinationOffset;
                const uint32 lastEnd       = inoutLast._destinationOffset + inoutLast._sizeBytes;
                if ( bBothMirrored == false || region._destinationOffset > lastEnd + gapBytes )
                    return false;
                inoutLast._sizeBytes = MathUtil::max( lastEnd, region._destinationOffset + region._sizeBytes ) - inoutLast._destinationOffset;
                return true;
            }
        };
    } // namespace

    bool RHIStructuredBuffer::hasCapacity( uint32 elementSize, uint32 elementCount, bool bNeedsSRV, bool bNeedsUAV ) const
    {
        // 원소 크기가 달라지면 담을 수 있는 개수와 무관하게 다시 만들어야 한다. 구조버퍼의 stride 는
        // 뷰에 박혀 있고, 셰이더 선언과 다르면 DX11 이 드로우마다 거부한다.
        const bool bHasViews = ( bNeedsSRV == false || _srv != kInvalidDescriptorIndex ) && ( bNeedsUAV == false || _uav != kInvalidDescriptorIndex );
        return ( _buffer != nullptr ) && ( _elementSize == elementSize ) && ( _capacityElements >= elementCount ) && bHasViews;
    }

    bool RHIStructuredBuffer::ensureCapacity( IRHIDevice* pDevice, uint32 elementSize, uint32 elementCount, RHIBufferUsage usage,
                                              bool bNeedsSRV, bool bNeedsUAV, const void* pInitialData )
    {
        if ( pDevice == nullptr || elementSize == 0 )
            return false;

        if ( hasCapacity( elementSize, elementCount, bNeedsSRV, bNeedsUAV ) )
            return true;

        // 같은 원소의 버퍼가 모자라 다시 만들 때는 1.5 배 이상으로 키운다 — 개수가 조금씩 늘 때(라이트 · 인스턴스) 프레임마다 다시 만들지 않는다.
        // 처음 만들 때와 원소 크기가 바뀔 때는 요청 그대로다(고정 크기 버퍼가 부풀지 않는다). 언리얼 GPUScene 버퍼의 늘림 정책과 같은 자리다(기억에 의존한 비교).
        const bool   bGrowing      = ( _buffer != nullptr ) && ( _elementSize == elementSize );
        const uint64 grownCount    = static_cast<uint64>( _capacityElements ) + _capacityElements / 2u;
        const bool   bGrowthFits   = bGrowing && grownCount > elementCount && grownCount * elementSize <= std::numeric_limits<uint32>::max();
        const uint32 capacityCount = bGrowthFits ? static_cast<uint32>( grownCount ) : elementCount;

        release( pDevice );
        if ( elementCount == 0 )
            return false;

        // 내용은 요청한 원소 수만큼이다 — 용량이 더 크면 만든 뒤에 그만큼만 올린다(만들기가 용량 전체를 읽지 않게).
        const bool    bExactSize = capacityCount == elementCount;
        RHIBufferDesc desc{};
        desc._elementSize  = elementSize;
        desc._elementCount = capacityCount;
        desc._sizeBytes    = elementSize * capacityCount;
        desc._usage        = usage;
        desc._pInitialData = bExactSize ? pInitialData : nullptr;

        // 한 번만 만든다 — UAV 를 뺀 버퍼나 다른 생성 함수로 대신 만들지 않는다. 컴퓨트(UAV)를 못 쓰는 백엔드는 부르는 쪽이 능력(`RHICapabilities::_bCompute`)으로 가린다.
        _buffer = pDevice->createBuffer( RHIResourceCreateKey{}, desc );
        if ( _buffer == nullptr )
        {
            // 프레임마다 다시 묻는 슬롯(GPUScene)이 있어 한 번만 남긴다 — 어느 슬롯인지는 부르는 쪽이 알린다.
            SW_LOG_ERROR_ONCE_ID( "RHIStructuredBuffer.FailedCreateStructuredBuffer", "Failed to create a structured buffer (%# elements x %# bytes, usage %#) - the slot stays empty", elementCount, elementSize,
                                  static_cast<uint32>( usage ) );
            return false;
        }

        if ( bNeedsSRV )
            _srv = pDevice->registerBindlessBufferSRV( _buffer );
        // 구조 버퍼를 만드는 길은 여기 하나다 — 원소 크기를 여기서 알리면 어떤 이름으로 걸어도 받는 쪽이 셰이더 선언과 견줄 수 있다.
        IShaderResourceSink* const pSink = IShaderResourceSink::getTarget().get();
        if ( pSink != nullptr && _srv != kInvalidDescriptorIndex )
            pSink->onStructuredViewCreated( *pDevice, _srv, elementSize );
        if ( bNeedsUAV )
            _uav = pDevice->registerBindlessBufferUAV( _buffer );
        // 값이 있으면 요청한 뷰가 모두 있다(`RHITextureSlot` 과 같은 규칙). 뷰 없는 버퍼를 돌려주면 셰이더가 무효 번호를 읽는다.
        const bool bSRVMissing = bNeedsSRV && _srv == kInvalidDescriptorIndex;
        const bool bUAVMissing = bNeedsUAV && _uav == kInvalidDescriptorIndex;
        if ( bSRVMissing || bUAVMissing )
        {
            release( pDevice );
            return false;
        }
        _capacityElements = capacityCount;
        _elementSize      = elementSize;
        _generation       = RHIStructuredBufferInternal::takeNextGeneration();
        // 키운 버퍼의 첫 내용을 못 올리면 만들기 실패다(내용이 정해지지 않은 버퍼를 돌려주지 않는다). 부르는 쪽은 다음 프레임에 다시 묻는다.
        // 방금 만든 버퍼라 아직 어느 프레임도 읽지 않는다 — 만들 때 넣는 내용과 같은 자리라 업로드 토큰 없이 팩토리로 바로 낸다.
        const bool bUploadsInitialData = bExactSize == false && pInitialData != nullptr;
        if ( bUploadsInitialData && pDevice->updateBufferRange( _buffer, pInitialData, elementSize * elementCount, 0 ) != RHISubmitResult::Accepted )
        {
            release( pDevice );
            return false;
        }
        return true;
    }

    RHISubmitResult RHIStructuredBuffer::upload( const RHIUploadPhase& phase, const void* pData, uint32 byteSize, uint32 byteOffset ) const
    {
        const bool bNothingToUpload = _buffer == nullptr || pData == nullptr || byteSize == 0;
        if ( bNothingToUpload )
            return RHISubmitResult::Accepted;
        return phase.getDevice().updateBufferRange( _buffer, pData, byteSize, byteOffset );
    }

    RHISubmitResult RHIStructuredBuffer::fill( const RHIUploadPhase& phase, uint32 byteSize, const RHIBufferFillDelegate& fillBytes ) const
    {
        if ( _buffer == nullptr )
            return RHISubmitResult::Accepted;
        return phase.getDevice().fillBuffer( _buffer, byteSize, fillBytes );
    }

    RHISubmitResult RHIStructuredBuffer::uploadDirtyRegions( const RHIUploadPhase& phase, const void* pMirror, uint32 byteSize, vector<RHIBufferCopyRegion>& inoutListRegion ) const
    {
        const bool bNothingToUpload = _buffer == nullptr || pMirror == nullptr || inoutListRegion.empty();
        if ( bNothingToUpload )
            return RHISubmitResult::Accepted;
        coalesceDirtyRegions( inoutListRegion, byteSize );
        return phase.getDevice().updateBufferRegions( _buffer, pMirror, byteSize, inoutListRegion.data(), static_cast<uint32>( inoutListRegion.size() ) );
    }

    void RHIStructuredBuffer::coalesceDirtyRegions( vector<RHIBufferCopyRegion>& inoutListRegion, uint32 byteSize )
    {
        if ( inoutListRegion.empty() )
            return;
        bool   bAllMirrored = true;
        uint64 dirtyBytes   = 0;
        for ( const RHIBufferCopyRegion& region : inoutListRegion )
        {
            bAllMirrored = bAllMirrored && region._sourceOffset == region._destinationOffset;
            dirtyBytes += region._sizeBytes;
        }
        // 바뀐 바이트만으로 전체 문턱을 넘으면 정렬 · 합침 없이 전체 한 조각이다.
        const RHIBufferCopyRegion wholeBuffer{ 0, 0, byteSize };
        if ( bAllMirrored && shouldUploadWhole( dirtyBytes, byteSize ) )
        {
            inoutListRegion.clear();
            inoutListRegion.push_back( wholeBuffer );
            return;
        }
        VectorUtil::sort( inoutListRegion, []( const RHIBufferCopyRegion& lhs, const RHIBufferCopyRegion& rhs )
        { return lhs._destinationOffset < rhs._destinationOffset; } );
        // 조각이 상한을 넘으면 간격을 넓혀 다시 붙인다. 간격이 버퍼 크기에 닿으면 더 붙일 것이 없다.
        for ( uint64 gapBytes = kDirtyMergeGapBytes;; gapBytes *= 2 )
        {
            size_t writeCount = 0;
            for ( size_t readIndex = 0; readIndex < inoutListRegion.size(); ++readIndex )
            {
                const RHIBufferCopyRegion region = inoutListRegion[readIndex];
                if ( writeCount > 0 && RHIStructuredBufferInternal::mergeDirtyRegion( inoutListRegion[writeCount - 1], region, gapBytes ) )
                    continue;
                inoutListRegion[writeCount++] = region;
            }
            inoutListRegion.resize( writeCount );
            if ( writeCount <= kMaxUploadRegionCount || gapBytes >= byteSize )
                break;
        }
        if ( bAllMirrored && shouldUploadWhole( RHIBufferCopyRegion::sumBytes( inoutListRegion ), byteSize ) )
        {
            inoutListRegion.clear();
            inoutListRegion.push_back( wholeBuffer );
        }
    }

    void RHIStructuredBuffer::appendDirtyRegion( vector<RHIBufferCopyRegion>& inoutListRegion, const RHIBufferCopyRegion& region )
    {
        if ( inoutListRegion.empty() || RHIStructuredBufferInternal::mergeDirtyRegion( inoutListRegion.back(), region, kDirtyMergeGapBytes ) == false )
            inoutListRegion.push_back( region );
    }

    RHISubmitResult RHIStructuredBuffer::uploadChangedRegions( const RHIUploadPhase& phase, const void* pPrevious, uint32 previousCount, const void* pCurrent, uint32 currentCount,
                                                               const RHIBufferCopyRegion* pAlwaysRegion, vector<RHIBufferCopyRegion>& listScratchListRegion, uint32& outUploadedBytes ) const
    {
        collectChangedRegions( pPrevious, previousCount, pCurrent, currentCount, _elementSize, listScratchListRegion );
        if ( pAlwaysRegion != nullptr && pAlwaysRegion->_sizeBytes > 0 )
            listScratchListRegion.push_back( *pAlwaysRegion );
        const RHISubmitResult result = uploadDirtyRegions( phase, pCurrent, currentCount * _elementSize, listScratchListRegion );
        outUploadedBytes             = RHIBufferCopyRegion::sumBytes( listScratchListRegion );
        return result;
    }

    void RHIStructuredBuffer::collectChangedRegions( const void* pPrevious, uint32 previousCount, const void* pCurrent, uint32 currentCount, uint32 stride,
                                                     vector<RHIBufferCopyRegion>& outListRegion )
    {
        outListRegion.clear();
        const bool bNoElements = currentCount == 0 || stride == 0;
        if ( pCurrent == nullptr || bNoElements )
            return;
        const uint8* const pPreviousByte = static_cast<const uint8*>( pPrevious );
        const uint8* const pCurrentByte  = static_cast<const uint8*>( pCurrent );
        const uint32       comparedCount = pPrevious != nullptr ? MathUtil::min( previousCount, currentCount ) : 0u;
        // 바뀐 구간 하나를 더한다. 가까운 구간은 모을 때 붙인다.
        auto addRun = [&]( uint32 firstElement, uint32 endElement )
        { appendDirtyRegion( outListRegion, RHIBufferCopyRegion{ firstElement * stride, firstElement * stride, ( endElement - firstElement ) * stride } ); };
        // 4 바이트 원소(차례 → 칸 목록)는 수십만 개라, 원소마다 모듈 경계의 Memory::compare 를 부르지 않고 제자리에서 비교한다.
        const bool bWordElement = stride == sizeof( uint32 );
        const auto isSame       = [=]( uint32 index )
        {
            const size_t offset = static_cast<size_t>( index ) * stride;
            if ( bWordElement )
            {
                uint32 previousWord = 0;
                uint32 currentWord  = 0;
                Memory::copy( &previousWord, pPreviousByte + offset, sizeof( uint32 ) );
                Memory::copy( &currentWord, pCurrentByte + offset, sizeof( uint32 ) );
                return previousWord == currentWord;
            }
            return Memory::compare( pPreviousByte + offset, pCurrentByte + offset, stride ) == 0;
        };
        uint32 element = 0;
        while ( element < comparedCount )
        {
            if ( isSame( element ) )
            {
                ++element;
                continue;
            }
            const uint32 runBegin = element;
            while ( element < comparedCount && isSame( element ) == false )
            {
                ++element;
            }
            addRun( runBegin, element );
        }
        if ( currentCount > comparedCount )
            addRun( comparedCount, currentCount );
    }

    void RHIStructuredBuffer::swap( RHIStructuredBuffer& other ) noexcept
    {
        std::swap( _buffer, other._buffer );
        std::swap( _srv, other._srv );
        std::swap( _uav, other._uav );
        std::swap( _capacityElements, other._capacityElements );
        std::swap( _elementSize, other._elementSize );
        std::swap( _generation, other._generation );
    }

    void RHIStructuredBuffer::release( IRHIDevice* pDevice )
    {
        if ( pDevice == nullptr || _buffer == nullptr )
        {
            *this = RHIStructuredBuffer{};
            return;
        }

        // 뷰를 먼저 놓는다. 버퍼를 먼저 지우면 레지스트리에 죽은 핸들을 가리키는 항목이 남는다.
        if ( _srv != kInvalidDescriptorIndex )
        {
            if ( IShaderResourceSink* const pSink = IShaderResourceSink::getTarget().get() )
                pSink->onStructuredViewReleased( *pDevice, _srv );
            pDevice->unregisterBindlessResource( _srv );
        }
        if ( _uav != kInvalidDescriptorIndex )
            pDevice->unregisterBindlessUAV( _uav );
        pDevice->releaseHandle( _buffer );
        *this = RHIStructuredBuffer{};
    }
} // namespace sw
