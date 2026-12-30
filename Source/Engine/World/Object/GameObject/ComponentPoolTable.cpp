#include "pch.h"

#include "Engine/World/Object/GameObject/ComponentPoolTable.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    ComponentPoolEntry* ComponentPoolTable::getOrCreate( const TypeInfo* pTypeInfo, size_t typeSize, size_t alignment )
    {
        if ( pTypeInfo == nullptr || pTypeInfo->_fullyQualifiedName.empty() )
            return nullptr;
        auto iter = _mapEntry.find( pTypeInfo->_fullyQualifiedName );
        if ( iter != _mapEntry.end() )
            return iter->second.get();

        unique_ptr<ComponentPoolEntry> pNewEntry  = make_unique<ComponentPoolEntry>( typeSize, alignment );
        ComponentPoolEntry*            pRaw       = pNewEntry.get();
        _mapEntry[pTypeInfo->_fullyQualifiedName] = std::move( pNewEntry );
        _listEntry.push_back( pRaw );
        return pRaw;
    }

    void ComponentPoolTable::addToBucket( Component* pComp )
    {
        ComponentPoolEntry* pEntry = pComp->_pPoolEntry;
        SW_ASSERT( pEntry != nullptr && pComp->_poolEntrySlot == Component::kNotInPoolEntry );
        if ( pEntry->_listComponent.empty() )
            pEntry->_pType = pComp->_pTypeInfo;
        pComp->_poolEntrySlot = static_cast<uint32>( pEntry->_listComponent.size() );
        pEntry->_listComponent.push_back( pComp );
    }

    void ComponentPoolTable::removeFromBucket( Component* pComp )
    {
        ComponentPoolEntry* pEntry     = pComp->_pPoolEntry;
        vector<Component*>& listBucket = pEntry->_listComponent;
        const uint32        slot       = pComp->_poolEntrySlot;
        SW_ASSERT( slot < listBucket.size() && listBucket[slot] == pComp );
        Component* pBack      = listBucket.back();
        listBucket[slot]      = pBack;
        pBack->_poolEntrySlot = slot;
        pComp->_poolEntrySlot = Component::kNotInPoolEntry;
        listBucket.pop_back();
        // 비면 타입 포인터를 놓는다(묘비). 모듈 언로드 뒤에 남은 버킷이 해제된 `TypeInfo` 를 가리키지 않는다.
        if ( listBucket.empty() )
            pEntry->_pType = nullptr;
    }

    void ComponentPoolTable::clearPools()
    {
        for ( ComponentPoolEntry* pEntry : _listEntry )
        {
            // 오브젝트 소멸이 컴포넌트마다 `destroyComponentInstance` 를 지나 버킷을 비웠어야 한다. 남았으면 풀을 비우는 순간 매달린 포인터가 된다.
            SW_ASSERT( pEntry->_listComponent.empty() && pEntry->_pType == nullptr );
            pEntry->_pool.clear();
        }
    }

#if defined( SW_DO_CHECKS )
    void ComponentPoolTable::appendPoolUsage( vector<ObjectPoolUsage>& outListUsage ) const
    {
        for ( const auto& [name, pEntry] : _mapEntry )
        {
            const PoolAllocator::Usage usage = pEntry->_pool.getUsage();
            outListUsage.push_back( ObjectPoolUsage{ name.c_str(), usage._usedBlockCount, usage._capacityBlockCount, uint64{ usage._capacityBlockCount } * usage._blockSize, 0 } );
        }
    }
#endif
} // namespace sw
