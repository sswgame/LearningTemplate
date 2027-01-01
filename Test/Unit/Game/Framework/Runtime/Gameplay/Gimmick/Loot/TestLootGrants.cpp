// LootGrantTest: 아이템 상자가 받을 가방(IItemCollector: 폰을 쥔 조종자 쪽 · 테스트 받는 쪽)에 아이템을 넣는지, 받는 쪽이 없거나 거절하면 열리지 않는지 본다(nogpu, 헤드리스).
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Gameplay/Time/RewindComponent.h"
#include "Engine/Gameplay/Time/TimeClockComponent.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Character/AI/Blackboard.h"
#include "Game/Framework/Runtime/Character/Control/Controller/PlayerControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Loot/ItemBoxComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/IItemCollector.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/PickupComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Gameplay/Time/RewindComponentTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Gimmick/Loot/ItemBoxComponentTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Inventory/Item/PickupComponentTestAccess.h"

namespace sw
{
    /** @brief `_room` 개까지 받아 세고, 넘치면 `NoRoom` 으로 거절합니다. */
    REFLECT( HideInMenu )
    struct ItemCollectorTestComponent : public Component
    {
        REFLECT_BODY();
        int32         _room{ 0 };
        int32         _received{ 0 };
        hashed_string _lastItem{};
        PROPERTY( Interface = IItemCollector )
        ItemReceiverPort<ItemCollectorTestComponent> _itemReceiverPort{ *this };

        explicit ItemCollectorTestComponent( GameObject& owner )
            : Component{ owner }
        {
        }

        /** @brief 자리가 남으면 받습니다(포트가 넘긴다). */
        [[nodiscard]] ItemGrantResult receiveItem( const hashed_string& item, int32 count )
        {
            if ( _received + count > _room )
                return ItemGrantResult::NoRoom;
            _received += count;
            _lastItem = item;
            return ItemGrantResult::Granted;
        }

        [[nodiscard]] ItemGrantResult receiveStack( const InventorySlot& stack ) { return receiveItem( stack._itemID, stack._count ); }
        [[nodiscard]] bool            removeStack( const InventorySlot& /*stack*/ ) { return false; }
        int32                         countItem( const hashed_string& item ) const { return item == _lastItem ? _received : 0; }
        [[nodiscard]] bool            consumeItem( const hashed_string& /*item*/, int32 /*count*/ ) { return false; }
        [[nodiscard]] ItemGrantResult receiveStacks( const vector<InventorySlot>& /*listStack*/ ) { return ItemGrantResult::NoRoom; }
        [[nodiscard]] const ItemCatalog* findItemCatalog() const { return nullptr; }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestLootGrants )

using namespace sw;

struct LootGrantsTestInternal
{
    /** @brief 데이터가 적는 상자 칸 @p pName 을 씁니다(운영 코드는 칸을 데이터로만 정해 setter 가 없다). */
    template <typename T>
    static void setBoxField( ItemBoxComponent& box, const utf8* pName, const T& value )
    {
        test::ReflectedFieldRead::edit<T>( box, pName ) = value;
    }

    /** @brief 아이템 @p item 을 @p count 개 주는 후보 하나를 넣습니다. */
    static void setSingleChoice( ItemBoxComponent& box, const hashed_string& item, int32 count )
    {
        ItemBoxChoice choice;
        choice._item  = CatalogKey<ItemDef>{ item };
        choice._count = count;
        setBoxField( box, "_listChoice", vector<ItemBoxChoice>{ choice } );
    }
};

/**
 * @brief [LootGrantTest] 아이템 상자를 연 폰의 조종자 가방(`InventoryComponent` — 포트로 계약을 내보냄)에 뽑힌 아이템 × 수가 들어가고, 가방 컴포넌트가 없는 몸에는 열리지 않는다(경고)
 */
SW_TEST_CASE( LootGrantTest, ItemBoxFillsThePlayerBag )
{
    SW_EXPECT_LOG( "Control.AxisActionNotInInputMap" ); // 기본 폰의 Look 축이 빈 입력 맵에 없다 — 이 테스트는 가방 길만 본다
    SW_EXPECT_LOG( "GimmickUtil.ItemNotGranted" );      // 받을 가방이 없는 몸
    GameObjectManager          manager;
    GameObject*                pPawnObject = manager.createGameObject( hashed_string( "Pawn" ) );
    PawnComponent*             pPawn       = pPawnObject->addComponent<PawnComponent>();
    GameObject*                pController = manager.createGameObject( hashed_string( "Controller" ) );
    InventoryComponent*        pBag        = pController->addComponent<InventoryComponent>();
    PlayerControllerComponent* pPlayer     = pController->addComponent<PlayerControllerComponent>();
    GameObject*                pStranger   = manager.createGameObject( hashed_string( "Stranger" ) );
    ItemBoxComponent*          pBoxA       = manager.createGameObject( hashed_string( "BoxA" ) )->addComponent<ItemBoxComponent>();
    ItemBoxComponent*          pBoxB       = manager.createGameObject( hashed_string( "BoxB" ) )->addComponent<ItemBoxComponent>(); // 연 상자는 숨는다 — 열 때마다 새 상자
    SW_REQUIRE_NOT_NULL( pBoxA );
    SW_REQUIRE_NOT_NULL( pBoxB );
    const ItemCatalog itemCatalog{};
    InventoryDesc     settings;
    settings._slotCount = 4;
    SW_REQUIRE_TRUE( pBag->initialize( itemCatalog, settings ) == GameStateInitResult::Fresh );
    manager.beginPlay();
    pPlayer->possess( *pPawn );

    const hashed_string gem( "Gem" );
    LootGrantsTestInternal::setSingleChoice( *pBoxA, gem, 3 );
    LootGrantsTestInternal::setSingleChoice( *pBoxB, gem, 3 );

    SW_EXPECT_TRUE( pBoxA->open( *pStranger ).empty() ); // 받을 가방이 없으면 열지 않는다 — 아이템을 버리지 않는다
    SW_EXPECT_TRUE( ItemBoxComponentTestAccess::isAvailable( *pBoxA ) );
    SW_EXPECT_EQUAL( 0, ItemBoxComponentTestAccess::getOpenCount( *pBoxA ) );

    SW_EXPECT_TRUE( pBoxB->open( *pPawnObject ) == gem );
    SW_EXPECT_EQUAL( 3, pBag->requireInventory().getItemCount( gem ) );
}

/**
 * @brief [LootGrantTest] 상자는 계약(`IItemCollector`)만 본다 — 대상 자신이 내보내는 테스트 받는 쪽이 받고, 자리가 없다고 거절하면 열리지 않는다(경고)
 */
SW_TEST_CASE( LootGrantTest, ItemBoxUsesTheItemContract )
{
    SW_EXPECT_LOG( "GimmickUtil.ItemNotGranted" );
    GameObjectManager           manager;
    GameObject*                 pCart     = manager.createGameObject( hashed_string( "Cart" ) );
    ItemCollectorTestComponent* pReceiver = pCart->addComponent<ItemCollectorTestComponent>();
    ItemBoxComponent*           pBoxA     = manager.createGameObject( hashed_string( "BoxA" ) )->addComponent<ItemBoxComponent>();
    ItemBoxComponent*           pBoxB     = manager.createGameObject( hashed_string( "BoxB" ) )->addComponent<ItemBoxComponent>();
    SW_REQUIRE_NOT_NULL( pReceiver );
    SW_REQUIRE_NOT_NULL( pBoxA );
    SW_REQUIRE_NOT_NULL( pBoxB );
    const hashed_string ore( "Ore" );
    LootGrantsTestInternal::setSingleChoice( *pBoxA, ore, 2 );
    LootGrantsTestInternal::setSingleChoice( *pBoxB, ore, 2 );
    pReceiver->_room = 3;

    SW_EXPECT_TRUE( pBoxA->open( *pCart ) == ore );
    SW_EXPECT_EQUAL( 2, pReceiver->_received );

    SW_EXPECT_TRUE( pBoxB->open( *pCart ).empty() ); // 2 개 더는 자리(3)를 넘는다 — 거절, 상자는 닫힌 채
    SW_EXPECT_TRUE( ItemBoxComponentTestAccess::isAvailable( *pBoxB ) );
    SW_EXPECT_EQUAL( 2, pReceiver->_received );
}

/** @brief [LootGrantTest] 써서 여는 상자(보물 상자)는 상호작용을 끝낸 쪽에 한 번만 열리고 상호작용이 꺼진다 — 끝낸 쪽도 남는다(`getLastInteractor`) */
SW_TEST_CASE( LootGrantTest, ChestOpensOnceForWhoUsesIt )
{
    GameObjectManager           manager;
    GameObject*                 pWho      = manager.createGameObject( hashed_string( "Who" ) );
    ItemCollectorTestComponent* pReceiver = pWho->addComponent<ItemCollectorTestComponent>();
    pReceiver->_room                      = 9;
    GameObject*            pChest         = manager.createGameObject( hashed_string( "Chest" ) );
    InteractableComponent* pInteractable  = pChest->addComponent<InteractableComponent>();
    ItemBoxComponent*      pBox           = pChest->addComponent<ItemBoxComponent>();
    InteractionDef         def;
    def._id = hashed_string( "open" );
    pInteractable->setDefinition( def );
    LootGrantsTestInternal::setSingleChoice( *pBox, hashed_string( "Gem" ), 2 );
    LootGrantsTestInternal::setBoxField( *pBox, "_openBy", ItemBoxOpenMode::Use );
    LootGrantsTestInternal::setBoxField( *pBox, "_maxOpenCount", int32{ 1 } );
    manager.beginPlay();

    pInteractable->completeInteraction( *pWho );
    SW_EXPECT_EQUAL( 2, pReceiver->_received );
    SW_EXPECT_FALSE( ItemBoxComponentTestAccess::isAvailable( *pBox ) );
    SW_EXPECT_FALSE( pInteractable->isEnabled() );
    SW_EXPECT_TRUE( pInteractable->getLastInteractor() == pWho->getHandle() );
    pInteractable->completeInteraction( *pWho ); // 꺼졌다 — 다시 주지 않는다
    SW_EXPECT_EQUAL( 2, pReceiver->_received );
}

/** @brief [LootGrantTest] 월드 아이템은 상호작용을 끝낸 쪽의 가방에 모두 들어가면 사라지고, 자리가 없으면 남는다(경고) */
SW_TEST_CASE( LootGrantTest, WorldItemIsPickedUpByUse )
{
    SW_EXPECT_LOG( "Pickup.NotGranted" );
    GameObjectManager           manager;
    GameObject*                 pWho      = manager.createGameObject( hashed_string( "Who" ) );
    ItemCollectorTestComponent* pReceiver = pWho->addComponent<ItemCollectorTestComponent>();
    InventorySlot               stack;
    stack._itemID     = hashed_string( "Ore" );
    stack._count      = 3;
    GameObject* pItem = manager.createGameObject( hashed_string( "Dropped" ) );
    PickupComponentTestAccess::setItem( *pItem->addComponent<PickupComponent>(), stack );
    InteractableComponent* pInteractable = pItem->addComponent<InteractableComponent>();
    InteractionDef         def;
    def._id = hashed_string( "pickup" );
    pInteractable->setDefinition( def );
    manager.beginPlay();
    const GameObjectHandle item = pItem->getHandle();

    pReceiver->_room = 2;
    pInteractable->completeInteraction( *pWho );
    SW_EXPECT_EQUAL( 0, pReceiver->_received );
    SW_EXPECT_NOT_NULL( manager.resolveGameObject( item ) );

    pReceiver->_room = 3;
    manager.update( GameSeconds{ 1.0f / 60.0f } ); // 한 프레임에 한 번만 끝난다
    pInteractable->completeInteraction( *pWho );
    SW_EXPECT_EQUAL( 3, pReceiver->_received );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_NULL( manager.resolveGameObject( item ) );
}

/** @brief [LootGrantTest] 다 벤 나무는 벤 쪽의 반대로 쓰러져 눕는다 — 누운 뒤 위 축이 벤 쪽에서 멀어지는 쪽이다 */
SW_TEST_CASE( LootGrantTest, DepletedTreeFallsAwayFromWhoFelledIt )
{
    GameObjectManager manager;
    GameObject*       pWho = manager.createGameObject( hashed_string( "Who" ) );
    pWho->addComponent<SceneComponent>()->setLocalPosition( float3{ -2.0f, 0.0f, 0.0f } );
    pWho->addComponent<ItemCollectorTestComponent>()->_room = 9;
    GameObject*       pTree                                 = manager.createGameObject( hashed_string( "Tree" ) );
    SceneComponent*   pRoot                                 = pTree->addComponent<SceneComponent>();
    ItemBoxComponent* pBox                                  = pTree->addComponent<ItemBoxComponent>();
    LootGrantsTestInternal::setSingleChoice( *pBox, hashed_string( "Log" ), 2 );
    LootGrantsTestInternal::setBoxField( *pBox, "_fallDuration", Duration::fromMilliseconds( 500 ) );
    LootGrantsTestInternal::setBoxField( *pBox, "_respawnDelay", Duration::fromSeconds( 60 ) ); // 아래 스텝 동안 다시 서지 않는다
    manager.beginPlay();

    SW_EXPECT_FALSE( pBox->open( *pWho ).empty() );
    SW_EXPECT_FALSE( ItemBoxComponentTestAccess::isAvailable( *pBox ) );
    for ( int32 step = 0; step < 120; ++step )
    {
        ItemBoxComponentTestAccess::stepOnce( *pBox );
    }
    const float3 up = float3::transformVector( float3{ 0.0f, 1.0f, 0.0f }, pRoot->getWorldMatrix() );
    SW_EXPECT_NEAR( 1.0f, up._x, 1.0e-2f ); // 벤 쪽(-X)의 반대
    SW_EXPECT_NEAR( 0.0f, up._y, 1.0e-2f );
}

/** @brief [LootGrantTest] 채집 지점은 다시 나타날 때까지 `_openCountPerRespawn` 번 열리고, 다 쓰면 상호작용이 꺼진다 — 끝낸 쪽이 받는다 */
SW_TEST_CASE( LootGrantTest, GatheringRunsOnTheCompletedInteraction )
{
    GameObjectManager           manager;
    GameObject*                 pWho      = manager.createGameObject( hashed_string( "Who" ) );
    ItemCollectorTestComponent* pReceiver = pWho->addComponent<ItemCollectorTestComponent>();
    pReceiver->_room                      = 9;
    GameObject*            pHerb          = manager.createGameObject( hashed_string( "Herb" ) );
    InteractableComponent* pInteractable  = pHerb->addComponent<InteractableComponent>();
    ItemBoxComponent*      pBox           = pHerb->addComponent<ItemBoxComponent>();
    LootGrantsTestInternal::setSingleChoice( *pBox, hashed_string( "Leaf" ), 2 );
    LootGrantsTestInternal::setBoxField( *pBox, "_openBy", ItemBoxOpenMode::Use );
    LootGrantsTestInternal::setBoxField( *pBox, "_openCountPerRespawn", int32{ 2 } );
    InteractionDef def;
    def._id = hashed_string( "gather" );
    pInteractable->setDefinition( def );
    manager.beginPlay();

    pInteractable->completeInteraction( *pWho );
    SW_EXPECT_EQUAL( 2, pReceiver->_received );
    SW_EXPECT_TRUE( ItemBoxComponentTestAccess::isAvailable( *pBox ) );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    pInteractable->completeInteraction( *pWho );
    SW_EXPECT_EQUAL( 4, pReceiver->_received );
    SW_EXPECT_FALSE( ItemBoxComponentTestAccess::isAvailable( *pBox ) );
    SW_EXPECT_FALSE( pInteractable->isEnabled() );
}

/** @brief [LootGrantTest] 결함: 쿨다운 0 인 채집 지점을 둘이 같은 프레임에 끝내면 둘 다 받았다 — 같은 프레임의 두 번째 완료는 거절한다 */
SW_TEST_CASE( LootGrantTest, SameFrameDoubleCompletionGrantsOnce )
{
    GameObjectManager           manager;
    GameObject*                 pFirst          = manager.createGameObject( hashed_string( "First" ) );
    ItemCollectorTestComponent* pFirstReceiver  = pFirst->addComponent<ItemCollectorTestComponent>();
    pFirstReceiver->_room                       = 9;
    GameObject*                 pSecond         = manager.createGameObject( hashed_string( "Second" ) );
    ItemCollectorTestComponent* pSecondReceiver = pSecond->addComponent<ItemCollectorTestComponent>();
    pSecondReceiver->_room                      = 9;
    GameObject*            pHerb                = manager.createGameObject( hashed_string( "Herb" ) );
    InteractableComponent* pInteractable        = pHerb->addComponent<InteractableComponent>();
    ItemBoxComponent*      pBox                 = pHerb->addComponent<ItemBoxComponent>();
    LootGrantsTestInternal::setSingleChoice( *pBox, hashed_string( "Leaf" ), 2 );
    LootGrantsTestInternal::setBoxField( *pBox, "_openBy", ItemBoxOpenMode::Use );
    LootGrantsTestInternal::setBoxField( *pBox, "_openCountPerRespawn", int32{ 3 } );
    InteractionDef def;
    def._id = hashed_string( "gather" );
    pInteractable->setDefinition( def );
    manager.beginPlay();

    pInteractable->completeInteraction( *pFirst );
    pInteractable->completeInteraction( *pSecond );
    SW_EXPECT_EQUAL( 2, pFirstReceiver->_received );
    SW_EXPECT_EQUAL( 0, pSecondReceiver->_received );
    SW_EXPECT_EQUAL( 1, ItemBoxComponentTestAccess::getOpenCount( *pBox ) );
    SW_EXPECT_EQUAL( 1u, pInteractable->getCompletedCount() );
}

/** @brief [LootGrantTest] 주운 월드 아이템을 되감으면 가방에서 빠져 아이템은 하나뿐이고, 이미 쓴 아이템은 되살리지 않습니다. */
SW_TEST_CASE( LootGrantTest, RewoundPickupMovesTheItemBackOrStaysGone )
{
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( R"(<ItemCatalog><Item id="gem" name="Gem" category="Loot" maxStack="5" value="1"/></ItemCatalog>)", "TestLootGrants" ) );
    const hashed_string gem( "gem" );

    for ( const bool bUsedBeforeRewind : { false, true } )
    {
        GameObjectManager   manager;
        InventoryComponent* pBag = manager.createGameObject( hashed_string( "Bag" ) )->addComponent<InventoryComponent>();
        GameObject*         pWorldItem = manager.createGameObject( hashed_string( "Gem" ) );
        pWorldItem->addComponent<SceneComponent>();
        TimeClockComponent* pClock  = pWorldItem->addComponent<TimeClockComponent>();
        PickupComponent*    pPickup = pWorldItem->addComponent<PickupComponent>();
        pWorldItem->addComponent<RewindComponent>()->setUndoLifetime( true, false );
        InventorySlot slot;
        slot._itemID = gem;
        slot._count  = 1;
        PickupComponentTestAccess::setItem( *pPickup, slot );
        const GameObjectHandle handle = pWorldItem->getHandle();
        InventoryDesc          bagDesc;
        bagDesc._slotCount = 2;
        SW_REQUIRE_TRUE( pBag->initialize( items, bagDesc ) == GameStateInitResult::Fresh );
        manager.beginPlay();
        manager.update( GameSeconds{ 0.1f } );
        manager.update( GameSeconds{ 0.1f } );

        SW_REQUIRE_TRUE( PickupComponentTestAccess::giveTo( *pPickup, pBag->getOwner() ) );
        manager.update( GameSeconds{ 0.1f } );
        SW_EXPECT_EQUAL( 1, pBag->countItem( gem ) );
        if ( bUsedBeforeRewind )
            SW_REQUIRE_TRUE( pBag->requireInventory().consumeItem( gem, 1 ) );

        SW_EXPECT_TRUE( pClock->setTimeScale( -1.0f ) );
        manager.update( GameSeconds{ 0.3f } );
        manager.update( GameSeconds{ 0.1f } );
        SW_EXPECT_EQUAL( 0, pBag->countItem( gem ) );
        if ( bUsedBeforeRewind )
        {
            SW_EXPECT_NULL( manager.resolveGameObject( handle ) );
        }
        else
        {
            SW_REQUIRE_NOT_NULL( manager.resolveGameObject( handle ) );
            SW_EXPECT_EQUAL( 1, pPickup->getItem()._count );
        }
    }
}

/** @brief [LootGrantTest] 줍지 않고 부서진 월드 아이템은 되감기가 조각째 꺼 두어도 주울 수 없고, 줍는 것을 찾는 AI 도 고르지 않습니다. */
SW_TEST_CASE( LootGrantTest, DestroyedPickupHeldByRewindCannotBeTaken )
{
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( R"(<ItemCatalog><Item id="gem" name="Gem" category="Loot" maxStack="5" value="1"/></ItemCatalog>)", "TestLootGrants" ) );

    GameObjectManager   manager;
    InventoryComponent* pBag       = manager.createGameObject( hashed_string( "Bag" ) )->addComponent<InventoryComponent>();
    GameObject*         pWorldItem = manager.createGameObject( hashed_string( "Gem" ) );
    pWorldItem->addComponent<SceneComponent>();
    PickupComponent* pPickup = pWorldItem->addComponent<PickupComponent>();
    pWorldItem->addComponent<RewindComponent>()->setUndoLifetime( true, false );
    InventorySlot slot;
    slot._itemID = hashed_string( "gem" );
    slot._count  = 1;
    PickupComponentTestAccess::setItem( *pPickup, slot );
    InventoryDesc bagDesc;
    bagDesc._slotCount = 2;
    SW_REQUIRE_TRUE( pBag->initialize( items, bagDesc ) == GameStateInitResult::Fresh );
    manager.beginPlay();
    manager.update( GameSeconds{ 0.1f } );

    manager.destroyGameObject( pWorldItem );
    SW_REQUIRE_TRUE( pWorldItem->isDestroyed() );
    SW_REQUIRE_FALSE( pWorldItem->isPendingDestroy() ); // 되감기가 맡았다
    SW_REQUIRE_FALSE( pPickup->getItem().isEmpty() );
    SW_EXPECT_FALSE( PickupComponentTestAccess::giveTo( *pPickup, pBag->getOwner() ) );
    SW_EXPECT_TRUE( pPickup->pickUp( pBag->requireInventory(), pBag->getOwner() ) == InventoryCommandResult::EmptySlot );

    PickupComponent::Search search;
    search._radius = 10.0f;
    search._reach  = 10.0f;
    Blackboard       blackboard;
    GameObjectHandle refused;
    SW_EXPECT_TRUE( PickupComponent::collectNearest( blackboard, manager, pBag->getOwner(), search, refused ) ); // 고르면 가방이 거절해 false 다
    SW_EXPECT_FALSE( refused.isValid() );
    SW_EXPECT_EQUAL( 0, pBag->countItem( slot._itemID ) );
}

/** @brief [LootGrantTest] 주운 것의 파괴를 되감으면 같은 id 의 다른 개체가 아니라 주운 그 개체(닳은 정도까지 같은 것)가 가방에서 나가고, 주운 뒤 닳았으면 되살리지 않습니다. */
SW_TEST_CASE( LootGrantTest, RewoundPickupTakesBackTheInstanceItGave )
{
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( R"(<ItemCatalog><Item id="sword" name="Sword" category="Weapon" maxStack="1" durability="10"/></ItemCatalog>)", "TestLootGrants" ) );
    const hashed_string sword( "sword" );

    for ( const bool bWornAfterPickup : { false, true } )
    {
        GameObjectManager   manager;
        InventoryComponent* pBag       = manager.createGameObject( hashed_string( "Bag" ) )->addComponent<InventoryComponent>();
        GameObject*         pWorldItem = manager.createGameObject( hashed_string( "Sword" ) );
        pWorldItem->addComponent<SceneComponent>();
        TimeClockComponent* pClock  = pWorldItem->addComponent<TimeClockComponent>();
        PickupComponent*    pPickup = pWorldItem->addComponent<PickupComponent>();
        pWorldItem->addComponent<RewindComponent>()->setUndoLifetime( true, false );
        InventorySlot slot;
        slot._itemID     = sword;
        slot._count      = 1;
        slot._durability = 3.0f; // 닳은 칼
        PickupComponentTestAccess::setItem( *pPickup, slot );
        const GameObjectHandle handle = pWorldItem->getHandle();
        InventoryDesc          bagDesc;
        bagDesc._slotCount = 2;
        SW_REQUIRE_TRUE( pBag->initialize( items, bagDesc ) == GameStateInitResult::Fresh );
        Inventory& bag = pBag->requireInventory();
        SW_REQUIRE_EQUAL( 1, bag.addItem( sword, 1 ) ); // 가방에 이미 든 새 칼(내구도 10) — 칸 0
        manager.beginPlay();
        manager.update( GameSeconds{ 0.1f } );
        manager.update( GameSeconds{ 0.1f } );

        SW_REQUIRE_TRUE( PickupComponentTestAccess::giveTo( *pPickup, pBag->getOwner() ) ); // 닳은 칼은 칸 1
        manager.update( GameSeconds{ 0.1f } );
        SW_REQUIRE_EQUAL( 2, bag.getItemCount( sword ) );
        if ( bWornAfterPickup )
        {
            InventorySlot worn = bag.takeFromSlot( 1, 1 );
            worn._durability   = 2.0f;
            SW_REQUIRE_TRUE( bag.restoreSlot( 1, worn ) );
        }

        SW_EXPECT_TRUE( pClock->setTimeScale( -1.0f ) );
        manager.update( GameSeconds{ 0.3f } );
        manager.update( GameSeconds{ 0.1f } );
        if ( bWornAfterPickup )
        {
            SW_EXPECT_NULL( manager.resolveGameObject( handle ) ); // 주운 뒤 쓴 칼은 거두지 않는다 — 새 칼을 대신 빼지도 않는다
            SW_EXPECT_EQUAL( 2, bag.getItemCount( sword ) );
        }
        else
        {
            SW_REQUIRE_NOT_NULL( manager.resolveGameObject( handle ) );
            SW_EXPECT_NEAR( 3.0f, pPickup->getItem()._durability, 1.0e-4f );
            SW_REQUIRE_EQUAL( 1, bag.getItemCount( sword ) );
            SW_EXPECT_NEAR( 10.0f, bag.getSlot( 0 )._durability, 1.0e-4f ); // 새 칼이 남는다
        }
    }
}

/**
 * @brief [LootGrantTest] 가방 주인이 되감기 기록을 가졌으면 그 기록이 주운 순간 앞으로 돌아갔을 때만 월드 아이템이 되살아납니다.
 *        예산이 다해 돌아가지 못한 가방에는 조각이 남고 월드 아이템은 꺼진 채라 조각이 둘이 되지 않습니다.
 */
SW_TEST_CASE( LootGrantTest, RewoundPickupWaitsForARecordingBag )
{
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( R"(<ItemCatalog><Item id="gem" name="Gem" category="Loot" maxStack="5" value="1"/></ItemCatalog>)", "TestLootGrants" ) );
    const hashed_string gem( "gem" );

    for ( const bool bBudgetRunsOut : { true, false } )
    {
        GameObjectManager   manager;
        GameObject*         pBagObject = manager.createGameObject( hashed_string( "Bag" ) );
        InventoryComponent* pBag       = pBagObject->addComponent<InventoryComponent>();
        TimeClockComponent* pBagClock  = pBagObject->addComponent<TimeClockComponent>();
        RewindComponent*    pBagRewind = pBagObject->addComponent<RewindComponent>();
        if ( bBudgetRunsOut )
            pBagRewind->setRewindBudget( Duration::fromMilliseconds( 50 ) ); // 기록 한 칸(0.1 초)도 거슬러 가지 못한다
        GameObject* pWorldItem = manager.createGameObject( hashed_string( "Gem" ) );
        pWorldItem->addComponent<SceneComponent>();
        TimeClockComponent* pClock      = pWorldItem->addComponent<TimeClockComponent>();
        PickupComponent*    pPickup     = pWorldItem->addComponent<PickupComponent>();
        RewindComponent*    pItemRewind = pWorldItem->addComponent<RewindComponent>();
        pItemRewind->setUndoLifetime( true, false );
        InventorySlot slot;
        slot._itemID = gem;
        slot._count  = 1;
        PickupComponentTestAccess::setItem( *pPickup, slot );
        const GameObjectHandle handle = pWorldItem->getHandle();
        InventoryDesc          bagDesc;
        bagDesc._slotCount = 2;
        SW_REQUIRE_TRUE( pBag->initialize( items, bagDesc ) == GameStateInitResult::Fresh );
        manager.beginPlay();
        manager.update( GameSeconds{ 0.1f } );
        manager.update( GameSeconds{ 0.1f } );

        SW_REQUIRE_TRUE( PickupComponentTestAccess::giveTo( *pPickup, *pBagObject ) );
        for ( int32 index = 0; index < 3; ++index )
        {
            manager.update( GameSeconds{ 0.1f } ); // 가방의 기록에 조각이 실린다
        }
        SW_REQUIRE_TRUE( RewindComponentTestAccess::isRetired( *pItemRewind ) );

        SW_EXPECT_TRUE( pClock->setTimeScale( -1.0f ) );
        SW_EXPECT_TRUE( pBagClock->setTimeScale( -1.0f ) );
        for ( int32 index = 0; index < 6; ++index )
        {
            manager.update( GameSeconds{ 0.1f } );
        }
        SW_REQUIRE_NOT_NULL( manager.resolveGameObject( handle ) );
        if ( bBudgetRunsOut )
        {
            SW_EXPECT_EQUAL( 1, pBag->countItem( gem ) );
            SW_EXPECT_TRUE( RewindComponentTestAccess::isRetired( *pItemRewind ) );
            // 되감기가 멎어도 답은 같다 — 가방에 조각이 남은 채 월드 아이템이 되살아나지 않는다
            SW_EXPECT_TRUE( pClock->setTimeScale( 1.0f ) );
            SW_EXPECT_TRUE( pBagClock->setTimeScale( 1.0f ) );
            manager.update( GameSeconds{ 0.1f } );
            SW_EXPECT_EQUAL( 1, pBag->countItem( gem ) );
            SW_EXPECT_TRUE( RewindComponentTestAccess::isRetired( *pItemRewind ) );
        }
        else
        {
            SW_EXPECT_EQUAL( 0, pBag->countItem( gem ) );
            SW_EXPECT_FALSE( RewindComponentTestAccess::isRetired( *pItemRewind ) );
            SW_EXPECT_EQUAL( 1, pPickup->getItem()._count );
        }
    }
}

SW_TEST_FILE_END()

#include "TestLootGrants.cpp.gen.inl"
