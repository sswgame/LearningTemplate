// GameObjectEventsTest — 오브젝트 사건(`GameObjectEvents`)은 구독한 컴포넌트에만 구독 차례로 가고, 사건 안의 구독 해지는 그 자리에서 듣지 않게 하며,
// 컴포넌트가 사라지면 구독이 풀린다. 듣는 쪽이 없는 오브젝트는 묶음을 만들지 않는다(nogpu, 물리 없음).
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Framework/TestCaseRegistration.h"

namespace sw
{
    /** @brief 맞음 · 접촉 시작을 구독해 받은 차례를 남깁니다(파일 머리말). */
    REFLECT( HideInMenu )
    struct EventListenerTestComponent : public Component
    {
        REFLECT_BODY();
        vector<uint32>* _pListLog{ nullptr };          ///< 맞음을 받을 때마다 `_id` 를 넣는다(여러 컴포넌트가 함께 쓴다)
        Subscription*   _pReleaseOnHit{ nullptr }; ///< 맞음을 받으면 풀 구독(자기 것 · 남의 것)
        uint32          _id{ 0 };
        uint32          _collisionBeginCount{ 0 };
        Subscription    _hitSubscription;
        Subscription    _collisionBeginSubscription;

        explicit EventListenerTestComponent( GameObject& owner )
            : Component{ owner }
        {
        }

        void handleHit( const HitInfo& hit ) const
        {
            (void)hit;
            if ( _pListLog != nullptr )
                _pListLog->push_back( _id );
            if ( _pReleaseOnHit != nullptr )
                _pReleaseOnHit->reset();
        }

        void handleCollisionBegin( const CollisionInfo& collision )
        {
            (void)collision;
            ++_collisionBeginCount;
        }

    protected:
        void onRegister( GameObjectManager& manager ) override
        {
            Component::onRegister( manager );
            _hitSubscription            = GameObjectEvents::listen<&EventListenerTestComponent::handleHit>( *this, &GameObjectEvents::_hitReceived );
            _collisionBeginSubscription = GameObjectEvents::listen<&EventListenerTestComponent::handleCollisionBegin>( *this, &GameObjectEvents::_collisionBegin );
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestGameObjectEvents )

using namespace sw;

namespace
{
    void broadcastHit( const GameObject& target )
    {
        GameObjectEvents::broadcast( target, &GameObjectEvents::_hitReceived, HitInfo{} );
    }

    /** @brief @p pObject 에 기록 컴포넌트를 붙이고 번호 · 기록을 겁니다. */
    EventListenerTestComponent* addListenerComponent( GameObject* pObject, uint32 id, vector<uint32>& listLog )
    {
        EventListenerTestComponent* pListener = pObject->addComponent<EventListenerTestComponent>();
        if ( pListener != nullptr )
        {
            pListener->_id   = id;
            pListener->_pListLog = &listLog;
        }
        return pListener;
    }
} // namespace

/** @brief [GameObjectEventsTest] 듣는 쪽이 없는 오브젝트는 묶음이 없고 사건은 아무것도 하지 않는다 — 구독은 첫 구독 때 묶음을 만든다 */
SW_TEST_CASE( GameObjectEventsTest, NoListenerMeansNoEventBlock )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Plain" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    (void)pObject->addComponent<SceneComponent>();
    SW_EXPECT_TRUE( pObject->findEvents() == nullptr );
    broadcastHit( *pObject ); // 묶음이 없으면 그냥 돌아온다

    vector<uint32> listLog;
    SW_REQUIRE_NOT_NULL( addListenerComponent( pObject, 1, listLog ) );
    SW_REQUIRE_NOT_NULL( pObject->findEvents() );
    broadcastHit( *pObject );
    SW_EXPECT_EQUAL( size_t{ 1 }, listLog.size() );
}

/** @brief [GameObjectEventsTest] 같은 오브젝트의 여러 컴포넌트가 구독하면 모두 구독 차례로 받고, 남의 오브젝트 · 다른 사건으로는 가지 않는다 */
SW_TEST_CASE( GameObjectEventsTest, SeveralComponentsReceiveInSubscriptionOrder )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Target" ) );
    GameObject*       pOther  = manager.createGameObject( hashed_string( "Other" ) );
    SW_REQUIRE_TRUE( pObject != nullptr && pOther != nullptr );
    vector<uint32>              listLog;
    EventListenerTestComponent* pFirst  = addListenerComponent( pObject, 1, listLog );
    EventListenerTestComponent* pSecond = addListenerComponent( pObject, 2, listLog );
    EventListenerTestComponent* pThird  = addListenerComponent( pObject, 3, listLog );
    EventListenerTestComponent* pOthers = addListenerComponent( pOther, 9, listLog );
    SW_REQUIRE_TRUE( pFirst != nullptr && pSecond != nullptr && pThird != nullptr && pOthers != nullptr );

    broadcastHit( *pObject );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listLog.size() );
    SW_EXPECT_EQUAL( 1u, listLog[0] );
    SW_EXPECT_EQUAL( 2u, listLog[1] );
    SW_EXPECT_EQUAL( 3u, listLog[2] );

    // 접촉 시작은 맞음과 다른 칸이다. 맞음 기록은 늘지 않고 접촉 수만 는다.
    GameObjectEvents::broadcast( *pObject, &GameObjectEvents::_collisionBegin, CollisionInfo{} );
    SW_EXPECT_EQUAL( size_t{ 3 }, listLog.size() );
    SW_EXPECT_EQUAL( 1u, pFirst->_collisionBeginCount );
    SW_EXPECT_EQUAL( 1u, pThird->_collisionBeginCount );
    SW_EXPECT_EQUAL( 0u, pOthers->_collisionBeginCount );
}

/** @brief [GameObjectEventsTest] 꺼진 컴포넌트는 구독이 있어도 받지 않는다(가상 디스패치 때의 거름) — 다시 켜면 받는다 */
SW_TEST_CASE( GameObjectEventsTest, InactiveComponentIsSkipped )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Target" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    vector<uint32>              listLog;
    EventListenerTestComponent* pFirst  = addListenerComponent( pObject, 1, listLog );
    EventListenerTestComponent* pSecond = addListenerComponent( pObject, 2, listLog );
    SW_REQUIRE_TRUE( pFirst != nullptr && pSecond != nullptr );

    pFirst->setActive( false );
    broadcastHit( *pObject );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listLog.size() );
    SW_EXPECT_EQUAL( 2u, listLog[0] );

    pFirst->setActive( true );
    broadcastHit( *pObject );
    SW_EXPECT_EQUAL( size_t{ 3 }, listLog.size() );
}

/** @brief [GameObjectEventsTest] 사건 안에서 뒤 구독을 풀면 그 사건부터 받지 않는다 — 자기 구독을 풀어도 남은 차례는 이어진다 */
SW_TEST_CASE( GameObjectEventsTest, ReleaseDuringDispatch )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Target" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    vector<uint32>              listLog;
    EventListenerTestComponent* pFirst  = addListenerComponent( pObject, 1, listLog );
    EventListenerTestComponent* pSecond = addListenerComponent( pObject, 2, listLog );
    EventListenerTestComponent* pThird  = addListenerComponent( pObject, 3, listLog );
    SW_REQUIRE_TRUE( pFirst != nullptr && pSecond != nullptr && pThird != nullptr );

    pFirst->_pReleaseOnHit = &pSecond->_hitSubscription; // 첫째가 둘째의 구독을 푼다
    broadcastHit( *pObject );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listLog.size() );
    SW_EXPECT_EQUAL( 1u, listLog[0] );
    SW_EXPECT_EQUAL( 3u, listLog[1] );
    SW_EXPECT_FALSE( pSecond->_hitSubscription.isActive() );

    listLog.clear();
    pFirst->_pReleaseOnHit = &pFirst->_hitSubscription; // 자기 구독을 푼다 — 셋째는 이번에도 받는다
    broadcastHit( *pObject );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listLog.size() );
    SW_EXPECT_EQUAL( 1u, listLog[0] );
    SW_EXPECT_EQUAL( 3u, listLog[1] );

    listLog.clear();
    pFirst->_pReleaseOnHit = nullptr;
    broadcastHit( *pObject );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listLog.size() );
    SW_EXPECT_EQUAL( 3u, listLog[0] );
}

/** @brief [GameObjectEventsTest] 컴포넌트를 떼면 구독이 함께 풀린다 — 남은 쪽만 받고, 마지막 구독이 풀리면 칸이 빈다 */
SW_TEST_CASE( GameObjectEventsTest, RemovedComponentReleasesItsSubscription )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Target" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    vector<uint32>              listLog;
    EventListenerTestComponent* pFirst  = addListenerComponent( pObject, 1, listLog );
    EventListenerTestComponent* pSecond = addListenerComponent( pObject, 2, listLog );
    SW_REQUIRE_TRUE( pFirst != nullptr && pSecond != nullptr );

    SW_REQUIRE_TRUE( pObject->removeComponent( pFirst ) );
    broadcastHit( *pObject );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listLog.size() );
    SW_EXPECT_EQUAL( 2u, listLog[0] );

    SW_REQUIRE_TRUE( pObject->removeComponent( pSecond ) );
    SW_REQUIRE_NOT_NULL( pObject->findEvents() );
    SW_EXPECT_FALSE( pObject->findEvents()->_hitReceived.isBound() );
    SW_EXPECT_FALSE( pObject->findEvents()->_collisionBegin.isBound() );
}

SW_TEST_FILE_END()

#include "TestGameObjectEvents.cpp.gen.inl"
