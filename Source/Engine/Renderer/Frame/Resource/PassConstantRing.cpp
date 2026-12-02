#include "pch.h"

#include "Engine/Renderer/Frame/Resource/PassConstantRing.h"

#include "Core/Log/LogOnce.h"

#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/RHI/RHIBufferDesc.h"

namespace sw
{
    PassConstantRing::PassConstantRing()
        : _arrFrameSlots{}
        , _frameSlotsCount{ 1 }
        , _currentFrameSlots{ 0 }
        , _cursor{ 0 }
        , _highWater{ 0 }
        , _bExhaustedLogged{ SW_FALSE }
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
        // 0번은 프레임 시드 전용이라 패스에는 1번부터 나눠 준다.
        _cursor.store( 1, std::memory_order_relaxed );
        _bExhaustedLogged.store( SW_FALSE );
        _viewTable.reset();
        _frameTable.reset();
    }

    bool PassConstantRing::acquire( Slot& outSlot )
    {
        // 분배는 아래 atomic 커서가 하므로 락이 필요 없다. 다만 const 로 읽어야 한다. 비-const 접근은
        // "쓰기"로 취급되어, 서로 다른 슬롯을 읽기만 하는 드로우 둘도 레이스로 잡힌다.
        const vector<Slot>& listSlot = _arrFrameSlots[_currentFrameSlots]._listSlot;
        if ( listSlot.empty() )
            return false;

        const uint32 ticket = _cursor.fetch_add( 1, std::memory_order_relaxed );

        // 다음 프레임 용량 산정용 최댓값. 단조 증가라 한 번 커진 용량은 줄지 않는다.
        uint32 previousHigh = _highWater.load( std::memory_order_relaxed );
        while ( previousHigh < ticket + 1 &&
                _highWater.compare_exchange_weak( previousHigh, ticket + 1, std::memory_order_relaxed, std::memory_order_relaxed ) == false )
        {
        }

        if ( ticket >= static_cast<uint32>( listSlot.size() ) )
        {
            // 슬롯이 모자라면 빌려주지 않는다. 앞 슬롯을 공유하면 그 프레임의 배치 상수가 조용히 섞인다. 부르는 쪽은 그 패스 · 타일을 그리지 않는다.
            // 병렬 기록 중이라 여기서 늘릴 수 없다. 다음 프레임은 _highWater 로 덩어리를 더 붙인다(ensurePassCbCapacityForFrame).
            // 오류는 프레임당 한 번만 남긴다. 드로우마다 찍으면 로그가 잠긴다.
            if ( _bExhaustedLogged.exchange( SW_TRUE ) == SW_FALSE )
            {
                SW_LOG_ERROR_ID( "PassConstantRing.OutConstantBufferSlots", "Out of constant buffer slots (%#) - the remaining passes of this frame that need a slot are not drawn; the next frame grows the ring",
                                 static_cast<uint32>( listSlot.size() ) );
            }
            return false;
        }
        outSlot = listSlot[ticket];
        return true;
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
