#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/PickupComponent.h"

#include "Core/Log/Logger.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/IItemReceiver.h"

#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    namespace
    {
        const StatefulComponentRegistrar<PickupComponent> s_pickupComponentStateRegistration{ "PickupComponent" };
    } // namespace
} // namespace sw

namespace sw
{
    PickupComponent::PickupComponent()
        : TriggerComponent( GameplayAuthority::Local ) // 상자(`ItemBoxComponent`)와 같이 닿은 월드마다 줍는다
        , _bPickUpOnTouch{ SW_FALSE }
    {
    }

    PickupComponent::~PickupComponent() = default;

    void PickupComponent::onBeginPlay()
    {
        TriggerComponent::onBeginPlay();
        if ( _item.isEmpty() && _itemID.empty() == false )
        {
            _item._itemID = _itemID.key();
            _item._count  = _count;
        }
        _usedSubscription = InteractableComponent::listenCompleted<&PickupComponent::handleUsed>( *this ); // 닿아서만 줍는 것은 상호작용이 없다
    }

    void PickupComponent::handleUsed( const GameObject& user )
    {
        (void)giveTo( user ); // 못 주면 giveTo 가 경고를 남기고 그대로 둔다
    }

    void PickupComponent::setItem( const InventorySlot& item )
    {
        _item   = item;
        _itemID = CatalogKey<ItemDef>{ item._itemID }; // 씬 데이터는 id · 수를, 개체 상태까지는 상태 코덱이 싣는다(`serializeState`)
        _count  = item._count;
    }

    void PickupComponent::serializeState( StateIO& io )
    {
        io.reflected( *this );
        io.end();
        const bool bReadOk = io.isReading() && io.isOk();
        if ( bReadOk && _item.isEmpty() == false )
            setItem( _item ); // 빈 조각은 시작 전이다 — 씬 데이터(id · 수)를 그대로 두고 `onBeginPlay` 가 세운다
    }

    bool PickupComponent::onVolumeActivated( const GameObject& activator )
    {
        if ( _bPickUpOnTouch == false || IItemReceiver::findForTarget( activator ) == nullptr )
            return false;
        return giveTo( activator );
    }

    bool PickupComponent::giveTo( const GameObject& target )
    {
        if ( _item.isEmpty() )
            return false;
        IItemReceiver* const pReceiver = IItemReceiver::findForTarget( target );
        if ( pReceiver == nullptr || pReceiver->receiveStack( _item ) != ItemGrantResult::Granted )
        {
            SW_LOG_WARNING_ID( "Pickup.NotGranted", "'%#' could not pick up %# x%# (%#) - it stays", target.getName().c_str(), _item._itemID.c_str(), _item._count,
                               pReceiver == nullptr ? "no bag on it or its controller" : "its bag is full" );
            return false;
        }
        consume();
        return true;
    }

    void PickupComponent::consume()
    {
        SW_LOG_INFO_ID( "Pickup.PickedUp", "Picked up %# x%#", _item._itemID.c_str(), _item._count );
        _item                       = InventorySlot{};
        GameObjectManager* pManager = getOwner() != nullptr ? getOwner()->getMutableManager() : nullptr;
        if ( pManager != nullptr )
            pManager->destroyGameObject( getOwner() );
    }

    GameObject* PickupComponent::spawn( GameObjectManager& manager, string_view prefabPath, const InventorySlot& item, const float3& position )
    {
        if ( item.isEmpty() )
            return nullptr;
        AssetManager* const pAssets = manager.findAssetManager();
        GameObject* const   pObject = pAssets != nullptr && prefabPath.empty() == false ? pAssets->getAssetCache<PrefabCache>().spawn( &manager, prefabPath, SpawnLifetime::Persistent, kSpawnedName ) : nullptr;
        PickupComponent*    pPickup = pObject != nullptr ? pObject->getComponent<PickupComponent>() : nullptr;
        SceneComponent*     pRoot   = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
        if ( pPickup == nullptr || pRoot == nullptr )
        {
            SW_LOG_ERROR_ID( "Pickup.SpawnFailed", "Could not drop %# x%#: the pickup prefab '%#' did not spawn or has no PickupComponent / transform", item._itemID.c_str(), item._count, prefabPath );
            if ( pObject != nullptr )
                manager.destroyGameObject( pObject );
            return nullptr;
        }
        pRoot->setWorldPosition( position );
        pPickup->setItem( item );
        return pObject;
    }

    bool PickupComponent::pickUp( Inventory& bag )
    {
        if ( _item.isEmpty() || bag.addStack( _item ) == false )
            return false;
        consume();
        return true;
    }
} // namespace sw
