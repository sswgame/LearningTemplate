#include "pch.h"

#include "Foundation/Process/ShutdownSignal.h"

namespace sw
{
    static_assert( std::atomic<ShutdownCause>::is_always_lock_free, "ShutdownSignal is written from signal handlers - it needs a lock-free atomic" );
    static_assert( std::atomic<uint32>::is_always_lock_free, "ShutdownSignal counts interrupts in signal handlers - it needs a lock-free atomic" );

    atomic<ShutdownCause> ShutdownSignal::s_requestedCause{ ShutdownCause::None };
    atomic<bool>          ShutdownSignal::s_bInstalled{ false };
    atomic<uint32>        ShutdownSignal::s_interruptCount{ 0 };

    bool ShutdownSignal::tryBeginInstall()
    {
        if ( s_bInstalled.exchange( true, std::memory_order_acq_rel ) )
            return false;
        s_interruptCount.store( 0, std::memory_order_relaxed );
        return true;
    }

    bool ShutdownSignal::endInstall()
    {
        return s_bInstalled.exchange( false, std::memory_order_acq_rel );
    }

    uint32 ShutdownSignal::recordInterrupt()
    {
        return s_interruptCount.fetch_add( 1, std::memory_order_relaxed );
    }

    void ShutdownSignal::request( ShutdownCause cause )
    {
        ShutdownCause expected = ShutdownCause::None;
        (void)s_requestedCause.compare_exchange_strong( expected, cause, std::memory_order_acq_rel, std::memory_order_acquire );
    }

    ShutdownCause ShutdownSignal::getRequestedCause()
    {
        return s_requestedCause.load( std::memory_order_acquire );
    }
} // namespace sw
