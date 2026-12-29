// SceneSpatialGridTest — 씬 공간 색인이 움직인 항목만 버퍼마다 고쳐 넣고(증분), 일이 도는 동안 질의가 앞 버퍼를 읽으며(이중 버퍼), 뺀 항목을 바로 숨기는지 본다.
#include "pch.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSpatialGridSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestSceneSpatialGridSubsystem )

using namespace sw;

namespace
{
    /** @struct SceneSpatialGridSubsystemTestAccess @brief `SceneSpatialGridSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SceneSpatialGridSubsystemTestAccess
    {
        static constexpr const utf8* kAppliedChangeCountField = "_appliedChangeCount";

        static const DevCounter& getAppliedChangeCount( const SceneSpatialGridSubsystem& self ) { return test::ReflectedFieldRead::readReference<DevCounter>( self, kAppliedChangeCountField ); }
    };

    const SpatialGridLayerDesc kTestLayer{ "SpatialGridTest", WorldPlane::XZ, 1 };

    /** @brief 한 프레임의 색인 몫(넘기기 → 마치기)을 돌리고 그동안 고쳐 넣은 항목 수를 돌려줍니다. */
    uint64 runGridFrame( SceneSpatialGridSubsystem& grid )
    {
        const uint64 before = SceneSpatialGridSubsystemTestAccess::getAppliedChangeCount( grid ).get();
        grid.update( GameSeconds{ 1.0f / 60.0f } );
        grid.completeFrameJob();
        return SceneSpatialGridSubsystemTestAccess::getAppliedChangeCount( grid ).get() - before;
    }

    SceneComponent* makePoint( GameObjectManager& manager, const char* pName, const float3& position )
    {
        GameObject*     pObject = manager.createGameObject( hashed_string( pName ) );
        SceneComponent* pScene  = pObject->addComponent<SceneComponent>();
        pScene->setLocalPosition( position );
        return pScene;
    }

    bool contains( const vector<Component*>& listKey, const Component* pKey )
    {
        for ( const Component* pFound : listKey )
        {
            if ( pFound == pKey )
                return true;
        }
        return false;
    }
} // namespace

/** @brief [SceneSpatialGridTest] 움직인 항목만 버퍼마다 한 번씩 고쳐 넣고, 아무것도 움직이지 않으면 고칠 것이 없다 */
SW_TEST_CASE( SceneSpatialGridTest, IncrementalUpdateTouchesOnlyMovedEntries )
{
    GameObjectManager         manager;
    SceneSpatialGridSubsystem grid{ manager };
    SceneComponent*           pA = makePoint( manager, "A", float3{ 0.0f, 0.0f, 0.0f } );
    SceneComponent*           pB = makePoint( manager, "B", float3{ 10.0f, 0.0f, 0.0f } );
    SceneComponent*           pC = makePoint( manager, "C", float3{ 20.0f, 0.0f, 0.0f } );
    (void)grid.add( kTestLayer, *pA, *pA, 0.5f );
    (void)grid.add( kTestLayer, *pB, *pB, 0.5f );
    (void)grid.add( kTestLayer, *pC, *pC, 0.5f );
    SW_EXPECT_FALSE( grid.isActive( kTestLayer ) ); // 사용자가 없다
    grid.addLayerReader( kTestLayer );
    grid.requireCellSize( kTestLayer, 4.0f );
    SW_REQUIRE_TRUE( grid.isActive( kTestLayer ) ); // 앞 버퍼는 바로 짓는다

    vector<Component*> listKey;
    grid.query( kTestLayer, 9.0f, -1.0f, 11.0f, 1.0f, listKey );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), listKey.size() );
    SW_EXPECT_TRUE( listKey[0] == pB );

    SW_EXPECT_EQUAL( static_cast<uint64>( 3 ), runGridFrame( grid ) ); // 뒤 버퍼는 처음 짓는다
    SW_EXPECT_EQUAL( static_cast<uint64>( 0 ), runGridFrame( grid ) ); // 두 버퍼 모두 맞았다

    pA->setLocalPosition( float3{ 30.0f, 0.0f, 0.0f } );
    SW_EXPECT_EQUAL( static_cast<uint64>( 1 ), runGridFrame( grid ) ); // 뒤 버퍼(A) 몫
    SW_EXPECT_EQUAL( static_cast<uint64>( 1 ), runGridFrame( grid ) ); // 다른 버퍼(B) 몫 — 버퍼마다 자기가 본 번호로 고른다
    SW_EXPECT_EQUAL( static_cast<uint64>( 0 ), runGridFrame( grid ) );

    grid.query( kTestLayer, -100.0f, -1.0f, 100.0f, 1.0f, listKey );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 3 ), listKey.size() );
    SW_EXPECT_TRUE( listKey[0] == pA && listKey[1] == pB && listKey[2] == pC ); // 올린 순서다
    grid.query( kTestLayer, 29.0f, -1.0f, 31.0f, 1.0f, listKey );
    SW_EXPECT_TRUE( listKey.size() == 1 && listKey[0] == pA );
}

/**
 * @brief [SceneSpatialGridTest] 같은 소스의 항목 둘(층마다 하나)이 함께 움직임을 따라가고, 하나를 빼도 남은 것은 계속 따라간다. 소스가 먼저 사라진 항목도 안전하게 빠진다
 * @details 변이: 소스의 첫 항목만 듣거나 하나를 뺄 때 소스를 그만 들으면 둘째 항목이 옛 자리에 남는다.
 */
SW_TEST_CASE( SceneSpatialGridTest, EntriesOfOneSourceMoveTogether )
{
    const SpatialGridLayerDesc secondLayer{ "SpatialGridTestSecond", WorldPlane::XZ, 1 };
    GameObjectManager          manager;
    SceneSpatialGridSubsystem  grid{ manager };
    SceneComponent*            pSource = makePoint( manager, "Source", float3{ 0.0f, 0.0f, 0.0f } );
    SlotHandle                 first   = grid.add( kTestLayer, *pSource, *pSource, 0.5f );
    SlotHandle                 second  = grid.add( secondLayer, *pSource, *pSource, 0.5f );
    for ( const SpatialGridLayerDesc* pLayer : { &kTestLayer, &secondLayer } )
    {
        grid.addLayerReader( *pLayer );
        grid.requireCellSize( *pLayer, 4.0f );
    }
    (void)runGridFrame( grid );
    (void)runGridFrame( grid );

    vector<Component*> listKey;
    pSource->setLocalPosition( float3{ 30.0f, 0.0f, 0.0f } );
    SW_EXPECT_EQUAL( static_cast<uint64>( 2 ), runGridFrame( grid ) ); // 두 층의 뒤 버퍼
    SW_EXPECT_EQUAL( static_cast<uint64>( 2 ), runGridFrame( grid ) );
    for ( const SpatialGridLayerDesc* pLayer : { &kTestLayer, &secondLayer } )
    {
        grid.query( *pLayer, 29.0f, -1.0f, 31.0f, 1.0f, listKey );
        SW_EXPECT_TRUE( contains( listKey, pSource ) );
    }

    grid.remove( first );
    (void)runGridFrame( grid );
    (void)runGridFrame( grid );
    pSource->setLocalPosition( float3{ 60.0f, 0.0f, 0.0f } );
    (void)runGridFrame( grid );
    (void)runGridFrame( grid );
    grid.query( secondLayer, 59.0f, -1.0f, 61.0f, 1.0f, listKey );
    SW_EXPECT_TRUE( contains( listKey, pSource ) );

    // 소스가 항목보다 먼저 사라진다 — 칸의 주인만 견주므로 놓은 컴포넌트를 읽지 않는다.
    manager.destroyGameObject( &pSource->getOwner() );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    grid.remove( second );
    (void)runGridFrame( grid );
    (void)runGridFrame( grid );
    grid.query( secondLayer, -100.0f, -100.0f, 100.0f, 100.0f, listKey );
    SW_EXPECT_TRUE( listKey.empty() );
}

/** @brief [SceneSpatialGridTest] 일을 넘긴 뒤 마치기 전에는 질의가 앞 버퍼(옛 자리)를 보고, 마친 뒤에 새 자리를 본다 */
SW_TEST_CASE( SceneSpatialGridTest, QueriesReadFrontBufferUntilJobCompletes )
{
    GameObjectManager         manager;
    SceneSpatialGridSubsystem grid{ manager };
    SceneComponent*           pMover = makePoint( manager, "Mover", float3{ 0.0f, 0.0f, 0.0f } );
    (void)grid.add( kTestLayer, *pMover, *pMover, 0.0f );
    grid.addLayerReader( kTestLayer );
    grid.requireCellSize( kTestLayer, 2.0f );
    (void)runGridFrame( grid );

    pMover->setLocalPosition( float3{ 50.0f, 0.0f, 0.0f } );
    grid.update( GameSeconds{ 1.0f / 60.0f } ); // 뒤 버퍼는 새 자리다(워커가 없으면 지금 맞춘다)
    vector<Component*> listKey;
    grid.query( kTestLayer, -1.0f, -1.0f, 1.0f, 1.0f, listKey );
    SW_EXPECT_EQUAL( static_cast<size_t>( 1 ), listKey.size() ); // 틱이 읽는 앞 버퍼는 그대로다
    grid.query( kTestLayer, 49.0f, -1.0f, 51.0f, 1.0f, listKey );
    SW_EXPECT_TRUE( listKey.empty() );

    grid.completeFrameJob();
    grid.query( kTestLayer, 49.0f, -1.0f, 51.0f, 1.0f, listKey );
    SW_EXPECT_EQUAL( static_cast<size_t>( 1 ), listKey.size() );
    grid.query( kTestLayer, -1.0f, -1.0f, 1.0f, 1.0f, listKey );
    SW_EXPECT_TRUE( listKey.empty() );
}

/** @brief [SceneSpatialGridTest] 더하고 뺀 항목은 앞 버퍼에서 바로 보이고 사라지며, 뺀 칸은 두 버퍼에서 빠진 뒤 새 세대로 다시 쓴다 */
SW_TEST_CASE( SceneSpatialGridTest, AddAndRemoveAreVisibleImmediately )
{
    GameObjectManager         manager;
    SceneSpatialGridSubsystem grid{ manager };
    SceneComponent*           pFirst  = makePoint( manager, "First", float3{ 0.0f, 0.0f, 0.0f } );
    SceneComponent*           pSecond = makePoint( manager, "Second", float3{ 0.0f, 0.0f, 0.0f } );
    grid.addLayerReader( kTestLayer );
    grid.requireCellSize( kTestLayer, 2.0f );
    SlotHandle         first = grid.add( kTestLayer, *pFirst, *pFirst, 0.0f );
    vector<Component*> listKey;
    grid.query( kTestLayer, -1.0f, -1.0f, 1.0f, 1.0f, listKey );
    SW_EXPECT_TRUE( contains( listKey, pFirst ) );

    const SlotHandle stale = first;
    grid.remove( first );
    SW_EXPECT_FALSE( first.isValid() );
    grid.query( kTestLayer, -1.0f, -1.0f, 1.0f, 1.0f, listKey );
    SW_EXPECT_TRUE( listKey.empty() );

    (void)runGridFrame( grid ); // 뒤 버퍼에서도 빼고 칸을 놓는다
    const SlotHandle second = grid.add( kTestLayer, *pSecond, *pSecond, 0.0f );
    SW_EXPECT_EQUAL( stale.index(), second.index() ); // 칸을 다시 쓴다
    SW_EXPECT_TRUE( stale.generation() != second.generation() );
    SlotHandle staleCopy = stale;
    grid.remove( staleCopy ); // 옛 핸들은 새 주인을 빼지 않는다
    (void)runGridFrame( grid );
    (void)runGridFrame( grid );
    grid.query( kTestLayer, -1.0f, -1.0f, 1.0f, 1.0f, listKey );
    SW_EXPECT_TRUE( listKey.size() == 1 && listKey[0] == pSecond );
}

/**
 * @brief [SceneSpatialGridTest] 주인이 계층에서 꺼진 항목은 질의에 들지 않고, 다시 켜면 같은 자리로 돌아온다 — 풀에 든 적이 지역 · 상호작용 판정에 잡히던 결함(K-11)
 */
SW_TEST_CASE( SceneSpatialGridTest, InactiveOwnerIsLeftOutOfQueries )
{
    GameObjectManager         manager;
    SceneSpatialGridSubsystem grid{ manager };
    SceneComponent*           pPooled = makePoint( manager, "Pooled", float3{ 0.0f, 0.0f, 0.0f } );
    (void)grid.add( kTestLayer, *pPooled, *pPooled, 0.5f );
    grid.addLayerReader( kTestLayer );
    grid.requireCellSize( kTestLayer, 4.0f );
    SW_REQUIRE_TRUE( grid.isActive( kTestLayer ) );

    vector<Component*> listKey;
    grid.query( kTestLayer, -1.0f, -1.0f, 1.0f, 1.0f, listKey );
    SW_EXPECT_TRUE( contains( listKey, pPooled ) );
    pPooled->getOwner().setActive( false );
    grid.query( kTestLayer, -1.0f, -1.0f, 1.0f, 1.0f, listKey );
    SW_EXPECT_FALSE( contains( listKey, pPooled ) );
    pPooled->getOwner().setActive( true );
    grid.query( kTestLayer, -1.0f, -1.0f, 1.0f, 1.0f, listKey );
    SW_EXPECT_TRUE( contains( listKey, pPooled ) );
}

/**
 * @brief [SceneSpatialGridTest] 층을 만든 뒤에는 서술자 메모리를 다시 읽지 않는다. 서술자는 게임 모듈의 정적이라 모듈이 내려가면 그 자리가 다른 값이 된다
 * @details 변이: 층이 서술자 주소로 평면 · 최소 사용자 수를 읽으면 아래에서 바꾼 값(사용자 100 명, XY 평면)을 따라 격자가 꺼지거나 항목이 다른 자리로 간다.
 */
SW_TEST_CASE( SceneSpatialGridTest, LayerDoesNotReadDescriptorAfterCreation )
{
    SpatialGridLayerDesc      unloadedLayer{ "SpatialGridTestUnloaded", WorldPlane::XZ, 1 };
    GameObjectManager         manager;
    SceneSpatialGridSubsystem grid{ manager };
    SceneComponent*           pPoint = makePoint( manager, "Point", float3{ 0.0f, 5.0f, 10.0f } );
    (void)grid.add( unloadedLayer, *pPoint, *pPoint, 0.5f );
    grid.addLayerReader( unloadedLayer );
    grid.requireCellSize( unloadedLayer, 4.0f );

    unloadedLayer._minUserCount = 100; // 모듈이 내려간 뒤 같은 주소에 남은 다른 값
    unloadedLayer._plane        = WorldPlane::XY;
    pPoint->setLocalPosition( float3{ 0.0f, 5.0f, 20.0f } );
    (void)runGridFrame( grid );
    (void)runGridFrame( grid );

    SW_REQUIRE_TRUE( grid.isActive( unloadedLayer ) );
    vector<Component*> listKey;
    grid.query( unloadedLayer, -1.0f, 19.0f, 1.0f, 21.0f, listKey ); // XZ 평면의 새 자리
    SW_EXPECT_TRUE( contains( listKey, pPoint ) );
}

/**
 * @brief [SceneSpatialGridTest] 층은 이름으로 가린다 — 주소가 다른 같은 이름의 서술자(다시 올린 모듈의 정적)는 같은 층이고, 옛 사용자가 모두 떠난 층은 새 값을 받는다
 * @details 변이: 주소를 열쇠로 견주면 다시 올린 서술자가 새 층을 만들어 옛 층의 항목이 질의에서 빠지고, 같은 주소의 다른 값은 옛 층을 다시 쓴다.
 */
SW_TEST_CASE( SceneSpatialGridTest, LayerIsKeyedByNameAndTakesNewValuesWhenUnused )
{
    const SpatialGridLayerDesc firstLoad{ "SpatialGridTestReloaded", WorldPlane::XZ, 1 };
    const SpatialGridLayerDesc secondLoad{ "SpatialGridTestReloaded", WorldPlane::XZ, 1 };
    GameObjectManager          manager;
    SceneSpatialGridSubsystem  grid{ manager };
    SceneComponent*            pPoint = makePoint( manager, "Point", float3{ 0.0f, 5.0f, 10.0f } );
    SlotHandle                 entry  = grid.add( firstLoad, *pPoint, *pPoint, 0.5f );
    grid.addLayerReader( firstLoad );
    grid.requireCellSize( firstLoad, 4.0f );
    SW_REQUIRE_TRUE( grid.isActive( secondLoad ) );
    vector<Component*> listKey;
    grid.query( secondLoad, -1.0f, 9.0f, 1.0f, 11.0f, listKey );
    SW_EXPECT_TRUE( contains( listKey, pPoint ) );

    // 모듈이 내려가 사용자가 모두 떠난 뒤 같은 이름이 다른 평면으로 다시 온다.
    grid.remove( entry );
    grid.removeLayerReader( firstLoad );
    const SpatialGridLayerDesc reloaded{ "SpatialGridTestReloaded", WorldPlane::XY, 1 };
    entry = grid.add( reloaded, *pPoint, *pPoint, 0.5f );
    grid.addLayerReader( reloaded );
    SW_REQUIRE_TRUE( grid.isActive( reloaded ) );
    grid.query( reloaded, -1.0f, 4.0f, 1.0f, 6.0f, listKey ); // XY 평면의 자리(y = 5)
    SW_EXPECT_TRUE( contains( listKey, pPoint ) );
}

/**
 * @brief [SceneSpatialGridTest] 원점 이동은 모든 항목을 한꺼번에 멀리 옮긴다 — 알림을 받으면 앞 버퍼가 그 자리에서 새 자리를 보고, 다음 프레임들의 뒤 버퍼도 새 자리다
 * @details 변이: `onWorldOriginShifted` 를 비우면 다음 `SpatialIndex` 단계까지 질의가 옛 자리를 봐 지역 볼륨의 대상이 모두 나갔다 다시 든다(가짜 이탈 · 진입).
 */
SW_TEST_CASE( SceneSpatialGridTest, OriginShiftRefreshesTheFrontBuffer )
{
    GameObjectManager         manager;
    SceneSpatialGridSubsystem grid{ manager };
    SceneComponent*           pOccupant = makePoint( manager, "Occupant", float3{ 1000.0f, 0.0f, 500.0f } );
    (void)grid.add( kTestLayer, *pOccupant, *pOccupant, 0.0f );
    grid.addLayerReader( kTestLayer );
    grid.requireCellSize( kTestLayer, 4.0f );
    (void)runGridFrame( grid );
    (void)runGridFrame( grid ); // 두 버퍼 모두 옛 자리다

    pOccupant->setLocalPosition( float3{ 0.0f, 0.0f, 0.0f } ); // 씬이 루트를 (−1000, 0, −500) 옮겼다
    grid.onWorldOriginShifted( float3{ -1000.0f, 0.0f, -500.0f } );
    vector<Component*> listKey;
    grid.query( kTestLayer, -1.0f, -1.0f, 1.0f, 1.0f, listKey );
    SW_EXPECT_TRUE( contains( listKey, pOccupant ) ); // 같은 프레임의 질의가 새 자리를 본다
    grid.query( kTestLayer, 999.0f, 499.0f, 1001.0f, 501.0f, listKey );
    SW_EXPECT_TRUE( listKey.empty() );

    for ( uint32 frame = 0; frame < 2; ++frame ) // 앞뒤가 두 번 바뀌어도 새 자리다(뒤 버퍼는 바뀐 월드 변경 번호로 다음 일이 고친다)
    {
        (void)runGridFrame( grid );
        grid.query( kTestLayer, -1.0f, -1.0f, 1.0f, 1.0f, listKey );
        SW_EXPECT_TRUE( contains( listKey, pOccupant ) );
    }
}

/**
 * @brief [SceneSpatialGridTest] 등록한 뒤 자리를 되돌린 항목(상태 복원)은 앞 버퍼를 고치면 다음 프레임을 기다리지 않고 새 자리에서 찾힌다
 */
SW_TEST_CASE( SceneSpatialGridTest, RefreshedFrontBufferSeesRestoredPlaces )
{
    GameObjectManager         manager;
    SceneSpatialGridSubsystem grid{ manager };
    SceneComponent*           pOccupant = makePoint( manager, "Occupant", float3{} );
    (void)grid.add( kTestLayer, *pOccupant, *pOccupant, 0.0f );
    grid.addLayerReader( kTestLayer );
    grid.requireCellSize( kTestLayer, 4.0f );

    pOccupant->setLocalPosition( float3{ 200.0f, 0.0f, 50.0f } );
    vector<Component*> listKey;
    grid.query( kTestLayer, 199.0f, 49.0f, 201.0f, 51.0f, listKey );
    SW_EXPECT_TRUE( listKey.empty() ); // 아직 등록한 자리다
    grid.refreshFrontBuffer();
    grid.query( kTestLayer, 199.0f, 49.0f, 201.0f, 51.0f, listKey );
    SW_EXPECT_TRUE( contains( listKey, pOccupant ) );
}

SW_TEST_FILE_END()
