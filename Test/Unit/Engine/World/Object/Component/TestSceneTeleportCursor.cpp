// SceneTeleportCursorTest — 순간이동은 아래에 붙은 컴포넌트까지 한 번씩 알려지고, 그냥 옮기기는 알려지지 않는다(nogpu, 헤드리스).
#include "pch.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/SceneTeleportCursor.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Object/Component/SceneComponentTestAccess.h"
#include "Unit/Engine/World/Object/GameObject/TickModeMoverTestComponent.h"

SW_TEST_FILE_BEGIN( TestSceneTeleportCursor )

using namespace sw;

/** @brief [SceneTeleportCursorTest] 부모가 순간이동하면 자식의 자리도 한 번 알리고, 운동을 지우는 종류를 가린다 — 걸어간 이동은 알리지 않는다 */
SW_TEST_CASE( SceneTeleportCursorTest, TeleportReachesTheChildOnceAndWalkingDoesNot )
{
    GameObjectManager manager;
    GameObject*       pParent = manager.createGameObject( hashed_string( "Parent" ) );
    GameObject*       pChild  = manager.createGameObject( hashed_string( "Child" ) );
    SceneComponent*   pRoot   = pParent->addComponent<SceneComponent>();
    SceneComponent*   pHeld   = pChild->addComponent<SceneComponent>();
    SW_REQUIRE_TRUE( pChild->attachToParent( pParent ) );

    SceneTeleportCursor cursor;
    SW_EXPECT_FALSE( cursor.consume( *pHeld ).has_value() );
    pRoot->setWorldPosition( float3{ 50.0f, 0.0f, 0.0f } );
    SW_EXPECT_FALSE( cursor.consume( *pHeld ).has_value() );

    pRoot->teleportTo( float3{ 1.0f, 0.0f, 0.0f } );
    SW_EXPECT_TRUE( cursor.consume( *pHeld ) == TeleportType::TeleportPhysics );
    SW_EXPECT_FALSE( cursor.consume( *pHeld ).has_value() );

    pRoot->teleportTo( float3{ 2.0f, 0.0f, 0.0f }, TeleportType::ResetPhysics );
    pRoot->teleportTo( float3{ 3.0f, 0.0f, 0.0f } );
    SW_EXPECT_TRUE( cursor.consume( *pHeld ) == TeleportType::ResetPhysics ); // 그사이 한 번이라도 운동을 지웠다
}

/** @brief [SceneTeleportCursorTest] 월드 원점 이동은 좌표만 바꾼다 — 게임의 순간이동으로 알리지 않아, 걷기만 해도 칼 궤적 · 좌석 가속을 잃거나 모습이 다시 피어나지 않는다 */
SW_TEST_CASE( SceneTeleportCursorTest, WorldOriginShiftIsNotATeleport )
{
    Scene           scene( "SceneTeleportCursorTest" );
    GameObject*     pObject = scene.getObjectManager()->createGameObject( hashed_string( "Walker" ) );
    SceneComponent* pRoot   = pObject->addComponent<SceneComponent>();
    scene.getObjectManager()->mergePendingAdds();
    SceneTeleportCursor cursor;
    const uint16        shiftSerial = SceneComponentTestAccess::getOriginShiftSerial( *pRoot );
    SW_REQUIRE_TRUE( scene.shiftWorldOrigin( double3{ 1000.0, 0.0, 500.0 } ) );
    SW_EXPECT_NEAR( -1000.0f, pRoot->getWorldPosition()._x, 1.0e-3f );
    SW_EXPECT_EQUAL( static_cast<int32>( shiftSerial ) + 1, static_cast<int32>( SceneComponentTestAccess::getOriginShiftSerial( *pRoot ) ) );
    SW_EXPECT_FALSE( cursor.consume( *pRoot ).has_value() );
}

/**
 * @brief [SceneTeleportCursorTest] 틱 중의 순간이동은 자리와 표시가 함께 보인다. 같은 틱에 뒤이어 읽는 쪽이 옛 자리에서 표시를 먼저 먹으면, 자리가 뛰는 프레임에는 걸어간 것으로 본다
 */
SW_TEST_CASE( SceneTeleportCursorTest, TeleportDuringTickShowsWithThePosition )
{
    GameObjectManager                 manager;
    GameObject*                       pObject = manager.createGameObject( hashed_string( "Mover" ) );
    SceneComponent*                   pRoot   = pObject->addComponent<SceneComponent>();
    SceneComponent*                   pHeld   = manager.createGameObject( hashed_string( "Held" ) )->addComponent<SceneComponent>();
    DeferredSetterTestComponent* pSetter  = pObject->addComponent<DeferredSetterTestComponent>();
    SW_REQUIRE_TRUE( pHeld->getOwner().attachToParent( pObject ) );

    struct TickRead
    {
        SceneTeleportCursor _cursor;
        SceneTeleportCursor _heldCursor;
        float32             _position{ -1.0f };
        bool                _bMarked{ true };
    };
    TickRead read;
    pSetter->_onFirstTick = Delegate<void( Component& )>( [pRoot, pHeld, &read]( Component& /*self*/ )
    {
        pRoot->teleportTo( float3{ 5.0f, 0.0f, 0.0f }, TeleportType::ResetPhysics );
        read._bMarked  = read._cursor.consume( *pRoot ).has_value() || read._heldCursor.consume( *pHeld ).has_value();
        read._position = pRoot->getWorldPosition()._x;
    } );
    manager.beginPlay();
    manager.update( GameSeconds{ 1.0f / 60.0f } );

    SW_EXPECT_TRUE( pSetter->_bRanFrozen == SW_TRUE );
    SW_EXPECT_FALSE( read._bMarked );
    SW_EXPECT_EQUAL( 0.0f, read._position );
    SW_EXPECT_EQUAL( 5.0f, pRoot->getWorldPosition()._x );
    SW_EXPECT_TRUE( read._cursor.consume( *pRoot ) == TeleportType::ResetPhysics );
    SW_EXPECT_TRUE( read._heldCursor.consume( *pHeld ) == TeleportType::ResetPhysics );
    SW_EXPECT_FALSE( read._cursor.consume( *pRoot ).has_value() );
}

SW_TEST_FILE_END()
