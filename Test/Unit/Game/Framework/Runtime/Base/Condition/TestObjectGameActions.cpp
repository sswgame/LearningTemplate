// ObjectGameActionsTest — 오브젝트 동작(`object.teleport`)이 자리 없는 오브젝트를 원점으로 접지 않는다(nogpu, 에셋 없음).
#include "pch.h"

#include "Engine/Gameplay/Behavior/GameActionCall.h"
#include "Engine/World/Object/Component/ComponentAssetPathUtil.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Base/Trigger/TriggerComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestObjectGameActions )

using namespace sw;

namespace
{
    /** @brief 컴파일한 @p call 을 @p target 을 대상으로 부릅니다. */
    ActionResult invokeGameActionOn( const GameActionCall& call, GameObject& target )
    {
        ActionContext context;
        GameplayAuthorityInfo::setActionTarget( context._world, &target );
        return call.invoke( context );
    }
} // namespace

/**
 * @brief [ObjectGameActionsTest] 목적지에 장면 컴포넌트가 없으면 `object.teleport` 는 실패하고 대상은 제자리다 — 원점으로 옮기지 않는다
 * @details 변이: 목적지 자리를 원점으로 접으면 대상이 (0,0,0) 으로 옮겨지고 동작이 성공해 진다.
 */
SW_TEST_CASE( ObjectGameActionsTest, TeleportToObjectWithoutPositionFails )
{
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
    SW_EXPECT_TRUE( invokeGameActionOn( toNowhere, *pKey ) == ActionResult::Failed );
    SW_EXPECT_TRUE( pKeyScene->getWorldPosition() == start );

    GameObject* const pHome = manager.createGameObject( hashed_string( "Home" ) );
    const float3      home{ -2.0f, 0.0f, 7.0f };
    pHome->addComponent<SceneComponent>()->setWorldPosition( home );
    GameActionCall toHome;
    SW_REQUIRE_TRUE( GameActionCall::compileText( "object.teleport(to=Home)", "test", toHome ) );
    SW_EXPECT_TRUE( invokeGameActionOn( toHome, *pKey ) == ActionResult::Succeeded );
    SW_EXPECT_TRUE( pKeyScene->getWorldPosition() == home );
}

/** @brief [ObjectGameActionsTest] 미리 읽기: 동작 목록 글(볼륨 진입 동작)이 가리키는 프리팹을 낸다. 호출이 아닌 값은 건너뛴다 */
SW_TEST_CASE( ObjectGameActionsTest, ActionListsListTheirPrefabs )
{
    const vector<string> expected{ "game/test/a.prefab.xml" };

    vector<string> listPath;
    SW_EXPECT_LOG( "DeclaredNameRegistry.Undeclared" ); // 플래그 표 없이 동작 글만 읽는다
    ComponentAssetPathUtil::appendActionListPaths( "flag.set(seen, 1); object.spawn(prefab=game/test/a.prefab.xml)", listPath );
    ComponentAssetPathUtil::appendActionListPaths( "0.5", listPath );
    SW_EXPECT_TRUE( listPath == expected );

    GameObjectManager       manager;
    TriggerComponent* const pTrigger = manager.createGameObject( hashed_string( "Volume" ) )->addComponent<TriggerComponent>();
    SW_REQUIRE_NOT_NULL( pTrigger );
    SW_REQUIRE_TRUE( pTrigger->setEnterActions( "object.spawn(prefab=game/test/a.prefab.xml)" ) );
    listPath.clear();
    ComponentAssetPathUtil::appendComponentActionPaths( *pTrigger, listPath );
    SW_EXPECT_TRUE( listPath == expected );
}

SW_TEST_FILE_END()
