#include "pch.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestParentDestroy )

using namespace sw;

namespace
{
    /** @brief 옮겨 둔 부모와 그 아래 자식입니다. */
    struct ParentDestroyFixture
    {
        GameObjectManager _manager;
        GameObject*       _pParent{ nullptr };
        GameObject*       _pChild{ nullptr };
        SceneComponent*   _pChildScene{ nullptr };

        ParentDestroyFixture()
            : _pParent( _manager.createGameObject( hashed_string( "Parent" ) ) )
        {
            _pParent->addComponent<SceneComponent>()->setLocalPosition( float3{ 5.0f, 0.0f, 0.0f } );
            _pChild      = _manager.createGameObject( hashed_string( "Child" ) );
            _pChildScene = _pChild->addComponent<SceneComponent>();
            _pChildScene->setLocalPosition( float3{ 1.0f, 2.0f, 3.0f } );
            SW_REQUIRE_TRUE( _pChild->attachToParent( _pParent ) );
            _manager.beginPlay();
        }

        void flush()
        {
            _manager.update( GameSeconds{ 1.0f / 60.0f } );
            _manager.update( GameSeconds{ 1.0f / 60.0f } );
        }
    };
} // namespace

SW_TEST_CASE( ParentDestroyTest, ChildrenGoWithTheirParentByDefault )
{
    ParentDestroyFixture   fixture;
    const GameObjectHandle child = fixture._pChild->getHandle();
    fixture._manager.destroyGameObject( fixture._pParent );
    fixture.flush();
    SW_EXPECT_TRUE( fixture._manager.resolveGameObject( child ) == nullptr );
}

// 표시한 자식은 루트가 되어 있던 자리에 남는다.
SW_TEST_CASE( ParentDestroyTest, KeptChildStaysWhereItWas )
{
    ParentDestroyFixture fixture;
    fixture._pChild->setKeptWhenParentDestroyed( true );
    const GameObjectHandle child = fixture._pChild->getHandle();
    fixture._manager.destroyGameObject( fixture._pParent );
    fixture.flush();
    SW_REQUIRE_TRUE( fixture._manager.resolveGameObject( child ) == fixture._pChild );
    SW_EXPECT_TRUE( fixture._pChildScene->getParent() == nullptr );
    const float3 world = fixture._pChildScene->getWorldPosition();
    SW_EXPECT_NEAR( 6.0f, world._x, 1e-3f );
    SW_EXPECT_NEAR( 2.0f, world._y, 1e-3f );
    SW_EXPECT_NEAR( 3.0f, world._z, 1e-3f );
}

// 자식만 지워도 부모는 그대로다.
SW_TEST_CASE( ParentDestroyTest, DestroyingAChildLeavesTheParent )
{
    ParentDestroyFixture   fixture;
    const GameObjectHandle parent = fixture._pParent->getHandle();
    fixture._manager.destroyGameObject( fixture._pChild );
    fixture.flush();
    SW_EXPECT_TRUE( fixture._manager.resolveGameObject( parent ) == fixture._pParent );
    SW_EXPECT_TRUE( fixture._pParent->getPrimarySceneComponent()->getChildren().empty() );
}

// 가운데 자식을 떼면 마지막 자식이 그 자리로 온다. 옮겨 온 자식의 자리도 함께 바뀌어야 그다음 떼기가 맞는 칸을 지운다.
SW_TEST_CASE( ParentDestroyTest, DetachingSiblingsInAnyOrderKeepsTheChildList )
{
    GameObjectManager manager;
    GameObject*       pParent     = manager.createGameObject( hashed_string( "Parent" ) );
    SceneComponent*   pParentRoot = pParent->addComponent<SceneComponent>();
    SceneComponent*   children[3] = {};
    for ( uint32 i = 0; i < 3; ++i )
    {
        GameObject* pChild = manager.createGameObject( hashed_string( "Child" ) );
        children[i]        = pChild->addComponent<SceneComponent>();
        SW_REQUIRE_TRUE( pChild->attachToParent( pParent ) );
    }
    const auto hasChild = [pParentRoot]( const SceneComponent* pChild )
    {
        for ( const SceneComponent* pListed : pParentRoot->getChildren() )
        {
            if ( pListed == pChild )
                return true;
        }
        return false;
    };

    children[1]->detachFromComponent();
    SW_EXPECT_EQUAL(2u, static_cast<uint32>( pParentRoot->getChildren().size() ) );
    SW_EXPECT_TRUE( hasChild( children[0] ) && hasChild( children[2] ) && hasChild( children[1] ) == false );

    children[2]->detachFromComponent(); // 앞 떼기로 1 번 칸에 옮겨 온 자식
    SW_EXPECT_EQUAL(1u, static_cast<uint32>( pParentRoot->getChildren().size() ) );
    SW_EXPECT_TRUE( hasChild( children[0] ) && hasChild( children[2] ) == false );

    SW_REQUIRE_TRUE( children[1]->attachToComponent( pParentRoot ) );
    children[0]->detachFromComponent();
    SW_EXPECT_EQUAL(1u, static_cast<uint32>( pParentRoot->getChildren().size() ) );
    SW_EXPECT_TRUE( hasChild( children[1] ) );
    SW_EXPECT_TRUE( children[0]->getParent() == nullptr && children[1]->getParent() == pParentRoot );
}

SW_TEST_FILE_END()
