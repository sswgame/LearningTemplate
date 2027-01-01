// InventoryGameActionsTest — 지급 동작(`item.give` · `money.add` · `loot.grant`)의 서버 권한 · 가득 찬 가방의 보관 · 퀘스트 보상 한 번, 조건 `questActive` · `hasItem`(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"
#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다
#include "Engine/Gameplay/Behavior/ConditionExpr.h"
#include "Engine/Gameplay/Behavior/GameActionCall.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"

#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Character/Control/Controller/PlayerControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/WalletComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/IItemCollector.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/PlayerConditions.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLogComponent.h"

#include "Foundation/Network/Message/NetMessageRouter.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Foundation/Network/FakeNetPeers.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestInventoryGameActions )

using namespace sw;

namespace
{
    constexpr const utf8* kItemXML = R"(<ItemCatalog>
  <Item id="potion" name="Potion" category="Loot" maxStack="5" value="1"/>
  <Item id="gem" name="Gem" category="Loot" maxStack="5" value="1"/>
</ItemCatalog>)";

    constexpr const utf8* kLootXML = R"(<LootCatalog>
  <Table id="chest" rolls="0"><Always item="gem" min="2" max="2"/><Always currency="Gold" min="7" max="7"/></Table>
</LootCatalog>)";

    constexpr const utf8* kQuestXML = R"xml(<QuestCatalog>
  <Quest id="deliver">
    <Stage id="carry" next="report"><Objective type="Interact" target="drop"/></Stage>
    <Stage id="report" next="done"><Objective type="Interact" target="talk"/></Stage>
    <Stage id="done" complete="true"><Reward><Action call="item.give(potion)"/><Action call="money.add(5)"/></Reward></Stage>
  </Quest>
</QuestCatalog>)xml";

    struct InventoryGameActionsTestUtil
    {
        /** @brief 4 칸 가방과 `Gold` 지갑을 @p player 에 답니다. @p items 는 가방보다 오래 살아야 합니다. */
        static void addBagAndWallet( GameObject& player, const ItemCatalog& items, int32 slotCount )
        {
            InventoryDesc settings;
            settings._slotCount = slotCount;
            SW_EXPECT_TRUE( player.addComponent<InventoryComponent>()->initialize( items, settings ) == GameStateInitResult::Fresh );
            test::ReflectedFieldRead::write( *player.addComponent<WalletComponent>(), "_currency", hashed_string( "Gold" ) );
        }

        static int64 getGold( const GameObject& player ) { return player.getComponent<WalletComponent>()->getWallet().getBalance( hashed_string( "Gold" ) ); }

        static int32 countItem( const GameObject& player, const utf8* pItem ) { return player.getComponent<InventoryComponent>()->countItem( hashed_string( pItem ) ); }

        static ActionResult invoke( string_view text, GameObject& target )
        {
            GameActionCall call;
            if ( GameActionCall::compileText( text, "InventoryGameActionsTest", call ) == false )
                return ActionResult::Failed;
            ActionContext context;
            GameplayAuthorityInfo::setActionTarget( context._world, &target );
            return call.invoke( context );
        }

        static bool evaluate( const utf8* pText, const GameplayContext& context )
        {
            ConditionExpr expr;
            return ConditionExpr::compile( pText, "InventoryGameActionsTest", expr, ConditionNameResolver::none() ) && expr.evaluate( context );
        }

        /** @brief 전리품 표 파일을 @p domain 에 쓰고 `chest` 를 주는 호출 글을 냅니다. */
        static string writeChestLoot( const test::ScopedScratchDomain& domain )
        {
            SW_EXPECT_TRUE( FileUtil::writeFile( domain.makeDiskPath( "grant.loot.xml" ), kLootXML ).has_value() );
            StringBuilder<constant::buffer::kMax256> text;
            text.appendFormat( "loot.grant(catalog=%#, table=chest)", test::ScopedScratchDomain::makeID( "grant.loot.xml" ).str().c_str() );
            return text.toString();
        }
    };
} // namespace

/** @brief [InventoryGameActionsTest] 폰에게 준 것은 조종자의 가방 · 지갑에 들어간다. 모르는 아이템 · 표, 모자란 지불, 0 개는 아무것도 바꾸지 않는다 */
SW_TEST_CASE( InventoryGameActionsTest, GrantsGoToThePlayerOfThePawn )
{
    SW_EXPECT_LOG( "Control.AxisActionNotInInputMap" ); // 기본 폰의 Look 축이 빈 입력 맵에 없다
    SW_EXPECT_LOG( "InventoryActions.UnknownItem" );
    SW_EXPECT_LOG( "InventoryActions.UnknownLootTable" );
    SW_EXPECT_LOG( "GameAction.Invalid" ); // 0 개는 읽기에서 거절한다
    const test::ScopedScratchDomain domain;
    const string                    grantChest = InventoryGameActionsTestUtil::writeChestLoot( domain );
    ItemCatalog                     items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( kItemXML, "InventoryGameActionsTest" ) );

    GameObjectManager          manager;
    GameObject*                pController = manager.createGameObject( hashed_string( "Controller" ) );
    PlayerControllerComponent* pPlayer     = pController->addComponent<PlayerControllerComponent>();
    GameObject*                pPawnObject = manager.createGameObject( hashed_string( "Pawn" ) );
    PawnComponent*             pPawn       = pPawnObject->addComponent<PawnComponent>();
    InventoryGameActionsTestUtil::addBagAndWallet( *pController, items, 4 );
    manager.beginPlay();
    pPlayer->possess( *pPawn );

    SW_EXPECT_TRUE( InventoryGameActionsTestUtil::invoke( "item.give(potion, 3)", *pPawnObject ) == ActionResult::Succeeded );
    SW_EXPECT_TRUE( InventoryGameActionsTestUtil::invoke( "money.add(10)", *pPawnObject ) == ActionResult::Succeeded );
    SW_EXPECT_TRUE( InventoryGameActionsTestUtil::invoke( "money.add(-4)", *pPawnObject ) == ActionResult::Succeeded );
    SW_EXPECT_TRUE( InventoryGameActionsTestUtil::invoke( "money.add(-30)", *pPawnObject ) == ActionResult::Failed ); // 빚을 내지 않는다
    SW_EXPECT_TRUE( InventoryGameActionsTestUtil::invoke( grantChest, *pPawnObject ) == ActionResult::Succeeded );
    SW_EXPECT_TRUE( InventoryGameActionsTestUtil::invoke( "item.give(no_such_item)", *pPawnObject ) == ActionResult::Failed );
    SW_EXPECT_TRUE( InventoryGameActionsTestUtil::invoke( "loot.grant(catalog=testproject/grant.loot.xml, table=no_such_table)", *pPawnObject ) == ActionResult::Failed );
    GameActionCall zeroCount;
    SW_EXPECT_FALSE( GameActionCall::compileText( "item.give(potion, 0)", "InventoryGameActionsTest", zeroCount ) );

    SW_EXPECT_EQUAL( 3, InventoryGameActionsTestUtil::countItem( *pController, "potion" ) );
    SW_EXPECT_EQUAL( 2, InventoryGameActionsTestUtil::countItem( *pController, "gem" ) );
    SW_EXPECT_EQUAL( 0, InventoryGameActionsTestUtil::countItem( *pController, "no_such_item" ) );
    SW_EXPECT_EQUAL( static_cast<int64>( 13 ), InventoryGameActionsTestUtil::getGold( *pController ) );

    // 조건도 폰에서 조종자의 가방을 본다
    GameplayContext world;
    PlayerConditions::fill( *pPawnObject, &manager, world );
    SW_EXPECT_TRUE( InventoryGameActionsTestUtil::evaluate( "hasItem(potion, 3)", world ) );
    SW_EXPECT_FALSE( InventoryGameActionsTestUtil::evaluate( "hasItem(potion, 4)", world ) );
    SW_EXPECT_TRUE( InventoryGameActionsTestUtil::evaluate( "hasItem(gem)", world ) );
    SW_EXPECT_TRUE( InventoryGameActionsTestUtil::evaluate( "money >= 13", world ) );
    manager.endPlay();
}

/** @brief [InventoryGameActionsTest] 보관할 일지가 없으면, 가방에 다 들어가지 않는 전리품은 통화도 주지 않는다 */
SW_TEST_CASE( InventoryGameActionsTest, LootThatDoesNotFitGivesNothing )
{
    const test::ScopedScratchDomain domain;
    const string                    grantChest = InventoryGameActionsTestUtil::writeChestLoot( domain );
    ItemCatalog                     items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( kItemXML, "InventoryGameActionsTest" ) );
    GameObjectManager manager;
    GameObject*       pPlayer = manager.createGameObject( hashed_string( "Player" ) );
    InventoryGameActionsTestUtil::addBagAndWallet( *pPlayer, items, 1 );

    SW_EXPECT_TRUE( InventoryGameActionsTestUtil::invoke( "item.give(potion)", *pPlayer ) == ActionResult::Succeeded );
    SW_EXPECT_TRUE( InventoryGameActionsTestUtil::invoke( grantChest, *pPlayer ) == ActionResult::Failed );
    SW_EXPECT_EQUAL( 0, InventoryGameActionsTestUtil::countItem( *pPlayer, "gem" ) );
    SW_EXPECT_EQUAL( static_cast<int64>( 0 ), InventoryGameActionsTestUtil::getGold( *pPlayer ) );
}

/** @brief [InventoryGameActionsTest] 가방이 차면 아이템은 일지에 보관하고 통화는 준다. 자리가 나면 일지 컴포넌트가 넣는다 */
SW_TEST_CASE( InventoryGameActionsTest, FullBagKeepsTheGrantInTheQuestLog )
{
    const test::ScopedScratchDomain domain;
    const string                    grantChest = InventoryGameActionsTestUtil::writeChestLoot( domain );
    ItemCatalog                     items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( kItemXML, "InventoryGameActionsTest" ) );
    QuestCatalog quests;
    SW_REQUIRE_TRUE( quests.loadFromDetachedText( kQuestXML, "InventoryGameActionsTest" ) );
    GameObjectManager  manager;
    GameObject*        pPlayer = manager.createGameObject( hashed_string( "Player" ) );
    QuestLogComponent* pQuests = pPlayer->addComponent<QuestLogComponent>();
    InventoryGameActionsTestUtil::addBagAndWallet( *pPlayer, items, 1 );
    SW_REQUIRE_TRUE( pQuests->initialize( quests ) == GameStateInitResult::Fresh );
    manager.beginPlay();

    SW_EXPECT_TRUE( InventoryGameActionsTestUtil::invoke( "item.give(potion)", *pPlayer ) == ActionResult::Succeeded );
    SW_EXPECT_TRUE( InventoryGameActionsTestUtil::invoke( grantChest, *pPlayer ) == ActionResult::Succeeded );
    SW_EXPECT_TRUE( InventoryGameActionsTestUtil::invoke( "item.give(gem)", *pPlayer ) == ActionResult::Succeeded );
    manager.update( GameSeconds{ 1.0f / 60.0f } ); // 자리가 없는 동안은 그대로 보관한다
    const hashed_string gem( "gem" );
    SW_EXPECT_EQUAL( 3, pQuests->requireQuestLog().getHeldItems().getItemCount( gem ) );
    SW_EXPECT_EQUAL( 0, InventoryGameActionsTestUtil::countItem( *pPlayer, "gem" ) );
    SW_EXPECT_EQUAL( static_cast<int64>( 7 ), InventoryGameActionsTestUtil::getGold( *pPlayer ) );

    IItemCollector* const pBag = IItemCollector::findForTarget( *pPlayer );
    SW_REQUIRE_TRUE( pBag != nullptr && pBag->consumeItem( hashed_string( "potion" ), 1 ) );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_EQUAL( 3, InventoryGameActionsTestUtil::countItem( *pPlayer, "gem" ) );
    SW_EXPECT_TRUE( pQuests->requireQuestLog().getHeldItems().isEmpty() );
    manager.endPlay();
}

/** @brief [InventoryGameActionsTest] 조종자(일지 주인)에게 준 것은 가방 · 지갑이 폰에 있으면 폰의 것에 들어간다 */
SW_TEST_CASE( InventoryGameActionsTest, GrantToTheControllerReachesThePawnBag )
{
    SW_EXPECT_LOG( "Control.AxisActionNotInInputMap" ); // 기본 폰의 Look 축이 빈 입력 맵에 없다
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( kItemXML, "InventoryGameActionsTest" ) );
    GameObjectManager          manager;
    GameObject*                pController = manager.createGameObject( hashed_string( "Controller" ) );
    PlayerControllerComponent* pPlayer     = pController->addComponent<PlayerControllerComponent>();
    GameObject*                pPawnObject = manager.createGameObject( hashed_string( "Pawn" ) );
    PawnComponent*             pPawn       = pPawnObject->addComponent<PawnComponent>();
    InventoryGameActionsTestUtil::addBagAndWallet( *pPawnObject, items, 4 );
    manager.beginPlay();
    pPlayer->possess( *pPawn );

    SW_EXPECT_TRUE( InventoryGameActionsTestUtil::invoke( "item.give(potion)", *pController ) == ActionResult::Succeeded );
    SW_EXPECT_EQUAL( 1, InventoryGameActionsTestUtil::countItem( *pPawnObject, "potion" ) );
    SW_EXPECT_TRUE( InventoryGameActionsTestUtil::invoke( "money.add(5)", *pController ) == ActionResult::Succeeded );
    SW_EXPECT_EQUAL( static_cast<int64>( 5 ), InventoryGameActionsTestUtil::getGold( *pPawnObject ) );
    manager.endPlay();
}

/** @brief [InventoryGameActionsTest] 넷 클라이언트의 월드에서 부른 지급 · 차감 · 평판 · 오브젝트 파괴 동작은 거절하고 아무것도 바꾸지 않는다. 조건은 읽고, 대상 칸은 `Local` 일에만 열린다 */
SW_TEST_CASE( InventoryGameActionsTest, ClientWorldIsRefused )
{
    const test::ScopedScratchDomain domain;
    const string                    grantChest = InventoryGameActionsTestUtil::writeChestLoot( domain );
    ItemCatalog                     items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( kItemXML, "InventoryGameActionsTest" ) );
    ReputationCatalog factions;
    SW_REQUIRE_TRUE( factions.loadFromDetachedText( R"(<ReputationCatalog><Faction id="elder" min="0" max="100" start="0"><Tier name="Stranger" min="0"/></Faction></ReputationCatalog>)",
                                                    "InventoryGameActionsTest" ) );

    test::FakeNetPeers peers{ NetPeerRole::Client };
    NetMessageRouter   router;
    GameObjectManager  manager;
    SceneNetContext    link;
    link._pPeers  = &peers;
    link._pRouter = &router;
    link._role    = NetPeerRole::Client;
    SW_REQUIRE_TRUE( manager.getSubsystem<SceneNetContextSubsystem>().link( link, 0 ) );
    GameObject*          pPlayer     = manager.createGameObject( hashed_string( "Player" ) );
    ReputationComponent* pReputation = pPlayer->addComponent<ReputationComponent>();
    InventoryGameActionsTestUtil::addBagAndWallet( *pPlayer, items, 4 );
    SW_REQUIRE_TRUE( pReputation->initialize( factions ) == GameStateInitResult::Fresh );
    SW_REQUIRE_TRUE( pPlayer->getComponent<WalletComponent>()->getWallet().add( hashed_string( "Gold" ), 10 ) );

    SW_EXPECT_TRUE( InventoryGameActionsTestUtil::invoke( "item.give(potion)", *pPlayer ) == ActionResult::Failed );
    SW_EXPECT_TRUE( InventoryGameActionsTestUtil::invoke( "money.add(100)", *pPlayer ) == ActionResult::Failed );
    SW_EXPECT_TRUE( InventoryGameActionsTestUtil::invoke( "money.add(-5)", *pPlayer ) == ActionResult::Failed );
    SW_EXPECT_TRUE( InventoryGameActionsTestUtil::invoke( grantChest, *pPlayer ) == ActionResult::Failed );
    SW_EXPECT_TRUE( InventoryGameActionsTestUtil::invoke( "object.destroy", *pPlayer ) == ActionResult::Failed );
    SW_EXPECT_FALSE( pPlayer->isDestroyed() );
    ActionContext targetOnly;
    GameplayAuthorityInfo::setActionTarget( targetOnly._world, pPlayer );
    SW_EXPECT_TRUE( GameplayAuthorityInfo::findActionTarget( targetOnly, GameplayAuthority::Local ) == pPlayer );
    SW_EXPECT_TRUE( GameplayAuthorityInfo::findActionTarget( targetOnly, GameplayAuthority::Server ) == nullptr );
    vector<GameActionCall> listReputation;
    SW_REQUIRE_TRUE( PlayerConditions::compileCalls( "reputation.add(elder, 5)", "InventoryGameActionsTest", listReputation ) );
    PlayerConditions::invokeForPlayer( *pPlayer, &manager, listReputation );

    SW_EXPECT_EQUAL( 0, InventoryGameActionsTestUtil::countItem( *pPlayer, "potion" ) );
    SW_EXPECT_EQUAL( static_cast<int64>( 10 ), InventoryGameActionsTestUtil::getGold( *pPlayer ) );
    SW_EXPECT_EQUAL( 0, pReputation->requireReputation().getValue( hashed_string( "elder" ) ) );
    GameplayContext world;
    PlayerConditions::fill( *pPlayer, &manager, world );
    SW_EXPECT_TRUE( InventoryGameActionsTestUtil::evaluate( "money >= 10", world ) );
}

/** @brief [InventoryGameActionsTest] 퀘스트 단계 보상의 지급은 일지 주인에게 한 번만 간다. `questActive` 는 지금 단계를 본다 */
SW_TEST_CASE( InventoryGameActionsTest, QuestRewardGrantsOnce )
{
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( kItemXML, "InventoryGameActionsTest" ) );
    QuestCatalog quests;
    SW_REQUIRE_TRUE( quests.loadFromDetachedText( kQuestXML, "InventoryGameActionsTest" ) );
    GameObjectManager  manager;
    GameObject*        pPlayer = manager.createGameObject( hashed_string( "Player" ) );
    QuestLogComponent* pQuests = pPlayer->addComponent<QuestLogComponent>();
    InventoryGameActionsTestUtil::addBagAndWallet( *pPlayer, items, 4 );
    SW_REQUIRE_TRUE( pQuests->initialize( quests ) == GameStateInitResult::Fresh );
    manager.beginPlay();
    QuestLog&           log = pQuests->requireQuestLog();
    const hashed_string deliver( "deliver" );
    const hashed_string interact = QuestObjective::getCountedTypeName( QuestTrackedObjectiveType::Interact );

    GameplayContext world;
    PlayerConditions::fill( *pPlayer, &manager, world );
    SW_EXPECT_FALSE( InventoryGameActionsTestUtil::evaluate( "questActive(deliver)", world ) );
    SW_REQUIRE_TRUE( log.start( deliver, 1 ) == QuestStartResult::Ok );
    SW_EXPECT_TRUE( InventoryGameActionsTestUtil::evaluate( "questActive(deliver)", world ) );
    SW_EXPECT_TRUE( InventoryGameActionsTestUtil::evaluate( "questActive(deliver, carry)", world ) );
    SW_EXPECT_FALSE( InventoryGameActionsTestUtil::evaluate( "questActive(deliver, report)", world ) );
    (void)log.notify( interact, hashed_string( "drop" ), 1 );
    SW_EXPECT_TRUE( InventoryGameActionsTestUtil::evaluate( "questActive(deliver, report)", world ) );
    (void)log.notify( interact, hashed_string( "talk" ), 1 );
    SW_EXPECT_FALSE( InventoryGameActionsTestUtil::evaluate( "questActive(deliver)", world ) );
    SW_EXPECT_TRUE( InventoryGameActionsTestUtil::evaluate( "questDone(deliver)", world ) );

    // 끝난 퀘스트는 다시 받지 못하고, 같은 신호를 또 보내도 더 주지 않는다
    (void)log.notify( interact, hashed_string( "talk" ), 1 );
    SW_EXPECT_TRUE( log.start( deliver, 1 ) == QuestStartResult::AlreadyDone );
    SW_EXPECT_EQUAL( 1, InventoryGameActionsTestUtil::countItem( *pPlayer, "potion" ) );
    SW_EXPECT_EQUAL( static_cast<int64>( 5 ), InventoryGameActionsTestUtil::getGold( *pPlayer ) );
    manager.endPlay();
}

SW_TEST_FILE_END()
