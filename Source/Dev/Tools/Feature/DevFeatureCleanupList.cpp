#include "pch.h"

#include "Dev/Tools/Feature/DevFeatureCleanupList.h"

namespace sw
{
    void DevFeatureCleanupList::addCleanup( Subscription subscription )
    {
        if ( subscription.isActive() == false )
            return;
        _heldList.push_back( CleanupEntry{ std::move( subscription ), Delegate<void()>{} } );
    }

    void DevFeatureCleanupList::addCleanup( Delegate<void()> cleanup )
    {
        SW_ASSERT( cleanup.isBound() );
        _heldList.push_back( CleanupEntry{ Subscription{}, std::move( cleanup ) } );
    }

    void DevFeatureCleanupList::release()
    {
        // 하나씩 꺼내 푼다 — 되돌릴 일이 이 묶음을 다시 건드려도 목록이 흔들리지 않는다.
        while ( _heldList.empty() == false )
        {
            CleanupEntry held = std::move( _heldList.back() );
            _heldList.pop_back();
            if ( held._cleanup.isBound() )
                held._cleanup();
            held._subscription.reset();
        }
    }
} // namespace sw
