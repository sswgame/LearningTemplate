#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Transfer/RHIStagingBudget.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    RHIStagingBudget::RHIStagingBudget()
        : _inFlightBytes{ 0 }
        , _budgetBytes{ 0 }
        , _reservation{}
    {
    }

    void RHIStagingBudget::initialize( uint64 budgetBytes, Duration wholeReservation )
    {
        SW_ASSERT( budgetBytes > 0 );
        _inFlightBytes.store( 0, std::memory_order_release );
        _budgetBytes = budgetBytes;
        _reservation.initialize( wholeReservation );
    }

    bool RHIStagingBudget::tryReserve( uint64 requestBytes, MonotonicNanoseconds now, uint64& outReservedBytes )
    {
        outReservedBytes           = 0;
        const uint64 reservedBytes = MathUtil::min( requestBytes, _budgetBytes );
        const bool   bWhole        = reservedBytes == _budgetBytes;

        if ( bWhole == false && _reservation.isBlocking( now ) )
            return false; // 예산을 통째로 잡아야 하는 요청이 기다린다 — 자리가 있어도 작은 요청은 받지 않아 복사 중인 것이 비게 한다

        uint64 inFlightBytes = _inFlightBytes.load( std::memory_order_acquire );
        while ( reservedBytes <= _budgetBytes - inFlightBytes )
        {
            if ( _inFlightBytes.compare_exchange_weak( inFlightBytes, inFlightBytes + reservedBytes, std::memory_order_acq_rel, std::memory_order_acquire ) )
            {
                if ( bWhole )
                    _reservation.clear(); // 기다리던 큰 요청이 들어왔다
                outReservedBytes = reservedBytes;
                return true;
            }
        }
        if ( bWhole )
            _reservation.arm( now );
        return false;
    }

    void RHIStagingBudget::release( uint64 reservedBytes )
    {
        [[maybe_unused]] const uint64 inFlightBefore = _inFlightBytes.fetch_sub( reservedBytes, std::memory_order_acq_rel );
        SW_ASSERT( reservedBytes <= inFlightBefore );
    }
} // namespace sw
