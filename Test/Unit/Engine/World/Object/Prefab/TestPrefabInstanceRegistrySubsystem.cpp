#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabInstanceRegistrySubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Object/GameObject/ObjectDestructionTestAccess.h"

SW_TEST_FILE_BEGIN( TestPrefabInstanceRegistrySubsystem )

using namespace sw;

// 놓은 부품의 항목은 지연 파괴의 소멸 알림(`onObjectsDestroyed`)이 지운다. 삭제 대기 중인 부품과 다른 부품의 항목은 남는다.
// 변이: 알림을 받지 않으면 놓은 부품의 항목이 씬을 비울 때까지 남아 마지막 두 단언이 진다.
SW_TEST_CASE( PrefabInstanceRegistryTest, DestroyedPartsAreForgottenOnRelease )
{
    GameObjectManager                manager;
    PrefabInstanceRegistrySubsystem& registry = manager.getSubsystem<PrefabInstanceRegistrySubsystem>();
    GameObject*                      pOwner   = manager.createGameObject( hashed_string( "Owner" ) );
    GameObject*                      pPart    = manager.createGameObject( hashed_string( "Part" ) );
    GameObject*                      pKept    = manager.createGameObject( hashed_string( "Kept" ) );
    SW_REQUIRE_NOT_NULL( pOwner );
    SW_REQUIRE_NOT_NULL( pPart );
    SW_REQUIRE_NOT_NULL( pKept );
    const uint64 partID = pPart->getObjectID();
    const uint64 keptID = pKept->getObjectID();
    registry.registerNestedPart( partID, pOwner->getObjectID(), "prefabs/part.prefab.xml", "Part", 0 );
    registry.registerNestedPart( keptID, pOwner->getObjectID(), "prefabs/part.prefab.xml", "Kept", 0 );
    SW_EXPECT_EQUAL( registry.getNestedPartCount(), size_t{ 2 } );

    manager.destroyGameObject( pPart );
    SW_EXPECT_NOT_NULL( registry.findNestedPart( partID ) ); // 삭제 대기 중에는 아직 찾을 수 있는 오브젝트다

    manager.processDeferredDestruction( ObjectDestructionTestAccess::getKey() );
    SW_EXPECT_EQUAL( registry.getNestedPartCount(), size_t{ 1 } );
    SW_EXPECT_TRUE( registry.findNestedPart( partID ) == nullptr );
    SW_EXPECT_NOT_NULL( registry.findNestedPart( keptID ) );
}

// 부품 나무는 루트의 부품(스폰 순서) 뒤에 부품의 부품이 온다. 덮어쓴 것의 저장 차례가 이것을 따른다.
// 변이: 표의 스폰 순서를 그대로 돌려주면(부품의 부품이 사이에 섞이면) 목록 비교가 진다.
SW_TEST_CASE( PrefabInstanceRegistryTest, PartTreeListsDirectPartsBeforeNestedOnes )
{
    GameObjectManager                manager;
    PrefabInstanceRegistrySubsystem& registry = manager.getSubsystem<PrefabInstanceRegistrySubsystem>();
    registry.registerNestedPart( 2, 1, "prefabs/part.prefab.xml", "A", 0 );
    registry.registerNestedPart( 3, 2, "prefabs/part.prefab.xml", "A1", 0 );
    registry.registerNestedPart( 4, 1, "prefabs/part.prefab.xml", "B", 0 );
    registry.registerNestedPart( 5, 9, "prefabs/part.prefab.xml", "Other", 0 );

    vector<uint64> listPartID{ 7 };
    registry.collectPartTreeOf( 1, listPartID );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listPartID.size() );
    SW_EXPECT_EQUAL( uint64{ 2 }, listPartID[0] );
    SW_EXPECT_EQUAL( uint64{ 4 }, listPartID[1] );
    SW_EXPECT_EQUAL( uint64{ 3 }, listPartID[2] );
}

SW_TEST_FILE_END()
