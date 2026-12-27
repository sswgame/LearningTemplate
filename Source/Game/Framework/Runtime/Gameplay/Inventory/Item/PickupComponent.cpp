#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Item/PickupComponent.h"

#include "Core/Algorithm/NearestTracker.h"
#include "Core/Log/Logger.h"

#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/IItemCollector.h"
#include "Game/Framework/Runtime/Gameplay/Party/CoopGroupComponent.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    namespace
    {
        const StatefulComponentAutoRegister<PickupComponent> s_pickupComponentStateRegistration{ "PickupComponent" };
    } // namespace

    PickupComponent::PickupComponent( GameObject& owner )
        : TriggerComponent( owner, GameplayAuthority::Local ) // 상자(`ItemBoxComponent`)와 같이 닿은 월드마다 줍는다
        , _bPickUpOnTouch{ SW_FALSE }
        , _bLootTurnTaken{ SW_FALSE }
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
        if ( _item.isEmpty() || getOwner().isDestroyed() ) // 부서져 되감기가 꺼 둔 것은 조각을 든 채 남아 있다
            return false;
        // 협동 파티는 규칙(차례 · 굴림)에 따라 받는 사람을 바꾼다
        GameObjectManager* const  pWorld = findMutableManager();
        CoopGroupComponent* const pGroup = pWorld != nullptr ? CoopGroupComponent::find( *pWorld ) : nullptr;
        if ( pGroup != nullptr && pGroup->canGrantLoot() == false )
            return false; // 서버가 받는 사람을 정한다
        const GameObject* const pChosen    = pGroup != nullptr ? pGroup->chooseLootRecipient( target ) : nullptr;
        const GameObject* const pBagObject = IItemCollector::findBagObject( pChosen != nullptr ? *pChosen : target );
        IItemCollector* const   pReceiver  = pBagObject != nullptr ? pBagObject->findInterface<IItemCollector>() : nullptr;
        if ( pReceiver == nullptr || pReceiver->receiveStack( _item ) != ItemGrantResult::Granted )
        {
            SW_LOG_WARNING_ID( "Pickup.NotGranted", "'%#' could not pick up %# x%# (%#) - it stays", target.getName().c_str(), _item._itemID.c_str(), _item._count,
                               pReceiver == nullptr ? "no bag on it or its controller" : "its bag is full" );
            return false;
        }
        const bool bTurnTaken = pChosen != nullptr; // 규칙이 고르지 않은 줍기(파티 밖 · 주운 사람이 갖는 규칙)는 차례를 쓰지 않는다
        if ( bTurnTaken )
            pGroup->commitLootTurn();
        consume( *pBagObject, bTurnTaken );
        return true;
    }

    bool PickupComponent::giveToNamed( const hashed_string& targetName )
    {
        GameObjectManager* const pManager = findMutableManager();
        const GameObject* const  pTarget  = pManager != nullptr ? pManager->findGameObjectByName( targetName ) : nullptr;
        return pTarget != nullptr && giveTo( *pTarget );
    }

    void PickupComponent::consume( const GameObject& bagObject, bool bLootTurnTaken )
    {
        SW_LOG_INFO_ID( "Pickup.PickedUp", "Picked up %# x%#", _item._itemID.c_str(), _item._count );
        _taken                      = _item;
        _takenBy                    = bagObject.getHandle();
        _takenMark                  = RewindComponent::markTransfer( bagObject, false ); // 가방은 상태 코덱이 싣는다
        _bLootTurnTaken             = bLootTurnTaken ? SW_TRUE : SW_FALSE;
        _item                       = InventorySlot{};
        GameObjectManager* pManager = findMutableManager();
        if ( pManager != nullptr )
            pManager->destroyGameObjectAfterTransfer( &getOwner(), SW_DELEGATE_METHOD( DestroyUndo, &PickupComponent::undoPickUp, this ) );
    }

    DestroyUndoResult PickupComponent::undoPickUp( GameObjectManager& manager, const ObjectRemovalKey& /*key*/ )
    {
        GameObject* const pBagObject = manager.resolveGameObject( _takenBy );
        if ( pBagObject == nullptr )
            return DestroyUndoResult::Refused;
        if ( _takenMark.has_value() )
        {
            // 가방 주인이 되감기 기록을 가졌다. 손으로 빼면 기록에 남은 조각을 다음 걸음이 되살리므로, 그 기록이 주운 순간 앞으로 돌아갔을 때만 되살아난다
            if ( RewindComponent::hasRevertedTransfer( *pBagObject, *_takenMark ) == false )
                return DestroyUndoResult::NotYet;
        }
        else
        {
            IItemCollector* const pBag = pBagObject->findInterface<IItemCollector>();
            if ( pBag == nullptr || pBag->removeStack( _taken ) == false )
                return DestroyUndoResult::Refused; // 이미 썼거나 걸쳤다
        }
        // 파티 오브젝트가 제 기록으로 차례를 되돌리면 손대지 않는다(두 번 되돌리지 않는다)
        CoopGroupComponent* const pGroup = _bLootTurnTaken == SW_TRUE ? CoopGroupComponent::find( manager ) : nullptr;
        if ( pGroup != nullptr && RewindComponent::markTransfer( pGroup->getOwner(), false ).has_value() == false )
            pGroup->revertLootTurn();
        _bLootTurnTaken = SW_FALSE;
        return DestroyUndoResult::Undone;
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
            const bool            bNothingToTake = pRoot == nullptr || pPickup->getItem().isEmpty() || object.isDestroyed();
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

    InventoryCommandResult PickupComponent::pickUp( Inventory& bag, const GameObject& bagObject )
    {
        if ( _item.isEmpty() || getOwner().isDestroyed() ) // `giveTo` 와 같다
            return InventoryCommandResult::EmptySlot;
        const GameObjectManager* const  pWorld = findMutableManager();
        const CoopGroupComponent* const pGroup = pWorld != nullptr ? CoopGroupComponent::find( *pWorld ) : nullptr;
        if ( pGroup != nullptr )
        {
            if ( pGroup->canGrantLoot() == false )
                return InventoryCommandResult::NotUsable;                                             // `giveTo` 와 같다 — 서버의 것이 남아 두 번 줍는다
            return giveTo( bagObject ) ? InventoryCommandResult::Ok : InventoryCommandResult::NoRoom; // 받는 사람은 파티의 규칙(차례 · 굴림)이 정한다
        }
        if ( bag.addStack( _item ) == false )
            return InventoryCommandResult::NoRoom;
        consume( bagObject, false );
        return InventoryCommandResult::Ok;
    }
} // namespace sw
