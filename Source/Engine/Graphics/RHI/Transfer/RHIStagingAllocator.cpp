#include "pch.h"

#include "Engine/Graphics/RHI/Transfer/RHIStagingAllocator.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Graphics/RHI/Transfer/RHITransferSerials.h"

namespace sw
{
    RHIStagingSpan::RHIStagingSpan( RHIStagingAllocator& allocator, uint32 generation, uint64 offsetBytes, uint64 sizeBytes, bool bSolo )
        : _pAllocator{ &allocator }
        , _offsetBytes{ offsetBytes }
        , _sizeBytes{ sizeBytes }
        , _generation{ generation }
        , _bSolo{ bSolo ? SW_TRUE : SW_FALSE }
    {
    }

    RHIStagingSpan::~RHIStagingSpan()
    {
        if ( _pAllocator != nullptr )
            _pAllocator->free( std::move( *this ) );
    }

    RHIStagingSpan::RHIStagingSpan( RHIStagingSpan&& other ) noexcept
        : _pAllocator{ other._pAllocator }
        , _offsetBytes{ other._offsetBytes }
        , _sizeBytes{ other._sizeBytes }
        , _generation{ other._generation }
        , _bSolo{ other._bSolo }
    {
        other.release();
    }

    RHIStagingSpan& RHIStagingSpan::operator=( RHIStagingSpan&& other ) noexcept
    {
        if ( this == &other )
            return *this;
        if ( _pAllocator != nullptr )
            _pAllocator->free( std::move( *this ) );
        _pAllocator  = other._pAllocator;
        _offsetBytes = other._offsetBytes;
        _sizeBytes   = other._sizeBytes;
        _generation  = other._generation;
        _bSolo       = other._bSolo;
        other.release();
        return *this;
    }

    void RHIStagingSpan::release()
    {
        _pAllocator  = nullptr;
        _offsetBytes = 0;
        _sizeBytes   = 0;
        _generation  = 0;
        _bSolo       = SW_FALSE;
    }

    RHIStagingAllocator::RHIStagingAllocator()
        : _mutex{}
        , _slots{}
        , _capacityBytes{ 0 }
        , _alignmentBytes{ 1 }
        , _soloMaxBytes{ 0 }
        , _soloSizeBytes{ 0 }
        , _soloSerial{ 0 }
        , _soloReservationMicroseconds{ 0 }
        , _soloReservedUntilMicroseconds{ 0 }
        , _liveCount{ 0 }
        , _generation{ 1 }
    {
    }

    void RHIStagingAllocator::initialize( uint64 capacityBytes, uint64 alignmentBytes, uint64 soloMaxBytes, int64 soloReservationMicroseconds )
    {
        SW_ASSERT( MathUtil::isPowerOfTwo( alignmentBytes ) );
        SW_ASSERT( soloReservationMicroseconds >= 0 );
        const uint64 slotCount = capacityBytes / alignmentBytes;
        SW_ASSERT( slotCount < SpanAllocator::kInvalidOffset );
        ScopedLock<mutex> lock{ _mutex };
        _slots.reset( static_cast<uint32>( slotCount ) );
        _capacityBytes                 = slotCount * alignmentBytes;
        _alignmentBytes                = alignmentBytes;
        _soloMaxBytes                  = soloMaxBytes;
        _soloSizeBytes                 = 0;
        _soloSerial                    = 0;
        _soloReservationMicroseconds   = soloReservationMicroseconds;
        _soloReservedUntilMicroseconds = 0;
        _liveCount                     = 0;
        ++_generation;
    }

    void RHIStagingAllocator::shutdown()
    {
        ScopedLock<mutex> lock{ _mutex };
        _slots.reset( 0 );
        _capacityBytes                 = 0;
        _soloMaxBytes                  = 0;
        _soloSizeBytes                 = 0;
        _soloSerial                    = 0;
        _soloReservedUntilMicroseconds = 0;
        _liveCount                     = 0;
        ++_generation;
    }

    RHIStagingAllocateResult RHIStagingAllocator::allocate( uint64 sizeBytes, uint64 completedSerial, RHIStagingSpan& outSpan )
    {
        outSpan = RHIStagingSpan{};
        ScopedLock<mutex> lock{ _mutex };
        const bool        bSolo     = sizeBytes > _capacityBytes;
        const bool        bTooLarge = sizeBytes == 0 || ( bSolo && sizeBytes > _soloMaxBytes );
        if ( bTooLarge )
            return RHIStagingAllocateResult::TooLarge;

        freeCompletedLocked( completedSerial );
        if ( _soloSizeBytes != 0 )
            return RHIStagingAllocateResult::Full; // 단독 구간이 살아 있는 동안은 아무것도 받지 않는다 — 메모리 최고점이 max(링, 한 장)이다

        if ( bSolo )
        {
            if ( _liveCount != 0 )
            {
                // 링이 비기를 기다린다. 예약이 링 요청을 막아 링이 비게 하고, 다시 올 때마다 연장된다.
                if ( _soloReservationMicroseconds > 0 )
                    _soloReservedUntilMicroseconds = MonotonicClock::nowMicroseconds() + _soloReservationMicroseconds;
                return RHIStagingAllocateResult::Full;
            }
            _soloSizeBytes                 = sizeBytes;
            _soloSerial                    = 0;
            _soloReservedUntilMicroseconds = 0;
            ++_liveCount;
            outSpan = RHIStagingSpan{ *this, _generation, 0, sizeBytes, true };
            return RHIStagingAllocateResult::Allocated;
        }

        if ( _soloReservedUntilMicroseconds != 0 )
        {
            if ( MonotonicClock::nowMicroseconds() < _soloReservedUntilMicroseconds )
                return RHIStagingAllocateResult::Full;
            _soloReservedUntilMicroseconds = 0; // 단독 요청이 다시 오지 않았다(포기) — 링 요청을 다시 받는다
        }
        const uint32 slot = _slots.allocate( toSlotCount( sizeBytes ) );
        if ( slot == SpanAllocator::kInvalidOffset )
            return RHIStagingAllocateResult::Full;

        ++_liveCount;
        outSpan = RHIStagingSpan{ *this, _generation, static_cast<uint64>( slot ) * _alignmentBytes, sizeBytes, false };
        return RHIStagingAllocateResult::Allocated;
    }

    void RHIStagingAllocator::markSubmitted( RHIStagingSpan&& span, uint64 serial )
    {
        SW_ASSERT( serial != 0 );
        SW_ASSERT( span._pAllocator == this && span._sizeBytes != 0 );
        ScopedLock<mutex> lock{ _mutex };
        if ( isCurrentLocked( span ) == false )
        {
            span.release();
            return;
        }
        if ( span._bSolo != SW_FALSE )
        {
            SW_ASSERT( _soloSizeBytes == span._sizeBytes && _soloSerial == 0 );
            _soloSerial = serial;
        }
        else
        {
            _slots.freeDeferred( static_cast<uint32>( span._offsetBytes / _alignmentBytes ), toSlotCount( span._sizeBytes ), serial );
        }
        span.release();
    }

    void RHIStagingAllocator::free( RHIStagingSpan&& span )
    {
        SW_ASSERT( span._pAllocator == this && span._sizeBytes != 0 );
        ScopedLock<mutex> lock{ _mutex };
        if ( isCurrentLocked( span ) == false )
        {
            span.release();
            return;
        }
        if ( span._bSolo != SW_FALSE )
        {
            SW_ASSERT( _soloSizeBytes == span._sizeBytes && _soloSerial == 0 );
            if ( _soloSizeBytes != 0 )
                releaseSoloLocked();
            span.release();
            return;
        }
        const uint32 allocatedBefore = _slots.getAllocatedCount();
        _slots.free( static_cast<uint32>( span._offsetBytes / _alignmentBytes ), toSlotCount( span._sizeBytes ) );
        // SpanAllocator 가 이중 반납 · 범위 밖을 단언하고 무시한다 — 그때는 산 구간 수도 그대로 둔다.
        if ( _slots.getAllocatedCount() != allocatedBefore )
            --_liveCount;
        span.release();
    }

    void RHIStagingAllocator::freeCompleted( uint64 completedSerial )
    {
        ScopedLock<mutex> lock{ _mutex };
        freeCompletedLocked( completedSerial );
    }

    uint64 RHIStagingAllocator::getCapacityBytes() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _capacityBytes;
    }

    uint64 RHIStagingAllocator::getSoloMaxBytes() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _soloMaxBytes;
    }

    uint32 RHIStagingAllocator::getLiveCount() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _liveCount;
    }

    bool RHIStagingAllocator::hasLiveSolo() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _soloSizeBytes != 0;
    }

    uint32 RHIStagingAllocator::toSlotCount( uint64 sizeBytes ) const
    {
        return static_cast<uint32>( MathUtil::align( sizeBytes, _alignmentBytes ) / _alignmentBytes );
    }

    void RHIStagingAllocator::freeCompletedLocked( uint64 completedSerial )
    {
        const uint32 deferredBefore = _slots.getDeferredSpanCount();
        _slots.retireDeferred( completedSerial );
        _liveCount -= deferredBefore - _slots.getDeferredSpanCount();
        const bool bSoloCompleted = _soloSerial != 0 && _soloSerial <= completedSerial;
        if ( bSoloCompleted )
            releaseSoloLocked();
    }

    bool RHIStagingAllocator::isCurrentLocked( const RHIStagingSpan& span ) const
    {
        return span._generation == _generation;
    }

    void RHIStagingAllocator::releaseSoloLocked()
    {
        _soloSizeBytes = 0;
        _soloSerial    = 0;
        --_liveCount;
    }

    RHISubmitResult RHIStagingAllocator::completeAllocation( RHIStagingAllocator& tracker, const RHITransferSerials& serials, RHIStagingAllocateResult result, uint64 sizeBytes,
                                                             const utf8* pBackend, const utf8* pCaller, RHIStagingSpan& span )
    {
        // 잃은 장치면 워터마크가 멈춰 링이 다시 비지 않는다 — Full 도 Busy 가 아니라 Rejected 다(계약 2).
        const RHISubmitResult submitResult = serials.classifyStagingAllocation( result );
        if ( submitResult != RHISubmitResult::Rejected )
            return submitResult;
        if ( result == RHIStagingAllocateResult::Allocated )
            tracker.free( std::move( span ) );
        if ( result == RHIStagingAllocateResult::TooLarge )
        {
            SW_LOG_ERROR_ID( "RHIStagingAllocator.BytesExceedByteStaging", "%#: %# bytes exceed the %#-byte %# staging ring and the %#-byte single transfer limit; raise _rhi._stagingSingleMaxMegabytes to transfer it", pCaller,
                             sizeBytes, tracker.getCapacityBytes(), pBackend, tracker.getSoloMaxBytes() );
        }
        else
        {
            SW_LOG_ERROR_ID( "RHIStagingAllocator.DeviceLostStagingRing", "%#: the %# device is lost; the staging ring no longer drains and the transfer is rejected", pCaller, pBackend );
        }
        return RHISubmitResult::Rejected;
    }

    RHISubmitResult RHIStagingAllocator::rejectSoloBufferFailure( RHIStagingAllocator& tracker, RHIStagingSpan& span, const utf8* pBackend, const utf8* pCaller )
    {
        const uint64 sizeBytes = span.getSizeBytes();
        tracker.free( std::move( span ) );
        SW_LOG_ERROR_ID( "RHIStagingAllocator.ByteSingleTransferBuffer", "%#: a %#-byte %# single transfer buffer could not be created; the transfer is rejected", pCaller, sizeBytes, pBackend );
        return RHISubmitResult::Rejected;
    }
} // namespace sw
