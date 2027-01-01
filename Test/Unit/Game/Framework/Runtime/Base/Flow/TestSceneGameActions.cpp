// SceneGameActionsTest — 씬 행동의 판정: `layer.set` 이 대상이 선 씬의 레이어를 켜고 끄며, 흐름이 없는 곳의 `world.travel` · `world.transition` · `run.end` 와 대상 없는 호출은 실패다(nogpu, 에셋 없음).
// 이동이 도착하고 판이 끝나는지, 넷 세션의 거절은 `WorldSubsystemTest` 가 본다.
#include "pch.h"

#include "Engine/Gameplay/Behavior/GameActionCall.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDataLayerSubsystem.h"
#include "Engine/World/Scene/SceneDocument.h"

#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Scene/SceneTestNode.h"

SW_TEST_FILE_BEGIN( TestSceneGameActions )

using namespace sw;

namespace
{
    /** @brief 행동 글 @p pText 를 @p pTarget 을 대상으로 부릅니다. nullptr 이면 대상 칸을 비운다. */
    ActionResult invokeText( const utf8* pText, GameObject* pTarget )
    {
        GameActionCall call;
        SW_EXPECT_TRUE( GameActionCall::compileText( pText, "test", call ) );
        ActionContext context;
        if ( pTarget != nullptr )
            GameplayAuthorityInfo::setActionTarget( context._world, pTarget );
        return call.invoke( context );
    }
} // namespace

/** @brief [SceneGameActionsTest] `layer.set` 은 대상이 선 씬의 레이어를 켜고 끈다. 씬이 선언하지 않은 레이어면 오류이고 실패다 */
SW_TEST_CASE( SceneGameActionsTest, LayerSetSwitchesTheSceneLayer )
{
    SceneDocument     document{};
    SceneDataLayerDef night;
    night._name      = "Night";
    document._name   = "Town";
    document._bValid = true;
    document._sceneSettings._listDataLayer.push_back( night );
    document._listGameObjectNode.push_back( test::SceneTestNode::make( 1, "Visitor", "0,0,0" ) );
    Scene scene{ "Town" };
    SW_REQUIRE_TRUE( scene.instantiate( document ) );
    GameObjectManager& objects = *scene.getObjectManager();
    objects.mergePendingAdds();
    GameObject* const pVisitor = objects.findGameObjectByName( hashed_string( "Visitor" ) );
    SW_REQUIRE_NOT_NULL( pVisitor );
    const SceneDataLayerSubsystem& layers = objects.getSubsystem<SceneDataLayerSubsystem>();
    SW_REQUIRE_FALSE( layers.isLayerActive( "Night" ) );

    SW_EXPECT_TRUE( invokeText( "layer.set(Night, true)", pVisitor ) == ActionResult::Succeeded );
    SW_EXPECT_TRUE( layers.isLayerActive( "Night" ) );
    SW_EXPECT_TRUE( invokeText( "layer.set(Night, false)", pVisitor ) == ActionResult::Succeeded );
    SW_EXPECT_FALSE( layers.isLayerActive( "Night" ) );

    SW_EXPECT_LOG( "SceneDataLayers.LayerNotDeclared" );
    SW_EXPECT_TRUE( invokeText( "layer.set(Noon, true)", pVisitor ) == ActionResult::Failed );
    SW_EXPECT_TRUE( invokeText( "layer.set(Night, true)", nullptr ) == ActionResult::Failed );
    SW_EXPECT_FALSE( layers.isLayerActive( "Night" ) );
}

/** @brief [SceneGameActionsTest] 월드 흐름이 없는 범위(도구 · 테스트)의 `world.travel` · `world.transition` · `run.end` 는 실패다. 레이어를 적지 않은 `layer.set` 은 읽히지 않는다 */
SW_TEST_CASE( SceneGameActionsTest, TravelWithoutTheWorldFlowFails )
{
    GameObjectManager manager;
    GameObject* const pVisitor = manager.createGameObject( hashed_string( "Visitor" ) );
    SW_REQUIRE_NOT_NULL( pVisitor );
    SW_EXPECT_TRUE( invokeText( "world.travel(cave)", pVisitor ) == ActionResult::Failed );
    SW_EXPECT_TRUE( invokeText( "world.transition(to_cave)", pVisitor ) == ActionResult::Failed );
    SW_EXPECT_TRUE( invokeText( "run.end", pVisitor ) == ActionResult::Failed );

    SW_EXPECT_LOG( "GameAction.Invalid" );
    GameActionCall unnamed;
    SW_EXPECT_FALSE( GameActionCall::compileText( "layer.set", "test", unnamed ) );
}

SW_TEST_FILE_END()
