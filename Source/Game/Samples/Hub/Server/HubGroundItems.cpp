#include "pch.h"

#include "Game/Samples/Hub/Server/HubGroundItems.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/PickupComponent.h"

namespace sw
{
    HubGroundItems::HubGroundItems()
        : _listEntry{}
        , _pManager{ nullptr }
        , _bChanged{ SW_FALSE }
    {
    }

    bool HubGroundItems::isOnGround( const PickupComponent& pickup )
    {
        const bool bDropped = pickup.getSpawnPrefab().empty() == false && pickup.getItem().isEmpty() == false;
        return bDropped && pickup.getOwner().isDestroyed() == false;
    }

    void HubGroundItems::removeAll()
    {
        _listEntry.clear();
        _bChanged = SW_FALSE;
        vector<GameObjectHandle> listDropped; // 순회 중에 지우지 않는다
        for ( const PickupComponent* const pPickup : _pManager->getComponentRegistry().getAll<PickupComponent>() )
        {
            if ( isOnGround( *pPickup ) )
                listDropped.push_back( pPickup->getOwner().getHandle() );
        }
        _pManager->destroyGameObjects( listDropped );
    }

    void HubGroundItems::spawnAll( const HubGroundRecord& record )
    {
        for ( const HubGroundItem& item : record._listItem )
        {
            const GameObject* const pObject = spawnItem( item );
            if ( pObject == nullptr )
                SW_LOG_ERROR_ID( "Hub.GroundItemNotSpawned", "[Hub] 바닥의 아이템(프리팹 '%#')을 다시 세우지 못했다 - 수명까지 레코드에만 남는다", item._prefabPath.c_str() );
            _listEntry.push_back( Entry{ item, pObject != nullptr ? pObject->getObjectID() : 0 } );
        }
    }

    GameObject* HubGroundItems::spawnItem( const HubGroundItem& item ) const
    {
        GameObject* const pObject = PrefabCache::spawnInScene( *_pManager, item._prefabPath, SpawnLifetime::Persistent, PickupComponent::kSpawnedName );
        PickupComponent*  pPickup = pObject != nullptr ? pObject->getComponent<PickupComponent>() : nullptr;
        SceneComponent*   pRoot   = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
        if ( pPickup != nullptr && pRoot != nullptr )
        {
            vector<uint8> bytes = item._state;
            ComponentStateCodec::restoreComponent( *pPickup, std::move( bytes ) );
            pRoot->setWorldPosition( _pManager->getWorldOrigin().toLocal( item._position ) );
            if ( isOnGround( *pPickup ) )
                return pObject;
        }
        _pManager->destroyGameObject( pObject );
        return nullptr;
    }

    void HubGroundItems::drop( string_view prefabPath, const ItemStack& item, const AbsolutePosition& position )
    {
        InventorySlot slot;
        slot._itemID = item._item.key();
        slot._count  = item._count;
        (void)PickupComponent::spawn( *_pManager, prefabPath, slot, _pManager->getWorldOrigin().toLocal( position ) );
    }

    void HubGroundItems::removeExpired( UnixMilliseconds now, Duration lifetime, int32 maxCount )
    {
        // 목록은 놓인 차례라 앞에서부터 센다
        const int32 excessCount = static_cast<int32>( _listEntry.size() ) - maxCount;
        int32       index       = 0;
        VectorUtil::removeIf( _listEntry, [&]( const Entry& entry )
        {
            const bool bExcess  = index++ < excessCount;
            const bool bExpired = lifetime <= now - entry._item._dropped;
            if ( bExcess == false && bExpired == false )
                return false;
            _pManager->destroyGameObject( _pManager->findGameObjectByID( entry._objectID ) );
            _bChanged = SW_TRUE;
            return true;
        } );
    }

    bool HubGroundItems::collectChanges( UnixMilliseconds now )
    {
        const size_t removedCount = VectorUtil::removeIf( _listEntry, [this]( const Entry& entry )
        {
            const GameObject* const pObject = _pManager->findGameObjectByID( entry._objectID );
            const bool              bGone   = pObject == nullptr || pObject->isDestroyed();
            return entry._objectID != 0 && bGone;
        } );
        bool         bChanged     = _bChanged == SW_TRUE || removedCount > 0;
        _bChanged                 = SW_FALSE;
        for ( const PickupComponent* const pPickup : _pManager->getComponentRegistry().getAll<PickupComponent>() )
        {
            const GameObject&     object = pPickup->getOwner();
            const SceneComponent* pRoot  = object.getPrimarySceneComponent();
            const bool            bKnown = VectorUtil::findBy<&Entry::_objectID>( _listEntry, object.getObjectID() ) != nullptr;
            const bool            bNew   = bKnown == false && isOnGround( *pPickup );
            if ( bNew == false || pRoot == nullptr )
                continue;
            Entry entry;
            entry._objectID         = object.getObjectID();
            entry._item._position   = _pManager->getWorldOrigin().toAbsolute( pRoot->getWorldPosition() );
            entry._item._prefabPath = pPickup->getSpawnPrefab();
            entry._item._dropped    = now;
            if ( StateIO::writeBytes( *pPickup, entry._item._state ) == false )
                SW_LOG_ERROR_ID( "Hub.GroundItemNotWritten", "[Hub] 바닥의 '%#' 을 저장 바이트로 쓰지 못했다 - 서버를 다시 띄우면 남지 않는다", object.getName().c_str() );
            _listEntry.push_back( std::move( entry ) );
            bChanged = true;
        }
        return bChanged;
    }

    HubGroundRecord HubGroundItems::makeRecord() const
    {
        HubGroundRecord record;
        record._listItem.reserve( _listEntry.size() );
        for ( const Entry& entry : _listEntry )
        {
            record._listItem.push_back( entry._item );
        }
        return record;
    }
} // namespace sw
