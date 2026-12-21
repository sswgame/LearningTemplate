#include "pch.h"

#include "Engine/Graphics/RHI/ConstantBufferPagePool.h"

#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Graphics/RHI/ConstantBufferPoolSlice.h"
#include "Engine/Graphics/RHI/Diagnostics/RHIContractValidator.h"
#include "Engine/Graphics/RHI/IRHIDevice.h"

namespace sw
{
    namespace
    {
        struct ConstantBufferPagePoolInternal
        {
            /**
             * @brief 상수 버퍼 페이지 꼴의 버퍼 @p byteSize 바이트를 만듭니다. 공유 페이지와 큰 머티리얼의 전용 버퍼가 같은 서술을 쓴다. 실패하면 빈 핸들입니다.
             * @details 생성 키는 풀(키의 friend)이 만들어 넘긴다 — 이름 없는 이름공간의 도우미는 friend 로 올릴 수 없다.
             */
            static RHIBufferHandle createConstantPage( IRHIDevice& device, const RHIResourceCreateKey& key, uint32 byteSize )
            {
                RHIBufferDesc pageDesc{};
                pageDesc._kind      = RHIBufferKind::ConstantPage;
                pageDesc._sizeBytes = byteSize;
                return device.createBuffer( key, pageDesc );
            }
        };
    } // namespace

    ConstantBufferPoolSlice::~ConstantBufferPoolSlice()
    {
        reset();
    }

    ConstantBufferPoolSlice::ConstantBufferPoolSlice( ConstantBufferPoolSlice&& other ) noexcept
        : _pDevice{ other._pDevice }
        , _slot{ other._slot }
        , _range{ other._range }
        , _descriptorIndex{ other._descriptorIndex }
    {
        other.detach();
    }

    ConstantBufferPoolSlice& ConstantBufferPoolSlice::operator=( ConstantBufferPoolSlice&& other ) noexcept
    {
        if ( this == &other )
            return *this;
        reset();
        _pDevice         = other._pDevice;
        _slot            = other._slot;
        _range           = other._range;
        _descriptorIndex = other._descriptorIndex;
        other.detach();
        return *this;
    }

    void ConstantBufferPoolSlice::reset()
    {
        if ( isValid() && _pDevice != nullptr )
            _pDevice->getConstantBufferPagePool().retireSlice( *this );
        detach();
    }

    void ConstantBufferPoolSlice::detach()
    {
        _pDevice         = nullptr;
        _slot            = ConstantBufferSlot{};
        _range           = RHIBufferSlice{};
        _descriptorIndex = kInvalidDescriptorIndex;
    }

    bool ConstantBufferPagePool::write( IRHIDevice& device, const void* pData, const uint32 size, ConstantBufferPoolSlice& inoutSlice )
    {
        if ( pData == nullptr || size == 0 )
        {
            SW_LOG_ERROR_ID( "ConstantBufferPagePool.WriteInvalid", "Constant buffer slice write without data (%# bytes)", size );
            return false;
        }
        // 끝난 구간 회수와 칸 할당을 한 잠금에 한다(쓰기마다 잠금 둘이던 것). RHI 호출(`releaseRHI`)만 잠금 밖이다.
        vector<RetiredSlice>    listReady;
        vector<RHIBufferHandle> listClosedPage;
        bool                    bNewPage = false;
        ConstantBufferSlot      slot;
        {
            ScopedLock<mutex> lock{ _mutex };
            takeReadySlicesLocked( listReady, listClosedPage );
            slot = _allocator.allocate( size, bNewPage );
        }
        releaseRHI( device, listReady, listClosedPage );
        ConstantBufferPoolSlice written;
        const bool              bOpened = slot.isValid() ? openSlice( device, slot, bNewPage, written ) : openDedicated( device, size, written );
        if ( bOpened == false )
            return false;
        written._pDevice = &device;
        device.getContractValidator().recordConstantBufferWrite( written._range._buffer, written._range._offset, device.getDrawDiagnostics() );
        device.writeConstantBufferSlice( RHIResourceCreateKey{}, written._range, pData, size );
        inoutSlice = std::move( written ); // 옛 구간은 준 디바이스의 풀로 돌아간다 — 이번 프레임이 이미 기록한 드로우가 읽으므로 칸 · 디스크립터는 나중에 다시 쓴다
        return true;
    }

    void ConstantBufferPagePool::retireSlice( const ConstantBufferPoolSlice& slice )
    {
        const RetiredSlice retired{ slice._slot, slice._range, slice._descriptorIndex };
        ScopedLock<mutex>  lock{ _mutex };
        _listRetired.push( retired, _frameFenceRing.getReuseKey() );
    }

    void ConstantBufferPagePool::takeReadySlicesLocked( vector<RetiredSlice>& outListReady, vector<RHIBufferHandle>& outListClosedPage )
    {
        const uint64 watermark = _frameFenceRing.getReuseWatermark();
        if ( _listRetired.countReady( watermark ) == 0 )
            return;
        _listRetired.extractReady( watermark, outListReady );
        for ( const RetiredSlice& retired : outListReady )
        {
            const RHIBufferHandle closedPage = retired._slot.isValid() ? releaseSlotLocked( retired._slot ) : RHIBufferHandle{ 0 };
            if ( closedPage != nullptr )
                outListClosedPage.push_back( closedPage );
        }
    }

    void ConstantBufferPagePool::releaseRHI( IRHIDevice& device, const vector<RetiredSlice>& listRetired, const vector<RHIBufferHandle>& listPage )
    {
        for ( const RetiredSlice& retired : listRetired )
        {
            if ( retired._descriptorIndex != kInvalidDescriptorIndex )
                device.releaseBindlessIndex( retired._descriptorIndex );
            if ( retired._slot.isValid() == false )
                device.releaseHandle( retired._range._buffer );
        }
        for ( const RHIBufferHandle page : listPage )
        {
            if ( page != nullptr )
                device.releaseHandle( page );
        }
    }

    void ConstantBufferPagePool::releaseAllPages( IRHIDevice& device )
    {
        vector<RetiredSlice>    listRetired;
        vector<RHIBufferHandle> listPage;
        {
            ScopedLock<mutex> lock{ _mutex };
            _listRetired.extractAll( listRetired );
            listPage.swap( _listPageBuffer );
            _allocator = ConstantBufferSlotAllocator{};
        }
        releaseRHI( device, listRetired, listPage );
    }

    uint32 ConstantBufferPagePool::getOpenPageCount() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _allocator.getOpenPageCount();
    }

    bool ConstantBufferPagePool::openSlice( IRHIDevice& device, const ConstantBufferSlot& slot, const bool bNewPage, ConstantBufferPoolSlice& outSlice )
    {
        RHIBufferHandle page = nullptr;
        if ( bNewPage )
        {
            // 새 페이지의 칸은 지금 이것 하나라 다른 스레드가 이 번호를 만지지 않는다 — 만들기는 잠금 밖에서 하고 표에만 잠가 넣는다.
            page = ConstantBufferPagePoolInternal::createConstantPage( device, RHIResourceCreateKey{}, ConstantBufferSlotAllocator::kPageBytes );
            if ( page == nullptr )
            {
                {
                    ScopedLock<mutex> lock{ _mutex };
                    (void)_allocator.release( slot ); // 방금 연 페이지의 유일한 칸이라 페이지가 닫힌다
                }
                SW_LOG_ERROR_ONCE_ID( "ConstantBufferPagePool.CouldNotCreatePage", "Could not create a constant buffer page of %# bytes", ConstantBufferSlotAllocator::kPageBytes );
                return false;
            }
            ScopedLock<mutex> lock{ _mutex };
            if ( _listPageBuffer.size() <= slot._pageIndex )
                _listPageBuffer.resize( slot._pageIndex + 1u );
            _listPageBuffer[slot._pageIndex] = page;
        }
        else
        {
            ScopedLock<mutex> lock{ _mutex };
            page = _listPageBuffer[slot._pageIndex];
        }
        const RHIBufferSlice    range{ page, slot._offset, slot._sizeBytes };
        const RHIBufferSRVIndex index = device.registerBindlessBufferSRV( range );
        if ( index == kInvalidDescriptorIndex )
        {
            SW_LOG_ERROR_ID( "ConstantBufferPagePool.CouldNotRegisterSlice", "Could not register a constant buffer slice (offset %#, %# bytes)", slot._offset, slot._sizeBytes );
            releaseSlot( device, slot );
            return false;
        }
        outSlice._slot            = slot;
        outSlice._range           = range;
        outSlice._descriptorIndex = index;
        return true;
    }

    bool ConstantBufferPagePool::openDedicated( IRHIDevice& device, const uint32 sizeBytes, ConstantBufferPoolSlice& outSlice )
    {
        // 가장 큰 등급보다 큰 머티리얼은 드물다 — 페이지 꼴의 전용 버퍼 하나와 그 전체 구간이다(셰이더 계약은 같다).
        const uint32          byteSize = MathUtil::align( sizeBytes, constant::render::kConstantBufferAlignment );
        const RHIBufferHandle buffer   = ConstantBufferPagePoolInternal::createConstantPage( device, RHIResourceCreateKey{}, byteSize );
        if ( buffer == nullptr )
        {
            SW_LOG_ERROR_ONCE_ID( "ConstantBufferPagePool.CouldNotCreateDedicated", "Could not create a dedicated constant buffer of %# bytes", byteSize );
            return false;
        }
        const RHIBufferSlice    range{ buffer, 0, byteSize };
        const RHIBufferSRVIndex index = device.registerBindlessBufferSRV( range );
        if ( index == kInvalidDescriptorIndex )
        {
            SW_LOG_ERROR_ID( "ConstantBufferPagePool.CouldNotRegisterDedicated", "Could not register a dedicated constant buffer of %# bytes", byteSize );
            device.releaseHandle( buffer );
            return false;
        }
        outSlice._range           = range;
        outSlice._descriptorIndex = index;
        return true;
    }

    void ConstantBufferPagePool::releaseSlot( IRHIDevice& device, const ConstantBufferSlot& slot )
    {
        RHIBufferHandle closedPage = nullptr;
        {
            ScopedLock<mutex> lock{ _mutex };
            closedPage = releaseSlotLocked( slot );
        }
        if ( closedPage != nullptr )
            device.releaseHandle( closedPage );
    }

    RHIBufferHandle ConstantBufferPagePool::releaseSlotLocked( const ConstantBufferSlot& slot )
    {
        if ( _allocator.release( slot ) == false )
            return nullptr;
        const RHIBufferHandle page       = _listPageBuffer[slot._pageIndex];
        _listPageBuffer[slot._pageIndex] = nullptr;
        return page;
    }
} // namespace sw
