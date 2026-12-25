#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/PickupComponent.h"

#include "Core/Algorithm/NearestTracker.h"
#include "Core/Log/Logger.h"

#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/IItemCollector.h"
#include "Game/Framework/Runtime/Gameplay/Party/CoopGroupComponent.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    namespace
    {
        const StatefulComponentRegistrar<PickupComponent> s_pickupComponentStateRegistration{ "PickupComponent" };
    } // namespace

    PickupComponent::PickupComponent( GameObject& owner )
        : TriggerComponent( owner, GameplayAuthority::Local ) // 상자(`ItemBoxComponent`)와 같이 닿은 월드마다 줍는다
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
        _usedSubscription = InteractableComponent::registerCompleted<&PickupComponent::handleUsed>( *this ); // 닿아서만 줍는 것은 상호작용이 없다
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
        if ( _bPickUpOnTouch == false || IItemCollector::findForTarget( activator ) == nullptr )
            return false;
        return giveTo( activator );
    }

    bool PickupComponent::giveTo( const GameObject& target )
    {
        if ( _item.isEmpty() )
            return false;
        // 협동 파티는 규칙(차례 · 굴림)에 따라 받는 사람을 바꾼다
        GameObjectManager* const  pWorld = findMutableManager();
        CoopGroupComponent* const pGroup = pWorld != nullptr ? CoopGroupComponent::find( *pWorld ) : nullptr;
        if ( pGroup != nullptr && pGroup->canGrantLoot() == false )
            return false; // 서버가 받는 사람을 정한다
        const GameObject&     recipient = pGroup != nullptr ? pGroup->chooseLootRecipient( target ) : target;
        IItemCollector* const pReceiver = IItemCollector::findForTarget( recipient );
        DestroyUndo           takeBack;
        if ( pReceiver == nullptr || pReceiver->receiveStack( _item, takeBack ) != ItemGrantResult::Granted )
        {
            SW_LOG_WARNING_ID( "Pickup.NotGranted", "'%#' could not pick up %# x%# (%#) - it stays", target.getName().c_str(), _item._itemID.c_str(), _item._count,
                               pReceiver == nullptr ? "no bag on it or its controller" : "its bag is full" );
            return false;
        }
        if ( pGroup != nullptr )
            pGroup->commitLootTurn();
        consume( std::move( takeBack ) );
        return true;
    }

    void PickupComponent::consume( DestroyUndo takeBack )
    {
        SW_LOG_INFO_ID( "Pickup.PickedUp", "Picked up %# x%#", _item._itemID.c_str(), _item._count );
        _item                       = InventorySlot{};
        GameObjectManager* pManager = findMutableManager();
        if ( pManager != nullptr )
            pManager->destroyGameObjectAfterTransfer( &getOwner(), std::move( takeBack ) );
    }

    GameObject* PickupComponent::spawn( GameObjectManager& manager, string_view prefabPath, const InventorySlot& item, const float3& position )
    {
        if ( item.isEmpty() )
            return nullptr;
        GameObject* const pObject = prefabPath.empty() == false ? PrefabCache::spawnInScene( manager, prefabPath, SpawnLifetime::Persistent, kSpawnedName ) : nullptr;
        PickupComponent*  pPickup = pObject != nullptr ? pObject->getComponent<PickupComponent>() : nullptr;
        SceneComponent*   pRoot   = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
        if ( pPickup == nullptr || pRoot == nullptr )
        {
            SW_LOG_ERROR_ID( "Pickup.SpawnFailed", "Could not drop %# x%#: the pickup prefab '%#' did not spawn or has no PickupComponent / transform", item._itemID.c_str(), item._count, prefabPath );
            if ( pObject != nullptr )
                manager.destroyGameObject( pObject );
            return nullptr;
        }
        pRoot->setWorldPosition( position );
        pPickup->setItem( item );
        pPickup->_spawnPrefab = string( prefabPath );
        return pObject;
    }

    bool PickupComponent::collectNearest( Blackboard& blackboard, GameObjectManager& manager, const GameObject& bagOwner, const PickupSearch& search, GameObjectHandle& inoutRefused )
    {
        NearestTracker<PickupComponent*, NearestTie::Last> nearest( search._radius );
        for ( PickupComponent* pPickup : manager.getComponentRegistry().getAll<PickupComponent>() )
        {
            const GameObject&     object         = pPickup->getOwner();
            const SceneComponent* pRoot          = object.getPrimarySceneComponent();
            const bool            bNothingToTake = pRoot == nullptr || pPickup->getItem().isEmpty();
            if ( bNothingToTake || object.getHandle() == inoutRefused )
                continue;
            nearest.offer( float3::getDistance( search._center, pRoot->getWorldPosition() ), pPickup );
        }
        if ( nearest.getBest().has_value() == false )
            return true;
        PickupComponent* const pTarget  = *nearest.getBest();
        const float3           position = pTarget->getOwner().getPrimarySceneComponent()->getWorldPosition();
        const float32          distance = float3::getDistance( search._bodyPosition, position );
        if ( distance <= search._reach )
        {
            const GameObjectHandle handle = pTarget->getOwner().getHandle();
            if ( pTarget->giveTo( bagOwner ) )
                return true;
            inoutRefused = handle;
            return false;
        }
        blackboard.set( kPositionKey, position );
        blackboard.set( kDistanceKey, distance );
        return true;
    }

    InventoryCommandResult PickupComponent::pickUp( Inventory& bag, DestroyUndo takeBack )
    {
        if ( _item.isEmpty() )
            return InventoryCommandResult::EmptySlot;
        const GameObjectManager* const  pWorld = findMutableManager();
        const CoopGroupComponent* const pGroup = pWorld != nullptr ? CoopGroupComponent::find( *pWorld ) : nullptr;
        if ( pGroup != nullptr && pGroup->canGrantLoot() == false )
            return InventoryCommandResult::NotUsable; // `giveTo` 와 같다 — 서버의 것이 남아 두 번 줍는다
        if ( bag.addStack( _item ) == false )
            return InventoryCommandResult::NoRoom;
        consume( std::move( takeBack ) );
        return InventoryCommandResult::Ok;
    }
} // namespace sw
