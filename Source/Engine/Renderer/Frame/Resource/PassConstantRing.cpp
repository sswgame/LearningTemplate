#include "pch.h"

#include "Engine/Renderer/Frame/Resource/PassConstantRing.h"

#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"

#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/RHI/RHIBufferDesc.h"

namespace sw
{
    PassConstantRing::PassConstantRing()
        : _arrFrameSlots{}
        , _pDevice{ nullptr }
        , _frameSlotsCount{ 1 }
        , _currentFrameSlots{ 0 }
        , _bMeasuredFrame{ 0 }
        , _cursor{ 0 }
        , _highWater{ 0 }
        , _viewTable{}
        , _frameTable{}
    {
    }

    bool PassConstantRing::appendChunk( IRHIDevice* pDevice, FrameSlots& frameSlots )
    {
        RHIBufferDesc chunkDesc{};
        chunkDesc._kind             = RHIBufferKind::ConstantPage;
        chunkDesc._sizeBytes        = kChunkBytes;
        const RHIBufferHandle chunk = pDevice->createBuffer( RHIResourceCreateKey{}, chunkDesc );
        if ( chunk == nullptr )
            return false;
        Slot arrSlot[kSlotsPerChunk]{};
        for ( uint32 slotIndex = 0; slotIndex < kSlotsPerChunk; ++slotIndex )
        {
            const RHIBufferSlice    range{ chunk, slotIndex * kSlotBytes, kSlotBytes };
            const RHIBufferSRVIndex index = pDevice->registerBindlessBufferSRV( range );
            if ( index == kInvalidDescriptorIndex )
            {
                // 덩어리를 반쯤 붙이지 않는다. 등록한 구간을 되돌리고 버퍼를 놓는다(등록 입구가 이유를 남겼다).
                for ( uint32 registered = 0; registered < slotIndex; ++registered )
                {
                    pDevice->releaseBindlessIndex( arrSlot[registered]._index );
                }
                pDevice->releaseHandle( chunk );
                return false;
            }
            arrSlot[slotIndex] = Slot{ range, index };
        }
        frameSlots._listChunk.push_back( chunk );
        for ( const Slot& slot : arrSlot )
        {
            frameSlots._listSlot.push_back( slot );
        }
        return true;
    }

    bool PassConstantRing::initialize( IRHIDevice* pDevice )
    {
        if ( pDevice == nullptr )
            return false;
        if ( _arrFrameSlots[0]._listSlot.empty() == false )
            return true;

        _pDevice           = pDevice;
        _frameSlotsCount   = pDevice->getCapabilities()._bConstantPageWritesInPlace != SW_FALSE ? constant::render::kMaxFrameCountInFlight : 1u;
        _currentFrameSlots = 0;
        ensureCapacity( pDevice, kInitialSlotCount );
        _cursor.store( 0, std::memory_order_relaxed );
        for ( uint32 setIndex = 0; setIndex < _frameSlotsCount; ++setIndex )
        {
            if ( _arrFrameSlots[setIndex]._listSlot.empty() )
                return false;
        }
        return true;
    }

    void PassConstantRing::release( IRHIDevice* pDevice )
    {
        if ( pDevice != nullptr )
        {
            // 디스크립터를 먼저 놓고 버퍼를 놓는다(`RHIConstantBuffer::release` 와 같은 차례). 반대면 bindless 표에 죽은 버퍼를 가리키는 칸이 남는다.
            for ( FrameSlots& frameSlots : _arrFrameSlots )
            {
                for ( const Slot& slot : frameSlots._listSlot )
                {
                    pDevice->releaseBindlessIndex( slot._index );
                }
                for ( const RHIBufferHandle chunk : frameSlots._listChunk )
                {
                    pDevice->releaseHandle( chunk );
                }
            }
        }
        clear();
    }

    void PassConstantRing::clear()
    {
        for ( FrameSlots& frameSlots : _arrFrameSlots )
        {
            frameSlots._listChunk.clear();
            frameSlots._listSlot.clear();
        }
        _pDevice           = nullptr; // 장치가 사라졌거나 놓았다 — 늘리지 않는다
        _currentFrameSlots = 0;
        _cursor.store( 0, std::memory_order_relaxed );
        _viewTable.reset(); // 표의 번호는 놓은 슬롯이다
        _frameTable.reset();
    }

    void PassConstantRing::beginFrame()
    {
        // shortcut: 묶음은 렌더러 프레임마다 하나씩 넘긴다. 장치 beginFrame 이 비행 중 상한을 기다리고 렌더러 프레임이 장치 프레임보다 잦지 않다는 전제다.
        //           한 장치 프레임에 렌더러 프레임이 둘 이상 생기는 길이 생기면 장치의 기록 칸 번호(`RHIFrameFenceRing::getRecordingSlot`)로 고른다.
        _currentFrameSlots = ( _currentFrameSlots + 1u ) % _frameSlotsCount;
        _bMeasuredFrame    = _highWater.load( std::memory_order_relaxed ) > 0u ? 1u : 0u;
        // 0번은 프레임 시드 전용이라 패스에는 1번부터 나눠 준다.
        _cursor.store( 1, std::memory_order_relaxed );
        _viewTable.reset();
        _frameTable.reset();
    }

    PassConstantRing::Slot PassConstantRing::acquire()
    {
        const uint32 ticket = _cursor.fetch_add( 1, std::memory_order_relaxed );

        // 다음 프레임 예약(`reserveForRecording`)의 바닥값. 단조 증가라 한 번 커진 용량은 줄지 않는다.
        uint32 previousHigh = _highWater.load( std::memory_order_relaxed );
        while ( previousHigh < ticket + 1 &&
                _highWater.compare_exchange_weak( previousHigh, ticket + 1, std::memory_order_relaxed, std::memory_order_relaxed ) == false )
        {
        }

        // 분배는 위의 atomic 커서가 하므로 락이 필요 없다. 다만 const 로 읽어야 한다. 비-const 접근은
        // "쓰기"로 취급되어, 서로 다른 슬롯을 읽기만 하는 드로우 둘도 레이스로 잡힌다.
        if ( ticket >= static_cast<uint32>( std::as_const( _arrFrameSlots[_currentFrameSlots] )._listSlot.size() ) )
            growForTicket( ticket );
        const vector<Slot>& listSlot = std::as_const( _arrFrameSlots[_currentFrameSlots] )._listSlot;
        return listSlot[ticket];
    }

    void PassConstantRing::growForTicket( uint32 ticket )
    {
        FrameSlots&  frameSlots = _arrFrameSlots[_currentFrameSlots];
        const uint32 slotCount  = static_cast<uint32>( frameSlots._listSlot.size() );
        // 병렬 기록 중에는 다른 기록 스레드가 이 배열을 읽고 레지스트리도 바꿀 수 없다. 앞 슬롯을 나눠 주거나 드로우를 건너뛰면 틀린 그림이라 멈춘다.
        if ( _pDevice == nullptr || _pDevice->isParallelRecording() )
        {
            reportFatalError( "PassConstantRing: slot %# is past the %# slots reserved for parallel recording (twice the highest frame so far) - reserveForRecording must run before the graph records",
                              ticket, slotCount );
        }
        while ( static_cast<uint32>( frameSlots._listSlot.size() ) <= ticket )
        {
            if ( appendChunk( _pDevice, frameSlots ) == false )
                reportFatalError( "PassConstantRing: could not add a %#-byte pass constant chunk for slot %# (have %#)", kChunkBytes, ticket, static_cast<uint32>( frameSlots._listSlot.size() ) );
        }
    }

    void PassConstantRing::ensureCapacity( IRHIDevice* pDevice, uint32 needed )
    {
        if ( pDevice == nullptr )
            return;
        for ( uint32 setIndex = 0; setIndex < _frameSlotsCount; ++setIndex )
        {
            FrameSlots& frameSlots = _arrFrameSlots[setIndex];
            while ( static_cast<uint32>( frameSlots._listSlot.size() ) < needed )
            {
                if ( appendChunk( pDevice, frameSlots ) == false )
                {
                    SW_LOG_ERROR_ONCE_ID( "PassConstantRing.CouldNotGrow", "Could not add a %#-byte pass constant chunk (have %# slots, need %#)", kChunkBytes,
                                          static_cast<uint32>( frameSlots._listSlot.size() ), needed );
                    break;
                }
            }
        }
    }

    bool PassConstantRing::getSeedSlot( Slot& outSlot ) const
    {
        const vector<Slot>& listSlot = _arrFrameSlots[_currentFrameSlots]._listSlot;
        if ( listSlot.empty() )
            return false;
        outSlot = listSlot[0];
        return true;
    }
} // namespace sw
