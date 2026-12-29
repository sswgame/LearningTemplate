// PickupStateTest — 바닥의 아이템이 개체 상태(내구도)까지 상태 코덱으로 실리고 떨군 프리팹을 기억하는지 본다(nogpu).
#include "pch.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Item/PickupComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Inventory/Item/PickupComponentTestAccess.h"

SW_TEST_FILE_BEGIN( TestPickupState )

using namespace sw;

/** @brief [PickupStateTest] 닳은 아이템을 떠서 다시 지은 픽업에 되돌리면 닳은 채다 — 시작해도 씬 데이터의 새것으로 바뀌지 않는다 */
SW_TEST_CASE( PickupStateTest, DroppedItemKeepsItsDurability )
{
    GameObjectManager manager;
    PickupComponent*  pDropped = manager.createGameObject( hashed_string( "Dropped" ) )->addComponent<PickupComponent>();
    SW_REQUIRE_NOT_NULL( pDropped );
    InventorySlot item;
    item._itemID     = hashed_string( "sword" );
    item._count      = 1;
    item._durability = 12.0f;
    PickupComponentTestAccess::setItem( *pDropped, item );
    test::ReflectedFieldRead::edit<string>( *pDropped, "_spawnPrefab" ) = "drop.prefab.xml"; // `spawn` 이 적는 자리
    Archive written;
    pDropped->writeState( written );
    vector<uint8> bytes;
    written.writeData( bytes );

    PickupComponent* pRebuilt = manager.createGameObject( hashed_string( "Rebuilt" ) )->addComponent<PickupComponent>();
    SW_REQUIRE_NOT_NULL( pRebuilt );
    ComponentStateCodec::restoreComponent( *pRebuilt, std::move( bytes ) );
    manager.beginPlay();
    SW_EXPECT_TRUE( pRebuilt->getItem()._itemID == hashed_string( "sword" ) );
    SW_EXPECT_NEAR( 12.0f, pRebuilt->getItem()._durability, 1.0e-6f );
    SW_EXPECT_TRUE( pRebuilt->getSpawnPrefab() == "drop.prefab.xml" ); // 되살린 것도 협동 복제가 떨군 것으로 안다
    manager.endPlay();
}

SW_TEST_FILE_END()
