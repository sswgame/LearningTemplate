#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/NetObjectTableSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Object/GameObject/ObjectDestructionTestAccess.h"
#include "Unit/Engine/World/Object/GameObject/SceneIterationTestAccess.h"

SW_TEST_FILE_BEGIN( TestNetObjectTableSubsystem )

using namespace sw;

// 씬 번호는 64 비트 해시에서 나와 32 비트를 넘고 생성 비트가 꺼져 있다. 대소문자는 무시한다.
SW_TEST_CASE( NetObjectTableTest, SceneIDsUseTheWideHashAndKeepTheSpawnedBitClear )
{
    GameObjectManager manager;
    GameObject*       pDoor  = manager.createGameObject( hashed_string( "Door" ) );
    GameObject*       pCrate = manager.createGameObject( hashed_string( "Crate" ) );
    SW_REQUIRE_NOT_NULL( pDoor );
    SW_REQUIRE_NOT_NULL( pCrate );
    const NetObjectID doorID  = NetObjectTableSubsystem::computeSceneID( *pDoor );
    const NetObjectID crateID = NetObjectTableSubsystem::computeSceneID( *pCrate );
    SW_EXPECT_EQUAL( doorID & NetObjectTableSubsystem::kSpawnedBit, NetObjectID{ 0 } );
    SW_EXPECT_NOT_EQUAL( doorID, NetObjectID{ 0 } );
    SW_EXPECT_NOT_EQUAL( doorID, crateID );
    // 64 비트 해시의 위 62 비트를 쓴다 — 두 이름 모두 32 비트 안에 들 확률은 2^-60 이다.
    SW_EXPECT_TRUE( doorID > NetObjectID{ 0xFFFFFFFFull } || crateID > NetObjectID{ 0xFFFFFFFFull } );

    NetObjectTableSubsystem table{ manager };
    table.captureGameObjects( SceneIterationTestAccess::getKey() );
    SW_EXPECT_EQUAL( table.findID( *pDoor ), doorID );
    SW_EXPECT_TRUE( table.findObject( doorID ) == pDoor );
    SW_EXPECT_TRUE( table.findObject( crateID ) == pCrate );
}

// 잡은 오브젝트가 지워진 뒤 같은 이름으로 다시 서면(하위 레벨 재입장) 다시 잡을 때 같은 씬 번호를 받는다. 겹침 오류가 나지 않는다.
SW_TEST_CASE( NetObjectTableTest, RecreatedGameObjectTakesBackItsSceneID )
{
    GameObjectManager       manager;
    NetObjectTableSubsystem table{ manager };
    GameObject*             pDoor = manager.createGameObject( hashed_string( "Level/Door" ) );
    SW_REQUIRE_NOT_NULL( pDoor );
    manager.mergePendingAdds();
    table.captureGameObjects( SceneIterationTestAccess::getKey() );
    const NetObjectID doorID = table.findID( *pDoor );
    SW_REQUIRE_TRUE( doorID != 0 );

    manager.destroyGameObject( pDoor ); // 지연 삭제 큐에만 든다 — 같은 프레임에 다시 서도 겹침이 아니다

    GameObject* pNewDoor = manager.createGameObject( hashed_string( "Level/Door" ) );
    SW_REQUIRE_NOT_NULL( pNewDoor );
    manager.mergePendingAdds();
    table.captureGameObjects( SceneIterationTestAccess::getKey() );
    SW_EXPECT_EQUAL( table.findID( *pNewDoor ), doorID );
    SW_EXPECT_TRUE( table.findObject( doorID ) == pNewDoor );

    manager.processDeferredDestruction( ObjectDestructionTestAccess::getKey() );
    manager.destroyGameObject( pNewDoor );
    manager.processDeferredDestruction( ObjectDestructionTestAccess::getKey() ); // 다 지운 뒤에도 같다
    GameObject* pThirdDoor = manager.createGameObject( hashed_string( "Level/Door" ) );
    SW_REQUIRE_NOT_NULL( pThirdDoor );
    manager.mergePendingAdds();
    table.captureGameObjects( SceneIterationTestAccess::getKey() );
    SW_EXPECT_TRUE( table.findObject( doorID ) == pThirdDoor );
}

// 살아 있는 두 오브젝트가 같은 씬 번호를 가리키면 오류로 남기고 어느 쪽에도 주지 않는다. 매니저가 이름을 유일하게 하므로 잡은 뒤 이름을 바꾸고 옛 이름으로 새로 세운 경우다.
SW_TEST_CASE( NetObjectTableTest, SharedSceneIDIsReportedAndGivenToNeither )
{
    GameObjectManager       manager;
    NetObjectTableSubsystem table{ manager };
    GameObject*             pFirst = manager.createGameObject( hashed_string( "Door" ) );
    SW_REQUIRE_NOT_NULL( pFirst );
    manager.mergePendingAdds();
    table.captureGameObjects( SceneIterationTestAccess::getKey() );
    const NetObjectID doorID = table.findID( *pFirst );
    SW_REQUIRE_TRUE( doorID != 0 );

    pFirst->setName( hashed_string( "Gate" ) );
    GameObject* pSecond = manager.createGameObject( hashed_string( "Door" ) );
    SW_REQUIRE_NOT_NULL( pSecond );
    manager.mergePendingAdds();
    {
        SW_EXPECT_LOG( "NetObjectTableSubsystem.NetObjectSharesScene" );
        table.captureGameObjects( SceneIterationTestAccess::getKey() );
    }
    SW_EXPECT_TRUE( table.findObject( doorID ) == nullptr );
    SW_EXPECT_EQUAL( table.findID( *pSecond ), NetObjectID{ 0 } );
}

// 생성 번호는 맨 아래 비트가 켜진 작은 수다 —서버가 매긴 번호에 클라이언트가 묶고, 씬 번호나 일련번호 0 은 묶지 않는다.
SW_TEST_CASE( NetObjectTableTest, SpawnedIDsAreSmallOddNumbersAndBindOnTheClient )
{
    GameObjectManager       server;
    NetObjectTableSubsystem serverTable{ server };
    GameObject*             pShot = server.createGameObject( hashed_string( "Shot" ) );
    SW_REQUIRE_NOT_NULL( pShot );
    const NetObjectID shotID = serverTable.registerSpawned( *pShot );
    SW_EXPECT_EQUAL( shotID & NetObjectTableSubsystem::kSpawnedBit, NetObjectTableSubsystem::kSpawnedBit );
    SW_EXPECT_TRUE( shotID < NetObjectID{ 0x80u } ); // 가변 길이 정수 1 바이트
    SW_EXPECT_EQUAL( serverTable.registerSpawned( *pShot ), shotID );
    SW_EXPECT_TRUE( serverTable.findObject( shotID ) == pShot );

    GameObjectManager       client;
    NetObjectTableSubsystem clientTable{ client };
    GameObject*             pLocalShot = client.createGameObject( hashed_string( "Shot" ) );
    SW_REQUIRE_NOT_NULL( pLocalShot );
    {
        SW_EXPECT_LOG( "NetObjectTableSubsystem.NetObjectCannotBound" );
        SW_EXPECT_FALSE( clientTable.registerSpawnedWithID( NetObjectTableSubsystem::kSpawnedBit, *pLocalShot ) );
        SW_EXPECT_FALSE( clientTable.registerSpawnedWithID( NetObjectTableSubsystem::computeSceneID( *pLocalShot ), *pLocalShot ) );
    }
    SW_EXPECT_TRUE( clientTable.registerSpawnedWithID( shotID, *pLocalShot ) );
    SW_EXPECT_EQUAL( clientTable.findID( *pLocalShot ), shotID );
}

SW_TEST_FILE_END()
