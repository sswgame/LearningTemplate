// PlayerConditionsTest — 플레이어 문맥의 호감 조건 · 동작(nogpu, 에셋 없음).
#include "pch.h"

#include "Engine/Gameplay/Behavior/ConditionExpr.h"
#include "Engine/Gameplay/Behavior/GameActionCall.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/WalletComponent.h"
#include "Game/Framework/Runtime/Gameplay/Law/IWantedLevelSource.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/PlayerConditions.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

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

    /** @brief 정한 수배 단계를 내는 원천입니다. 비면 아직 열리지 않은 판이다. */
    struct FixedWantedLevel final : IWantedLevelSource
    {
        optional<int32> _level{};

        [[nodiscard]] optional<int32> findWantedLevel() const override { return _level; }
    };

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
    GameplayAuthorityInfo::setActionTarget( world, pPlayer );
    SW_EXPECT_FALSE( evaluate( "reputationTier(elder) >= 1", world ) );
    SW_EXPECT_TRUE( invoke( "reputation.act(elder, talk)", world ) == ActionResult::Succeeded );
    SW_EXPECT_TRUE( invoke( "reputation.act(elder, talk)", world ) == ActionResult::Failed ); // 하루 한 번
    SW_EXPECT_TRUE( evaluate( "reputationTier(elder) >= 1", world ) );
    SW_EXPECT_TRUE( invoke( "reputation.add(elder, -5)", world ) == ActionResult::Succeeded ); // 하락
    SW_EXPECT_FALSE( evaluate( "reputationTier(elder) >= 1", world ) );
}

/** @brief [PlayerConditionsTest] 볼륨의 진입 동작처럼 대상 칸만 있는 문맥에서도 평판 동작은 대상의 평판을 바꾼다 */
SW_TEST_CASE( PlayerConditionsTest, ReputationActionsNeedOnlyTheTarget )
{
    ReputationCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kTierXML, "PlayerConditionsTest" ) );
    GameObjectManager    manager;
    GameObject*          pPlayer     = manager.createGameObject( hashed_string( "Player" ) );
    ReputationComponent* pReputation = pPlayer->addComponent<ReputationComponent>();
    SW_REQUIRE_TRUE( pReputation->initialize( catalog ) == GameStateInitResult::Fresh );

    GameplayContext world;
    GameplayAuthorityInfo::setActionTarget( world, pPlayer );
    SW_EXPECT_TRUE( invoke( "reputation.add(elder, 7)", world ) == ActionResult::Succeeded );
    SW_EXPECT_EQUAL( 7, pReputation->requireReputation().getValue( hashed_string( "elder" ) ) );
}

/** @brief [PlayerConditionsTest] 평판이 없는 문맥에서 단계 조건은 거짓이고 동작은 실패한다 */
SW_TEST_CASE( PlayerConditionsTest, NoReputationIsUnknown )
{
    const GameplayContext world;
    SW_EXPECT_FALSE( evaluate( "reputationTier(elder) >= 0", world ) );
    SW_EXPECT_TRUE( invoke( "reputation.act(elder, talk)", world ) == ActionResult::Failed );
}

/** @brief [PlayerConditionsTest] 재화 조건은 지갑의 통화만 센다. 지갑이 없으면 모자란다는 조건도 거짓이다 */
SW_TEST_CASE( PlayerConditionsTest, MoneyReadsTheWalletCurrency )
{
    GameObjectManager manager;
    GameObject*       pPlayer = manager.createGameObject( hashed_string( "Player" ) );
    GameplayContext   noWallet;
    PlayerConditions::fill( *pPlayer, &manager, noWallet );
    SW_EXPECT_FALSE( evaluate( "money >= 0", noWallet ) );
    SW_EXPECT_FALSE( evaluate( "money < 10", noWallet ) );
    SW_EXPECT_FALSE( evaluate( "money != 10", noWallet ) );

    WalletComponent* pWallet = pPlayer->addComponent<WalletComponent>();
    test::ReflectedFieldRead::write( *pWallet, "_currency", hashed_string( "Gold" ) );
    GameplayContext world;
    PlayerConditions::fill( *pPlayer, &manager, world );
    SW_EXPECT_TRUE( evaluate( "money < 10", world ) );
    SW_EXPECT_TRUE( pWallet->getWallet().add( hashed_string( "Gem" ), 100 ) );
    SW_EXPECT_FALSE( evaluate( "money >= 10", world ) );
    SW_EXPECT_TRUE( pWallet->getWallet().add( hashed_string( "Gold" ), 10 ) );
    SW_EXPECT_TRUE( evaluate( "money >= 10", world ) );
}

/** @brief [PlayerConditionsTest] 수배 조건은 단계를 읽고, 수배를 아는 것이 없거나 판이 열리지 않았으면 `== 0` 도 거짓이다 */
SW_TEST_CASE( PlayerConditionsTest, WantedReadsTheLevel )
{
    GameplayContext world;
    SW_EXPECT_FALSE( evaluate( "wanted == 0", world ) );
    FixedWantedLevel source;
    world.set<WantedLevelContextKey>( &source );
    SW_EXPECT_FALSE( evaluate( "wanted == 0", world ) );
    source._level = 0;
    SW_EXPECT_TRUE( evaluate( "wanted == 0", world ) );
    source._level = 3;
    SW_EXPECT_FALSE( evaluate( "wanted == 0", world ) );
    SW_EXPECT_TRUE( evaluate( "wanted >= 3", world ) );
}

SW_TEST_FILE_END()
