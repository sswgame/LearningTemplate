#include "pch.h"

#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/Prefab/PrefabInstanceRegistrySubsystem.h"

#include "Framework/TestCaseRegistration.h"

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
    registry.registerNestedPart( partID, pOwner->getObjectID(), "prefabs/part.prefab.xml", "Part" );
    registry.registerNestedPart( keptID, pOwner->getObjectID(), "prefabs/part.prefab.xml", "Kept" );
    SW_EXPECT_EQUAL( registry.getNestedPartCount(), size_t{ 2 } );

    manager.destroyGameObject( pPart );
    SW_EXPECT_NOT_NULL( registry.findNestedPart( partID ) ); // 삭제 대기 중에는 아직 찾을 수 있는 오브젝트다

    manager.processDeferredDestruction();
    SW_EXPECT_EQUAL( registry.getNestedPartCount(), size_t{ 1 } );
    SW_EXPECT_TRUE( registry.findNestedPart( partID ) == nullptr );
    SW_EXPECT_NOT_NULL( registry.findNestedPart( keptID ) );
}

SW_TEST_FILE_END()
