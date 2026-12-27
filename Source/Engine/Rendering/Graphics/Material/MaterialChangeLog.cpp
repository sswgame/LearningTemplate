#include "pch.h"

#include "Engine/Rendering/Graphics/Material/MaterialChangeLog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/Futex.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"

namespace sw
{
    MaterialChangeLog::MaterialChangeLog()
        : _generation{ 1 }
    {
        ScopedLock<SpinLock> guard( _lock );
        _listEntry.resize( kCapacity );
    }

    void MaterialChangeLog::record( const void* pOwner )
    {
        ScopedLock<SpinLock> guard( _lock );
        const uint64         generation    = _generation.load( std::memory_order_relaxed ) + 1u;
        _listEntry[generation % kCapacity] = Entry{ generation, pOwner };
        _generation.store( generation, std::memory_order_release ); // 칸을 쓴 뒤에 세대를 낸다 — 세대를 본 쪽은 그 칸까지 읽을 수 있다
    }

    bool MaterialChangeLog::collectChangedOwners( uint64 sinceGeneration, uint64 untilGeneration, vector<const void*>& outListOwner ) const
    {
        outListOwner.clear();
        if ( untilGeneration <= sinceGeneration )
            return true;
        if ( untilGeneration - sinceGeneration > kCapacity )
            return false; // 고리가 넘쳤다 — 앞 칸은 이미 덮였다
        {
            ScopedLock<SpinLock> guard( _lock );
            for ( uint64 generation = sinceGeneration + 1u; generation <= untilGeneration; ++generation )
            {
                const Entry& entry = _listEntry[generation % kCapacity];
                if ( entry._generation != generation || entry._pOwner == nullptr )
                    return false; // 덮인 칸이거나 "모두" 변경이다
                outListOwner.push_back( entry._pOwner );
            }
        }
        VectorUtil::sortUnique( outListOwner );
        return true;
    }

    void MaterialPendingLoadTracker::track( void* pOwner, PollFunction poll )
    {
        SW_ASSERT( pOwner != nullptr && poll != nullptr );
        ScopedLock<SpinLock> guard( _lock );
        for ( const Entry& entry : _listEntry )
        {
            if ( entry._pOwner == pOwner )
                return;
        }
        _listEntry.push_back( Entry{ pOwner, poll } );
    }

    void MaterialPendingLoadTracker::untrack( const void* pOwner )
    {
        for ( ;; )
        {
            uint32 pollEndCount = 0;
            {
                ScopedLock<SpinLock> guard( _lock );
                VectorUtil::removeIf( _listEntry, [pOwner]( const Entry& entry )
                { return entry._pOwner == pOwner; } );
                if ( _pPolling != pOwner )
                    return;
                pollEndCount = _pollEndCount.load( std::memory_order_acquire );
            }
            // 목록에서는 뺐다. 다른 스레드가 이 주인을 묻는 중이라 끝날 때까지 잔다(카운터가 이미 올랐으면 바로 깬다).
            Futex::wait( _pollEndCount, pollEndCount );
        }
    }

    uint32 MaterialPendingLoadTracker::pollAll( MaterialChangeLog& log )
    {
        // 대기 항목마다 목록을 선형으로 찾아 O(N^2) 다. 로드 중 N 이 큰 프레임의 시간은 이 구간으로 잰다.
        SW_PROFILE_SCOPE( "GT.MaterialPendingLoadTracker" );
        vector<Entry> listEntry;
        {
            ScopedLock<SpinLock> guard( _lock );
            listEntry = _listEntry;
        }
        uint32 completeCount = 0;
        for ( const Entry& entry : listEntry )
        {
            {
                ScopedLock<SpinLock> guard( _lock );
                SW_ASSERT( _pPolling == nullptr ); // 묻는 스레드는 하나다
                // 사본을 뜬 뒤 `untrack` 된 주인은 이미 사라졌을 수 있다. 목록에 남은 주인만 묻는다.
                if ( VectorUtil::containsBy<&Entry::_pOwner>( _listEntry, entry._pOwner ) == false )
                    continue;
                _pPolling = entry._pOwner;
            }
            const PollResult result   = entry._poll( entry._pOwner );
            bool             bRemoved = false;
            {
                ScopedLock<SpinLock> guard( _lock );
                _pPolling = nullptr;
                _pollEndCount.fetch_add( 1u, std::memory_order_release );
                if ( result == PollResult::Complete )
                    bRemoved = VectorUtil::extractBy<&Entry::_pOwner>( _listEntry, entry._pOwner ).has_value();
            }
            Futex::wakeAll( _pollEndCount );
            // 기록은 주소만 적는다(주인을 읽지 않는다). 잠금 밖에서 적어 두 잠금이 겹치지 않는다.
            if ( bRemoved )
            {
                log.record( entry._pOwner );
                ++completeCount;
            }
        }
        return completeCount;
    }

    uint32 MaterialPendingLoadTracker::getTrackedCount() const
    {
        ScopedLock<SpinLock> guard( _lock );
        return static_cast<uint32>( _listEntry.size() );
    }
} // namespace sw
