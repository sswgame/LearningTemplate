#include "pch.h"

#include "Engine/World/Object/GameObject/ObjectIDTable.h"

namespace sw
{
    void ObjectIDTable::insert( uint64 objectID, GameObject* pObject )
    {
        atomic<GameObject*>* pSlot         = _listSlot.getOrCreate( objectID & ( kSlotCount - 1 ) );
        const GameObject*    pOccupant     = pSlot != nullptr ? pSlot->load( std::memory_order_relaxed ) : nullptr;
        const bool           bTakenByOther = pOccupant != nullptr && pOccupant != pObject;
        if ( pSlot == nullptr || bTakenByOther )
        {
            _mapOverflow.insert_or_assign( objectID, pObject );
            _overflowCount.store( static_cast<uint32>( _mapOverflow.size() ), std::memory_order_release );
            return;
        }
        // 칸을 발행하기 전에 적는다. 읽는 쪽은 칸을 acquire 로 읽은 뒤 이것을 보므로, 감긴 id 의 오브젝트를 보는 쪽은 반드시 0 을 본다.
        if ( objectID >= kSlotCount )
            _compareFromKey.store( 0, std::memory_order_relaxed );
        pSlot->store( pObject, std::memory_order_release );
    }

    void ObjectIDTable::erase( uint64 objectID, const GameObject* pObject )
    {
        atomic<GameObject*>* pSlot = _listSlot.find( objectID & ( kSlotCount - 1 ) ); // 빼는 길이라 청크를 새로 만들지 않는다
        if ( pSlot != nullptr && pSlot->load( std::memory_order_relaxed ) == pObject )
        {
            pSlot->store( nullptr, std::memory_order_release );
            return;
        }
        _mapOverflow.erase( objectID );
        _overflowCount.store( static_cast<uint32>( _mapOverflow.size() ), std::memory_order_release );
    }

    GameObject* ObjectIDTable::find( uint64 objectID ) const
    {
        GameObject* pObject = findInSlot( objectID );
        if ( pObject != nullptr )
            return pObject;
        const auto it = _mapOverflow.find( objectID );
        return it != _mapOverflow.end() ? it->second : nullptr;
    }

    void ObjectIDTable::clear()
    {
        _mapOverflow.clear();
        _overflowCount.store( 0, std::memory_order_release );
        _listSlot.forEachElement( []( atomic<GameObject*>& slot )
        { slot.store( nullptr, std::memory_order_release ); } );
        _compareFromKey.store( kSlotCount, std::memory_order_relaxed );
    }
} // namespace sw
