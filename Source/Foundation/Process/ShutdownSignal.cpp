#include "pch.h"

#include "Foundation/Process/ShutdownSignal.h"

namespace sw
{
    static_assert( std::atomic<uint8>::is_always_lock_free, "ShutdownSignal is written from signal handlers - it needs a lock-free atomic" );
    static_assert( std::atomic<uint32>::is_always_lock_free, "ShutdownSignal counts interrupts in signal handlers - it needs a lock-free atomic" );

    atomic<uint8>  ShutdownSignal::_s_requestedCause{ static_cast<uint8>( ShutdownCause::None ) };
    atomic<bool>   ShutdownSignal::_s_bInstalled{ false };
    atomic<uint32> ShutdownSignal::_s_interruptCount{ 0 };

    bool ShutdownSignal::tryBeginInstall()
    {
        if ( _s_bInstalled.exchange( true, std::memory_order_acq_rel ) )
            return false;
        _s_interruptCount.store( 0, std::memory_order_relaxed );
        return true;
    }

    bool ShutdownSignal::endInstall()
    {
        return _s_bInstalled.exchange( false, std::memory_order_acq_rel );
    }

    uint32 ShutdownSignal::countInterrupt()
    {
        return _s_interruptCount.fetch_add( 1, std::memory_order_relaxed );
    }

    void ShutdownSignal::request( ShutdownCause cause )
    {
        uint8 expected = static_cast<uint8>( ShutdownCause::None );
        (void)_s_requestedCause.compare_exchange_strong( expected, static_cast<uint8>( cause ), std::memory_order_acq_rel, std::memory_order_acquire );
    }

    ShutdownCause ShutdownSignal::getRequestedCause()
    {
        return static_cast<ShutdownCause>( _s_requestedCause.load( std::memory_order_acquire ) );
    }
} // namespace sw
