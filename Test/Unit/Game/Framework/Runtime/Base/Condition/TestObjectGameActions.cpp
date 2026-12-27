// ObjectGameActionsTest — 오브젝트 동작(`object.teleport`)이 자리 없는 오브젝트를 원점으로 접지 않는다(nogpu, 에셋 없음).
#include "pch.h"

#include "Engine/Gameplay/Behavior/GameActionCall.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestObjectGameActions )

using namespace sw;

namespace
{
    struct TestObjectGameActionsInternal
    {
        /** @brief 컴파일한 @p call 을 @p target 을 대상으로 부릅니다. */
        static ActionResult invokeOn( const GameActionCall& call, GameObject& target )
        {
            ActionContext context;
            context._world.set<ActionTargetContextKey>( &target );
            return call.invoke( context );
        }
    };
} // namespace

/**
 * @brief [ObjectGameActionsTest] 목적지에 장면 컴포넌트가 없으면 `object.teleport` 는 실패하고 대상은 제자리다 — 원점으로 옮기지 않는다
 * @details 변이: 목적지 자리를 원점으로 접으면 대상이 (0,0,0) 으로 옮겨지고 동작이 성공해 진다.
 */
SW_TEST_CASE( ObjectGameActionsTest, TeleportToObjectWithoutPositionFails )
{
    using Internal = TestObjectGameActionsInternal;
    GameObjectManager     manager;
    GameObject* const     pKey      = manager.createGameObject( hashed_string( "Key" ) );
    SceneComponent* const pKeyScene = pKey->addComponent<SceneComponent>();
    SW_REQUIRE_NOT_NULL( pKeyScene );
    const float3 start{ 5.0f, 1.0f, -3.0f };
    pKeyScene->setWorldPosition( start );

    (void)manager.createGameObject( hashed_string( "Nowhere" ) ); // 장면 컴포넌트가 없다
    GameActionCall toNowhere;
    SW_REQUIRE_TRUE( GameActionCall::compileText( "object.teleport(to=Nowhere)", "test", toNowhere ) );
    SW_EXPECT_LOG( "ObjectActions.NoPosition" );
    SW_EXPECT_TRUE( Internal::invokeOn( toNowhere, *pKey ) == ActionResult::Failed );
    SW_EXPECT_TRUE( pKeyScene->getWorldPosition() == start );

    GameObject* const pHome = manager.createGameObject( hashed_string( "Home" ) );
    const float3      home{ -2.0f, 0.0f, 7.0f };
    pHome->addComponent<SceneComponent>()->setWorldPosition( home );
    GameActionCall toHome;
    SW_REQUIRE_TRUE( GameActionCall::compileText( "object.teleport(to=Home)", "test", toHome ) );
    SW_EXPECT_TRUE( Internal::invokeOn( toHome, *pKey ) == ActionResult::Succeeded );
    SW_EXPECT_TRUE( pKeyScene->getWorldPosition() == home );
}

SW_TEST_FILE_END()
