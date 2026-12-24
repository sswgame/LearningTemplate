// PlayerConditionsTest — 플레이어 문맥의 호감 조건 · 동작(nogpu, 에셋 없음).
#include "pch.h"

#include "Engine/Gameplay/Behavior/ConditionExpr.h"
#include "Engine/Gameplay/Behavior/GameActionCall.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Progression/ReputationCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/ReputationComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/PlayerConditions.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestPlayerConditions )

using namespace sw;

namespace
{
    constexpr const utf8* kTierXML = R"(<ReputationCatalog>
  <Faction id="elder" min="0" max="100" start="0">
    <Tier name="Stranger" min="0"/><Tier name="Friend" min="10"/>
    <Activity id="talk" points="10" perDay="1"/>
  </Faction>
</ReputationCatalog>)";

    bool evaluate( const utf8* pText, const GameplayContext& context )
    {
        ConditionExpr expr;
        return ConditionExpr::compile( pText, "PlayerConditionsTest", expr, ConditionNameResolver::none() ) && expr.evaluate( context );
    }

    ActionResult invoke( const utf8* pText, const GameplayContext& world )
    {
        GameActionCall call;
        if ( GameActionCall::compileText( pText, "PlayerConditionsTest", call ) == false )
            return ActionResult::Failed;
        ActionContext context;
        context._world = world;
        return call.invoke( context );
    }
} // namespace

/** @brief [PlayerConditionsTest] 대화 동작은 하루 횟수를 지키고, 단계 조건은 값이 단계를 넘으면 참이 된다 */
SW_TEST_CASE( PlayerConditionsTest, ActRaisesTierOncePerDay )
{
    ReputationCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kTierXML, "PlayerConditionsTest" ) );
    GameObjectManager    manager;
    GameObject*          pPlayer     = manager.createGameObject( hashed_string( "Player" ) );
    ReputationComponent* pReputation = pPlayer->addComponent<ReputationComponent>();
    manager.beginPlay();
    SW_REQUIRE_TRUE( pReputation->initialize( catalog ) == GameStateInitResult::Fresh );

    GameplayContext world;
    PlayerConditions::fillForActions( *pPlayer, &manager, world );
    SW_EXPECT_FALSE( evaluate( "reputationTier(elder) >= 1", world ) );
    SW_EXPECT_TRUE( invoke( "reputation.act(elder, talk)", world ) == ActionResult::Succeeded );
    SW_EXPECT_TRUE( invoke( "reputation.act(elder, talk)", world ) == ActionResult::Failed ); // 하루 한 번
    SW_EXPECT_TRUE( evaluate( "reputationTier(elder) >= 1", world ) );
    SW_EXPECT_TRUE( invoke( "reputation.add(elder, -5)", world ) == ActionResult::Succeeded ); // 하락
    SW_EXPECT_FALSE( evaluate( "reputationTier(elder) >= 1", world ) );
}

/** @brief [PlayerConditionsTest] 평판이 없는 문맥에서 단계 조건은 거짓이고 동작은 실패한다 */
SW_TEST_CASE( PlayerConditionsTest, NoReputationIsUnknown )
{
    const GameplayContext world;
    SW_EXPECT_FALSE( evaluate( "reputationTier(elder) >= 0", world ) );
    SW_EXPECT_TRUE( invoke( "reputation.act(elder, talk)", world ) == ActionResult::Failed );
}

SW_TEST_FILE_END()
