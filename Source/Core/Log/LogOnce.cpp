#include "pch.h"

#include "Core/Log/LogOnce.h"

#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_set.h"

namespace sw
{
    bool OnceKeySet::tryClaim( const uint64 key )
    {
        {
            ScopedSharedLock<shared_mutex> lock{ _mutex };
            if ( _uniqueClaimed.find( key ) != _uniqueClaimed.end() )
                return false;
        }
        ScopedLock<shared_mutex> lock{ _mutex };
        return _uniqueClaimed.insert( key ).second; // 두 잠금 사이에 다른 스레드가 넣었으면 여기서 진다
    }

    void OnceKeySet::clear()
    {
        ScopedLock<shared_mutex> lock{ _mutex };
        _uniqueClaimed.clear();
    }

    size_t OnceKeySet::getCount() const
    {
        ScopedSharedLock<shared_mutex> lock{ _mutex };
        return _uniqueClaimed.size();
    }
} // namespace sw

namespace sw
{
    bool LogOnceClaims::tryClaim( LogOnceKind kind, uint64 key )
    {
        const size_t kindIndex = static_cast<size_t>( kind );
        SW_ASSERT( kindIndex < kKindCount );
        return _arrClaimed[kindIndex].tryClaim( key );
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

    void LogOnce::clearClaims()
    {
        ILogBackend* const   pBackend = Logger::getGlobalBackend();
        LogOnceClaims* const pClaims  = pBackend != nullptr ? pBackend->findOnceClaims() : nullptr;
        if ( pClaims != nullptr )
            pClaims->clear();
    }
} // namespace sw
