#include "pch.h"

#include "Core/Log/LogOnce.h"

#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_set.h"

namespace sw
{
    bool OnceKeySet::tryClaim( const uint64 key )
    {
        ScopedLock<mutex> lock{ _mutex };
        return _uniqueClaimed.insert( key ).second;
    }

    void OnceKeySet::clear()
    {
        ScopedLock<mutex> lock{ _mutex };
        _uniqueClaimed.clear();
    }

    size_t OnceKeySet::getCount() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _uniqueClaimed.size();
    }
} // namespace sw

namespace sw
{
    bool LogOnceClaims::tryClaim( LogOnceKind kind, uint64 key )
    {
        const size_t kindIndex = static_cast<size_t>( kind );
        SW_ASSERT( kindIndex < kKindCount );
        _arrAttemptCount[kindIndex].fetch_add( 1, std::memory_order_relaxed );
        return _arrClaimed[kindIndex].tryClaim( key );
    }

    uint64 LogOnceClaims::getAttemptCount( LogOnceKind kind ) const
    {
        const size_t kindIndex = static_cast<size_t>( kind );
        SW_ASSERT( kindIndex < kKindCount );
        return _arrAttemptCount[kindIndex].load( std::memory_order_relaxed );
    }

    void LogOnceClaims::clear()
    {
        for ( OnceKeySet& claimed : _arrClaimed )
        {
            claimed.clear();
        }
    }
} // namespace sw

namespace sw
{
    bool LogOnce::tryClaim( LogOnceKind kind, uint64 key )
    {
        ILogBackend* const   pBackend = Logger::getGlobalBackend();
        LogOnceClaims* const pClaims  = pBackend != nullptr ? pBackend->findOnceClaims() : nullptr;
        // 상태를 든 백엔드가 없으면 기억할 곳이 없으니 알림을 막지 않는다.
        return pClaims != nullptr ? pClaims->tryClaim( kind, key ) : true;
    }

    uint64 LogOnce::getAttemptCount( LogOnceKind kind )
    {
        ILogBackend* const         pBackend = Logger::getGlobalBackend();
        const LogOnceClaims* const pClaims  = pBackend != nullptr ? pBackend->findOnceClaims() : nullptr;
        return pClaims != nullptr ? pClaims->getAttemptCount( kind ) : 0u;
    }

    void LogOnce::clearClaims()
    {
        ILogBackend* const   pBackend = Logger::getGlobalBackend();
        LogOnceClaims* const pClaims  = pBackend != nullptr ? pBackend->findOnceClaims() : nullptr;
        if ( pClaims != nullptr )
            pClaims->clear();
    }
} // namespace sw
