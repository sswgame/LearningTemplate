/**
 * @file TestTimeClockComponents.cpp
 * @brief 객체 시계(`TimeClockComponent`)의 자식 상속 · 시간 정지와 되감기(`RewindComponent`)의 자리 복원.
 */
#include "pch.h"

#include "Core/Base/ScopedRollback.h"

#include "Engine/Gameplay/Time/RewindComponent.h"
#include "Engine/Gameplay/Time/TimeClockComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneEngineSubsystems.h"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"
#include "Engine/World/Object/GameObject/Tick/StructuralChangeBuffer.h"
#include "Engine/World/Object/GameObject/Tick/TickRegistry.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Gameplay/Time/RewindComponentTestAccess.h"
#include "Unit/Engine/World/Object/Component/ComponentTestAccess.h"
#include "Unit/Engine/World/Object/GameObject/Tick/TickRegistryTestAccess.h"
#include "Unit/Engine/World/Object/GameObject/TickModeMoverTestComponent.h"

SW_TEST_FILE_BEGIN( TestTimeClockComponents )

using namespace sw;

/** @brief [TimeClockComponentTest] 자식은 부모 배속을 물려받고, 시간 정지는 건 오브젝트만 비켜 갑니다. */
SW_TEST_CASE( TimeClockComponentTest, ChildInheritsScaleAndTimeStopExemptsTheCaster )
{
    GameObjectManager manager;
    GameObject*       pParent     = manager.createGameObject( hashed_string( "Parent" ) );
    GameObject*       pChild      = manager.createGameObject( hashed_string( "Child" ) );
    GameObject*       pHero       = manager.createGameObject( hashed_string( "Hero" ) );
    SceneComponent*   pParentRoot = pParent->addComponent<SceneComponent>();
    SceneComponent*   pChildRoot  = pChild->addComponent<SceneComponent>();
    SW_REQUIRE_TRUE( pChildRoot->attachToComponent( pParentRoot ) );
    TimeClockComponent* pSlow      = pParent->addComponent<TimeClockComponent>();
    TimeClockComponent* pHeroClock = pHero->addComponent<TimeClockComponent>();
    SW_EXPECT_TRUE( pSlow->setTimeScale( 0.25f ) );
    const GameSeconds frame{ 0.1f };
    manager.beginPlay();
    manager.update( frame );
    SW_EXPECT_NEAR( 0.25f, pChild->computeTimeScale(), 1.0e-6f );

    pHeroClock->setPauseOthers( true );
    manager.update( frame );
    SW_EXPECT_EQUAL( 0.0f, pChild->computeTimeScale() );
    SW_EXPECT_NEAR( 1.0f, pHero->computeTimeScale(), 1.0e-6f );

    pHeroClock->setPauseOthers( false );
    manager.update( frame );
    SW_EXPECT_NEAR( 0.25f, pChild->computeTimeScale(), 1.0e-6f );
}

/**
 * @brief [TimeClockComponentTest] 틱 항목에 담은 시계는 부모 시계 변경 · 떼기 · 다시 붙이기 · 상속으로 되돌리기 · 부모 루트 제거를 따라갑니다.
 *        일괄 길, 오브젝트 칸 길(일괄 끔), 선행 조건 스테이지가 같은 델타를 받습니다.
 */
SW_TEST_CASE( TimeClockComponentTest, TickReceivesTheCurrentClockAfterHierarchyChanges )
{
    for ( const bool bBatchPath : { true, false } )
    {
        GameObjectManager manager{ SceneEngineSubsystems::makeFromBoundEngine() };
        TickRegistryTestAccess::setBatchPathEnabled( manager.getTickRegistry(), bBatchPath );
        GameObject*     pParent     = manager.createGameObject( hashed_string( "Parent" ) );
        GameObject*     pChild      = manager.createGameObject( hashed_string( "Child" ) );
        GameObject*     pStaged     = manager.createGameObject( hashed_string( "Staged" ) );
        SceneComponent* pParentRoot = pParent->addComponent<SceneComponent>();
        SceneComponent* pChildRoot  = pChild->addComponent<SceneComponent>();
        SceneComponent* pStagedRoot = pStaged->addComponent<SceneComponent>();
        SW_REQUIRE_TRUE( pChildRoot->attachToComponent( pParentRoot ) );
        SW_REQUIRE_TRUE( pStagedRoot->attachToComponent( pChildRoot ) ); // 손자 — 선행 조건을 가진 틱
        TickOrderBenchTestComponent* pChildTick  = pChild->addComponent<TickOrderBenchTestComponent>();
        TickOrderBenchTestComponent* pStagedTick = pStaged->addComponent<TickOrderBenchTestComponent>();
        manager.beginPlay();
        SW_REQUIRE_TRUE( ComponentTestAccess::addTickPrerequisite( *pStagedTick, Component::kMainTickID, ComponentTestAccess::getTickHandle( *pChildTick ), TickPrerequisiteType::OrderOnly ) );

        const uint16 half = manager.getTimeClocks().addClock( SceneTimeClocks::kWorldClock );
        SW_REQUIRE_TRUE( manager.getTimeClocks().setScale( half, 0.5f ) );
        const auto expectDeltas = [&]( float32 childDelta, float32 stagedDelta )
        {
            const float32 childBefore  = pChildTick->_elapsed;
            const float32 stagedBefore = pStagedTick->_elapsed;
            manager.update( GameSeconds{ 0.1f } );
            SW_EXPECT_NEAR( childDelta, pChildTick->_elapsed - childBefore, 1.0e-6f );
            SW_EXPECT_NEAR( stagedDelta, pStagedTick->_elapsed - stagedBefore, 1.0e-6f );
        };

        expectDeltas( 0.1f, 0.1f );
        pParent->setTimeClock( half );
        expectDeltas( 0.05f, 0.05f );
        pChildRoot->detachFromComponent();
        expectDeltas( 0.1f, 0.1f );
        SW_REQUIRE_TRUE( pChildRoot->attachToComponent( pParentRoot ) );
        expectDeltas( 0.05f, 0.05f );
        pParent->setTimeClock( SceneTimeClocks::kInheritClock );
        expectDeltas( 0.1f, 0.1f );
        pStaged->setTimeClock( half );
        expectDeltas( 0.1f, 0.05f );
        pStaged->setTimeClock( SceneTimeClocks::kInheritClock );
        pParent->setTimeClock( half );
        SW_REQUIRE_TRUE( pParent->removeComponent( pParentRoot ) ); // 자식이 떨어진다
        expectDeltas( 0.1f, 0.1f );
    }
}

/** @brief [RewindComponentTest] 배속이 음수면 기록한 자리를 거슬러 되살립니다. */
SW_TEST_CASE( RewindComponentTest, NegativeScaleRestoresRecordedPositions )
{
    GameObjectManager   manager;
    GameObject*         pObject = manager.createGameObject( hashed_string( "Crate" ) );
    SceneComponent*     pRoot   = pObject->addComponent<SceneComponent>();
    TimeClockComponent* pClock  = pObject->addComponent<TimeClockComponent>();
    pObject->addComponent<RewindComponent>();
    manager.beginPlay();
    for ( int32 index = 0; index < 10; ++index )
    {
        pRoot->setLocalPosition( float3{ static_cast<float32>( index ), 0.0f, 0.0f } );
        manager.update( GameSeconds{ 0.1f } );
    }
    SW_EXPECT_TRUE( pClock->setTimeScale( -1.0f ) );
    manager.update( GameSeconds{ 0.3f } ); // 0.1 초 간격 기록 셋쯤
    SW_EXPECT_NEAR( 6.0f, pRoot->getLocalPosition()._x, 1.001f );
}

/** @brief [RewindComponentTest] `Wait` 규칙은 되감기지 않는 물체가 지난 자리를 차지하면 기록을 쓰지 않고 기다리고, 비키면 이어 되감습니다. */
SW_TEST_CASE( RewindComponentTest, WaitsWhileAnImmuneBodyOccupiesThePast )
{
    GameObjectManager  manager;
    PhysicsShapeDesc3D box;
    box._type        = PhysicsShapeType3D::Box;
    box._halfExtents = float3{ 0.4f, 0.4f, 0.4f };

    GameObject*         pCrate  = manager.createGameObject( hashed_string( "Crate" ) );
    RigidBodyComponent* pBody   = pCrate->addComponent<RigidBodyComponent>();
    TimeClockComponent* pClock  = pCrate->addComponent<TimeClockComponent>();
    RewindComponent*    pRewind = pCrate->addComponent<RewindComponent>();
    pBody->setShape( box );
    pBody->setBodyType( PhysicsBodyType::Kinematic );
    pRewind->setBlockRule( RewindBlockRule::Wait );

    GameObject*         pWall     = manager.createGameObject( hashed_string( "Wall" ) );
    RigidBodyComponent* pWallBody = pWall->addComponent<RigidBodyComponent>();
    pWallBody->setShape( box );
    pWallBody->setBodyType( PhysicsBodyType::Kinematic );
    pWallBody->setLocalPosition( float3{ 0.0f, 10.0f, 0.0f } );

    manager.beginPlay();
    for ( int32 index = 0; index < 10; ++index )
    {
        pBody->setLocalPosition( float3{ static_cast<float32>( index ), 0.0f, 0.0f } );
        manager.update( GameSeconds{ 0.1f } );
    }
    pWallBody->setLocalPosition( float3{ 5.0f, 0.0f, 0.0f } );
    manager.update( GameSeconds{ 0.1f } );
    SW_EXPECT_TRUE( pClock->setTimeScale( -1.0f ) );
    for ( int32 index = 0; index < 10; ++index )
    {
        manager.update( GameSeconds{ 0.1f } );
    }
    SW_EXPECT_TRUE( pBody->getLocalPosition()._x > 5.5f ); // 벽(x = 5) 앞에서 멈춘다

    pWallBody->setLocalPosition( float3{ 0.0f, 10.0f, 0.0f } );
    for ( int32 index = 0; index < 5; ++index )
    {
        manager.update( GameSeconds{ 0.1f } );
    }
    SW_EXPECT_TRUE( pBody->getLocalPosition()._x < 5.0f );
}

/** @brief [RewindComponentTest] 예산을 다 쓰면 더 되감지 않습니다. */
SW_TEST_CASE( RewindComponentTest, BudgetLimitsHowFarItRewinds )
{
    GameObjectManager   manager;
    GameObject*         pObject = manager.createGameObject( hashed_string( "Crate" ) );
    SceneComponent*     pRoot   = pObject->addComponent<SceneComponent>();
    TimeClockComponent* pClock  = pObject->addComponent<TimeClockComponent>();
    pObject->addComponent<RewindComponent>()->setRewindBudget( Duration::fromMilliseconds( 300 ) );
    manager.beginPlay();
    for ( int32 index = 0; index < 10; ++index )
    {
        pRoot->setLocalPosition( float3{ static_cast<float32>( index ), 0.0f, 0.0f } );
        manager.update( GameSeconds{ 0.1f } );
    }
    SW_EXPECT_TRUE( pClock->setTimeScale( -1.0f ) );
    for ( int32 index = 0; index < 8; ++index )
    {
        manager.update( GameSeconds{ 0.1f } );
    }
    SW_EXPECT_NEAR( 6.0f, pRoot->getLocalPosition()._x, 1.001f );
}

/** @brief [RewindComponentTest] 파괴는 꺼 둔 채 남아 되감으면 돌아오고, 기록 길이가 지나면 정말 지워집니다. */
SW_TEST_CASE( RewindComponentTest, DestroyedObjectComesBackUntilHistoryExpires )
{
    GameObjectManager   manager;
    GameObject*         pObject = manager.createGameObject( hashed_string( "Crate" ) );
    SceneComponent*     pRoot   = pObject->addComponent<SceneComponent>();
    TimeClockComponent* pClock  = pObject->addComponent<TimeClockComponent>();
    RewindComponent*    pRewind = pObject->addComponent<RewindComponent>();
    pRewind->setUndoLifetime( true, false );
    const uint64 objectID = pObject->getObjectID();
    manager.beginPlay();
    manager.update( GameSeconds{ 0.1f } );

    pRoot->setLocalPosition( float3{ 5.0f, 0.0f, 0.0f } ); // 파괴를 부른 코드가 먼저 바꾼 상태
    manager.destroyGameObject( pObject );
    SW_EXPECT_TRUE( pObject->isDestroyed() );
    manager.update( GameSeconds{ 0.1f } );
    SW_EXPECT_TRUE( RewindComponentTestAccess::isRetired( *pRewind ) );
    SW_EXPECT_TRUE( pObject->isDestroyed() );
    SW_EXPECT_TRUE( pRoot->isActiveSelf() == false );

    SW_EXPECT_TRUE( pClock->setTimeScale( -1.0f ) );
    manager.update( GameSeconds{ 0.2f } );
    SW_EXPECT_TRUE( RewindComponentTestAccess::isRetired( *pRewind ) == false );
    SW_EXPECT_TRUE( pObject->isDestroyed() == false );
    SW_EXPECT_TRUE( pRoot->isActiveSelf() );
    SW_EXPECT_NEAR( 0.0f, pRoot->getLocalPosition()._x, 0.001f );

    SW_EXPECT_TRUE( pClock->setTimeScale( 1.0f ) );
    manager.destroyGameObject( pObject );
    for ( int32 index = 0; index < 13; ++index )
    {
        manager.update( GameSeconds{ 1.0f } ); // 기록 길이(10 초)를 넘긴다
    }
    SW_EXPECT_TRUE( manager.findGameObjectByID( objectID ) == nullptr );
}

/** @brief [RewindComponentTest] 틱이 돌지 않는 꺼진 오브젝트의 파괴는 맡지 않고 곧바로 지웁니다. */
SW_TEST_CASE( RewindComponentTest, DestroyOfAnInactiveObjectIsNotSwallowed )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Crate" ) );
    pObject->addComponent<RewindComponent>()->setUndoLifetime( true, false );
    const uint64 objectID = pObject->getObjectID();
    manager.beginPlay();
    pObject->setActive( false );
    manager.destroyGameObject( pObject );
    manager.update( GameSeconds{ 0.1f } );
    SW_EXPECT_TRUE( manager.findGameObjectByID( objectID ) == nullptr );
}

/** @brief [RewindComponentTest] `_bUndoSpawn` 은 태어난 때보다 앞으로 되감으면 지웁니다. */
SW_TEST_CASE( RewindComponentTest, RewindingPastSpawnRemovesTheObject )
{
    GameObjectManager manager;
    manager.beginPlay();
    GameObject* pObject = manager.createGameObject( hashed_string( "Bolt" ) );
    pObject->addComponent<SceneComponent>();
    TimeClockComponent* pClock = pObject->addComponent<TimeClockComponent>();
    pObject->addComponent<RewindComponent>()->setUndoLifetime( true, true ); // 파괴를 맡는 오브젝트도 태어나기 전이면 정말 지운다
    const uint64 objectID = pObject->getObjectID();
    for ( int32 index = 0; index < 3; ++index )
    {
        manager.update( GameSeconds{ 0.1f } );
    }
    SW_EXPECT_TRUE( pClock->setTimeScale( -1.0f ) );
    for ( int32 index = 0; index < 8; ++index )
    {
        manager.update( GameSeconds{ 0.1f } );
    }
    SW_EXPECT_TRUE( manager.findGameObjectByID( objectID ) == nullptr );
}

/** @brief [RewindComponentTest] 매니저의 파괴 입구(포인터 · 핸들 · 목록)는 모두 파괴를 맡기고, 열쇠를 든 제거와 플레이를 끝낸 뒤의 파괴는 곧바로 지웁니다. */
SW_TEST_CASE( RewindComponentTest, EveryDestroyEntryIsUndoable )
{
    struct RemovalAccess : private PassKeyAccess<ObjectRemovalKey>
    {
        static void remove( GameObjectManager& manager, GameObject* pObject ) { manager.removeGameObject( pObject, makeKey() ); }
    };

    GameObjectManager manager;
    GameObject*       arrObject[5]{};
    RewindComponent*  arrRewind[5]{};
    uint64            arrObjectID[5]{};
    for ( int32 index = 0; index < 5; ++index )
    {
        arrObject[index] = manager.createGameObject( hashed_string( "Crate" ) );
        arrRewind[index] = arrObject[index]->addComponent<RewindComponent>();
        arrRewind[index]->setUndoLifetime( true, false );
        arrObjectID[index] = arrObject[index]->getObjectID();
    }
    manager.beginPlay();
    manager.update( GameSeconds{ 0.1f } );

    manager.destroyGameObject( arrObject[0] );
    manager.destroyGameObject( arrObject[1]->getHandle() );
    vector<GameObjectHandle> listHandle{ arrObject[2]->getHandle() };
    manager.destroyGameObjects( listHandle );
    RemovalAccess::remove( manager, arrObject[3] );
    manager.update( GameSeconds{ 0.1f } );
    for ( int32 index = 0; index < 3; ++index )
    {
        SW_EXPECT_TRUE( RewindComponentTestAccess::isRetired( *arrRewind[index] ) );
    }
    SW_EXPECT_TRUE( manager.findGameObjectByID( arrObjectID[3] ) == nullptr );

    manager.endPlay();
    manager.destroyGameObject( arrObject[4] );
    manager.update( GameSeconds{ 0.1f } );
    SW_EXPECT_TRUE( manager.findGameObjectByID( arrObjectID[4] ) == nullptr );
}

/** @brief [RewindComponentTest] 파괴를 되감으면 상태 코덱이 없는 컴포넌트의 값도 돌아오고, 내용을 넘긴 파괴는 거둘 수 있을 때만 되살립니다. */
SW_TEST_CASE( RewindComponentTest, DestroyRewindRestoresPlainValuesAndAsksTheTransferUndo )
{
    for ( const bool bCanTakeBack : { true, false } )
    {
        GameObjectManager   manager;
        GameObject*         pObject  = manager.createGameObject( hashed_string( "Crate" ) );
        SceneComponent*     pRoot    = pObject->addComponent<SceneComponent>();
        SceneComponent*     pPart    = pObject->addComponent<SceneComponent>(); // 상태 코덱이 없는 값(로컬 자리)
        TimeClockComponent* pClock   = pObject->addComponent<TimeClockComponent>();
        RewindComponent*    pRewind  = pObject->addComponent<RewindComponent>();
        const GameObjectHandle handle = pObject->getHandle();
        SW_REQUIRE_TRUE( pPart->attachToComponent( pRoot ) );
        pRewind->setUndoLifetime( true, false );
        pPart->setLocalPosition( float3{ 3.0f, 0.0f, 0.0f } );
        manager.beginPlay();
        manager.update( GameSeconds{ 0.1f } );
        manager.update( GameSeconds{ 0.1f } );

        pPart->setLocalPosition( float3{ 9.0f, 0.0f, 0.0f } ); // 지우는 코드가 먼저 바꾼 값
        int32 askCount = 0;
        {
            // 한쪽은 병렬 틱의 요청이다. 틱 뒤로 미뤄져도 되돌림이 그대로 전해져야 한다.
            const uint8                 tickGroup = bCanTakeBack ? static_cast<uint8>( TickGroup::DuringPhysics ) : TickThreadState::kNoParallelTick;
            const ScopedRollback<uint8> tickScope{ StructuralChangeBuffer::getThreadState()._parallelTickGroup, tickGroup };
            manager.destroyGameObjectAfterTransfer( pObject, SW_DELEGATE_LAMBDA( DestroyUndo, [&askCount, bCanTakeBack]( GameObjectManager&, const ObjectRemovalKey& )
            {
                ++askCount;
                return bCanTakeBack ? DestroyUndoResult::Undone : DestroyUndoResult::Refused;
            } ) );
            SW_EXPECT_EQUAL( bCanTakeBack == false, pObject->isDestroyed() );
        }
        manager.update( GameSeconds{ 0.1f } );
        SW_REQUIRE_TRUE( RewindComponentTestAccess::isRetired( *pRewind ) );

        SW_EXPECT_TRUE( pClock->setTimeScale( -1.0f ) );
        manager.update( GameSeconds{ 0.3f } );
        SW_EXPECT_EQUAL( 1, askCount );
        if ( bCanTakeBack )
        {
            SW_REQUIRE_NOT_NULL( manager.resolveGameObject( handle ) );
            SW_EXPECT_FALSE( RewindComponentTestAccess::isRetired( *pRewind ) );
            SW_EXPECT_TRUE( manager.getTimeClocks().computeScale( pObject->getTimeClock() ) < 0.0f ); // 시계는 프레임에 싣지 않아 되감기가 이어진다
            SW_EXPECT_NEAR( 3.0f, pPart->getLocalPosition()._x, 1.0e-4f );
        }
        else
        {
            manager.update( GameSeconds{ 0.1f } );
            SW_EXPECT_NULL( manager.resolveGameObject( handle ) );
        }
    }
}

/**
 * @brief [RewindComponentTest] 되돌림이 `NotYet` 이면 꺼 둔 채 되감기 걸음마다 다시 묻고, `Undone` 이 되는 걸음에 되살립니다. 되감기가 멎은 프레임에 한 번 더 묻습니다.
 */
SW_TEST_CASE( RewindComponentTest, NotYetUndoKeepsTheObjectRetiredUntilItIsUndone )
{
    for ( const bool bUndoneWhileRewinding : { true, false } )
    {
        GameObjectManager manager;
        GameObject*       pObject = manager.createGameObject( hashed_string( "Crate" ) );
        pObject->addComponent<SceneComponent>();
        TimeClockComponent* pClock  = pObject->addComponent<TimeClockComponent>();
        RewindComponent*    pRewind = pObject->addComponent<RewindComponent>();
        pRewind->setUndoLifetime( true, false );
        manager.beginPlay();
        manager.update( GameSeconds{ 0.1f } );
        manager.update( GameSeconds{ 0.1f } );

        int32 askCount   = 0;
        bool  bReverted  = false; // 받는 쪽이 넘겨받기 전으로 돌아갔다
        manager.destroyGameObjectAfterTransfer( pObject, SW_DELEGATE_LAMBDA( DestroyUndo, [&askCount, &bReverted]( GameObjectManager&, const ObjectRemovalKey& )
        {
            ++askCount;
            return bReverted ? DestroyUndoResult::Undone : DestroyUndoResult::NotYet;
        } ) );
        manager.update( GameSeconds{ 0.1f } );
        SW_REQUIRE_TRUE( RewindComponentTestAccess::isRetired( *pRewind ) );

        SW_EXPECT_TRUE( pClock->setTimeScale( -1.0f ) );
        manager.update( GameSeconds{ 0.3f } ); // 파괴한 순간까지 왔다
        manager.update( GameSeconds{ 0.1f } );
        SW_EXPECT_EQUAL( 2, askCount ); // 걸음마다 다시 묻는다
        SW_EXPECT_TRUE( RewindComponentTestAccess::isRetired( *pRewind ) );

        if ( bUndoneWhileRewinding )
        {
            bReverted = true;
            manager.update( GameSeconds{ 0.1f } );
            SW_EXPECT_EQUAL( 3, askCount );
            SW_EXPECT_FALSE( RewindComponentTestAccess::isRetired( *pRewind ) );
            continue;
        }
        SW_EXPECT_TRUE( pClock->setTimeScale( 1.0f ) );
        manager.update( GameSeconds{ 0.1f } ); // 되감기가 멎은 프레임 — 한 번 더 묻는다
        SW_EXPECT_EQUAL( 3, askCount );
        SW_EXPECT_TRUE( RewindComponentTestAccess::isRetired( *pRewind ) );
        manager.update( GameSeconds{ 0.1f } ); // 그 뒤로는 묻지 않는다
        SW_EXPECT_EQUAL( 3, askCount );

        SW_EXPECT_TRUE( pClock->setTimeScale( -1.0f ) );
        bReverted = true;
        manager.update( GameSeconds{ 0.3f } ); // 다음 되감기가 파괴한 순간에 다시 닿는다
        SW_EXPECT_EQUAL( 4, askCount );
        SW_EXPECT_FALSE( RewindComponentTestAccess::isRetired( *pRewind ) );
    }
}

/** @brief [RewindComponentTest] 새 몸으로 바꾼 파괴는 새 몸을 없애고 되살리며, 새 몸이 이미 없으면 되살리지 않습니다. */
SW_TEST_CASE( RewindComponentTest, ReplacementUndoRemovesTheNewBody )
{
    for ( const bool bReplacementGone : { false, true } )
    {
        GameObjectManager   manager;
        GameObject*         pObject = manager.createGameObject( hashed_string( "Egg" ) );
        pObject->addComponent<SceneComponent>();
        TimeClockComponent* pClock = pObject->addComponent<TimeClockComponent>();
        pObject->addComponent<RewindComponent>()->setUndoLifetime( true, false );
        const GameObjectHandle handle = pObject->getHandle();
        manager.beginPlay();
        manager.update( GameSeconds{ 0.1f } );

        const GameObjectHandle replacement = manager.createGameObject( hashed_string( "Bird" ) )->getHandle();
        manager.destroyGameObjectAfterTransfer( pObject, GameObjectManager::makeReplacementUndo( replacement ) );
        manager.update( GameSeconds{ 0.1f } );
        if ( bReplacementGone )
            manager.destroyGameObject( replacement );

        SW_EXPECT_TRUE( pClock->setTimeScale( -1.0f ) );
        manager.update( GameSeconds{ 0.3f } );
        manager.update( GameSeconds{ 0.1f } );
        SW_EXPECT_TRUE( ( manager.resolveGameObject( handle ) != nullptr ) != bReplacementGone );
        SW_EXPECT_NULL( manager.resolveGameObject( replacement ) );
    }
}

SW_TEST_FILE_END()
