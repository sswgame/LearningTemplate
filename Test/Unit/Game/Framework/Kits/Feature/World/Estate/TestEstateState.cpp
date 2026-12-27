#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Feature/World/Estate/Component/EstateGameModeComponent.h"
#include "Game/Framework/Kits/Feature/World/Estate/EstateCatalog.h"
#include "Game/Framework/Kits/Feature/World/Estate/EstateState.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/LifeSkillComponent.h"

#include "Framework/TestCaseRegistration.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestEstateState )

using namespace sw;

namespace
{
    constexpr const utf8* kEstateXML = R"(<EstateCatalog currency="Silver" contribution="3" transportSpeed="5" trader="pierre" affinityBonus="0" tradeXP="1" tradeBonus="0.5">
        <Node id="village" town="village" x="0" y="0"/>
        <Node id="harbor" town="harbor" x="10" y="0"/>
        <Node id="herb_field" town="village" cost="1" x="0" y="2" product="wild_herb" amount="2" jobHours="4" knowledge="herbs"/>
        <Node id="copper_mine" town="village" cost="2" x="0" y="4" product="copper_ore" jobHours="6" knowledge="ores"/>
        <Node id="pier" town="harbor" cost="1" x="10" y="2" product="sardine" jobHours="4" knowledge="tides"/>
        <Link from="village" to="herb_field"/>
        <Link from="herb_field" to="copper_mine"/>
        <Link from="harbor" to="pier"/>
        <Worker id="milo" hire="100" speed="1" stamina="3"/>
        <Good item="wild_herb" origin="village" price="10" perKm="0.1" drop="0.1" recovery="0"/>
        <Topic id="herbs" group="nature" interest="1" affinity="1"/>
        <Topic id="ores" group="craft" interest="1" affinity="1"/>
        <Topic id="tides" group="nature" interest="1" affinity="1"/>
        <Person id="pierre" turns="1" need="1" energy="1" combo="0" knowledge="herbs"/>
        <Person id="hana" turns="3" need="2" energy="1" combo="5" knowledge="herbs"/>
    </EstateCatalog>)";

    const hashed_string kVillage( "village" );
    const hashed_string kHarbor( "harbor" );
    const hashed_string kHerbField( "herb_field" );
    const hashed_string kMine( "copper_mine" );
    const hashed_string kHarborNode( "pier" );
    const hashed_string kWorker( "milo" );
    const hashed_string kHerb( "wild_herb" );
} // namespace

/** @brief [EstateStateTest] 거점은 이어진 길로만 기여도 안에서 잇는다. 다른 거점이 지나는 거점은 끊지 못하고, 끊으면 기여도를 돌려받는다 */
SW_TEST_CASE( EstateStateTest, NodesFollowLinksAndContribution )
{
    EstateCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kEstateXML, "estate" ) );
    EstateState state;

    SW_EXPECT_TRUE( state.connect( catalog, kMine ) == EstateResult::NotLinked );
    SW_REQUIRE_TRUE( state.connect( catalog, kHerbField ) == EstateResult::Ok );
    SW_REQUIRE_TRUE( state.connect( catalog, kMine ) == EstateResult::Ok );
    SW_EXPECT_TRUE( state.connect( catalog, kHarborNode ) == EstateResult::NoContribution );
    SW_EXPECT_TRUE( state.disconnect( catalog, kHerbField ) == EstateResult::InUse );
    SW_EXPECT_TRUE( state.disconnect( catalog, kMine ) == EstateResult::Ok );
    SW_EXPECT_EQUAL( 1, state.computeUsedContribution( catalog ) );
}

/** @brief [EstateStateTest] 일꾼 산출은 마을 창고에 쌓이고, 운송은 거리만큼 걸리며, 먼 마을에서 비싸게 팔리고 팔수록 시세가 떨어진다 */
SW_TEST_CASE( EstateStateTest, WorkerShipmentAndDistanceTrade )
{
    EstateCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kEstateXML, "estate" ) );
    EstateState state;
    Wallet      wallet;
    SW_REQUIRE_TRUE( state.connect( catalog, kHerbField ) == EstateResult::Ok );
    SW_EXPECT_TRUE( state.hire( catalog, kWorker, kHerbField, wallet ) == EstateResult::NoMoney );
    SW_REQUIRE_TRUE( wallet.add( hashed_string( "Silver" ), 100 ) );
    SW_REQUIRE_TRUE( state.hire( catalog, kWorker, kHerbField, wallet ) == EstateResult::Ok );

    state.advanceHours( catalog, 4 );
    SW_EXPECT_EQUAL( 2, state.getStock( kVillage, kHerb ) );
    SW_REQUIRE_TRUE( state.ship( catalog, kVillage, kHarbor, kHerb, 2 ) == EstateResult::Ok );
    state.advanceHours( catalog, 1 );
    SW_EXPECT_EQUAL( 0, state.getStock( kHarbor, kHerb ) );
    state.advanceHours( catalog, 1 );
    SW_EXPECT_EQUAL( 2, state.getStock( kHarbor, kHerb ) );

    SW_EXPECT_EQUAL( 20, state.computePrice( catalog, kHarbor, kHerb, nullptr ) );
    SW_REQUIRE_TRUE( state.sell( catalog, kHarbor, kHerb, 2, wallet, nullptr ) == EstateResult::Ok );
    SW_EXPECT_EQUAL( int64( 38 ), wallet.getBalance( hashed_string( "Silver" ) ) );
}

/** @brief [EstateStateTest] 무역 생활 산출 보너스는 파는 값을 올린다 */
SW_TEST_CASE( EstateStateTest, TradeLevelRaisesSalePrice )
{
    EstateCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kEstateXML, "estate" ) );
    GameObjectManager         manager;
    LifeSkillComponent* const pLife = manager.createGameObject( hashed_string( "Player" ) )->addComponent<LifeSkillComponent>();
    SW_REQUIRE_TRUE( pLife != nullptr );
    (void)pLife->gain( LifeSkillKind::Trading, 100000 );
    const int32 bonus = pLife->getYieldBonus( LifeSkillKind::Trading );
    SW_REQUIRE_TRUE( bonus >= 1 );

    EstateState state;
    Wallet      wallet;
    state._listStock.push_back( EstateStock{ kHarbor, kHerb, 1 } );
    // 10 G, 10 km x 0.1 이라 두 배(20 G)에 무역 보너스 1 마다 절반을 더한다.
    const int32 expected = 20 + 10 * bonus;
    SW_EXPECT_EQUAL( expected, state.computePrice( catalog, kHarbor, kHerb, pLife ) );
    SW_REQUIRE_TRUE( state.sell( catalog, kHarbor, kHerb, 1, wallet, pLife ) == EstateResult::Ok );
    SW_EXPECT_EQUAL( int64( expected ), wallet.getBalance( hashed_string( "Silver" ) ) );
}

/** @brief [EstateStateTest] 결함: 산출이 둘인 작업은 하나만 담을 자리가 있어도 돌아 나머지가 사라졌다. 모두 담지 못하면 재료 · 기운을 쓰지 않는다 */
SW_TEST_CASE( EstateStateTest, JobWithTwoOutputsNeedsRoomForBoth )
{
    EstateCatalog catalog;
    ItemCatalog   items;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<EstateCatalog currency="Silver" contribution="3" transportSpeed="5" affinityBonus="0" tradeXP="1" tradeBonus="0.5">
        <Node id="village" town="village" x="0" y="0"/>
        <Job id="saw" skill="Processing" energy="1" xp="1"><In item="wood" count="1"/><Out item="board"/><Out item="stone"/></Job>
    </EstateCatalog>)",
                                                   "estate" ) );
    SW_REQUIRE_TRUE( items.loadFromDetachedText( R"(<ItemCatalog><Item id="wood" maxStack="9"/><Item id="board" maxStack="9"/><Item id="stone" maxStack="9"/></ItemCatalog>)", "estate" ) );
    GameObjectManager         manager;
    LifeSkillComponent* const pLife = manager.createGameObject( hashed_string( "Player" ) )->addComponent<LifeSkillComponent>();
    SW_REQUIRE_TRUE( pLife != nullptr );
    const int32         energy = pLife->getEnergy();
    const hashed_string saw( "saw" );
    const hashed_string wood( "wood" );
    const hashed_string board( "board" );
    const hashed_string stone( "stone" );
    EstateState         state;
    Inventory           bag( items, 2 );
    SW_REQUIRE_EQUAL( 2, bag.addItem( wood, 2 ) ); // 나무가 하나 남아 빈 칸은 하나다

    SW_EXPECT_TRUE( state.runJob( catalog, saw, bag, *pLife ) == EstateResult::NoRoom );
    SW_EXPECT_EQUAL( 2, bag.getItemCount( wood ) );
    SW_EXPECT_EQUAL( 0, bag.getItemCount( board ) );
    SW_EXPECT_EQUAL( energy, pLife->getEnergy() );

    SW_REQUIRE_TRUE( bag.consumeItem( wood, 1 ) );
    SW_EXPECT_TRUE( state.runJob( catalog, saw, bag, *pLife ) == EstateResult::Ok ); // 나무를 쓴 칸까지 두 칸이 빈다
    SW_EXPECT_EQUAL( 1, bag.getItemCount( board ) );
    SW_EXPECT_EQUAL( 1, bag.getItemCount( stone ) );
    SW_EXPECT_EQUAL( energy - 1, pLife->getEnergy() );
}

/**
 * @brief [EstateStateTest] 결함: 창고에 맡기면 품질 묶음이 id · 수로 줄어 찾을 때 보통 묶음이 됐다. 창고는 보통 묶음만 받고 품질 묶음은 가방에 남는다.
 *        결함: 화면이 가방의 전체 수로 맡겨, 품질 묶음이 섞인 가방은 보통 묶음도 맡기지 못했다. 맡길 수 있는 수(`countPlain`)는 보통 묶음만 세고, 모자라면 이유가 `NotPlain` 이다
 * @details 변이: `EstateState::deposit` 이 `Inventory::consumeItem` 으로 빼면 품질 2 약초 하나까지 맡겨져 둘째 단언이 `Ok` 라 진다.
 *          `countPlain` 이 `Inventory::getItemCount` 를 돌려주면 첫 단언이 지고, 그 수(4)로 맡기는 줄이 `NotPlain` 이라 `Ok` 단언이 진다.
 */
SW_TEST_CASE( EstateStateTest, DepositTakesOnlyPlainStacks )
{
    EstateCatalog catalog;
    ItemCatalog   items;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kEstateXML, "estate" ) );
    SW_REQUIRE_TRUE( items.loadFromDetachedText( R"(<ItemCatalog><Item id="wild_herb" maxStack="9"/></ItemCatalog>)", "estate" ) );
    EstateState state;
    Inventory   bag( items, 4 );
    SW_REQUIRE_EQUAL( 2, bag.addItem( kHerb, 2 ) );    // 0 번 칸: 보통 둘
    SW_REQUIRE_EQUAL( 2, bag.addItem( kHerb, 2, 2 ) ); // 1 번 칸: 품질 2 둘

    SW_EXPECT_EQUAL( 2, EstateState::countPlain( bag, kHerb ) );                             // 화면이 보이고 맡기는 수 — 품질 묶음은 세지 않는다
    SW_EXPECT_TRUE( state.deposit( catalog, kVillage, kHerb, 3, bag ) == EstateResult::NotPlain ); // 가방에는 넷이지만 보통 묶음은 둘뿐이다
    SW_EXPECT_TRUE( state.deposit( catalog, kVillage, kHerb, 5, bag ) == EstateResult::NoItems );  // 가방에 다섯이 없다
    SW_EXPECT_EQUAL( 4, bag.getItemCount( kHerb ) );
    SW_REQUIRE_TRUE( state.deposit( catalog, kVillage, kHerb, EstateState::countPlain( bag, kHerb ), bag ) == EstateResult::Ok );
    SW_EXPECT_EQUAL( 0, EstateState::countPlain( bag, kHerb ) );
    SW_EXPECT_EQUAL( 2, state.getStock( kVillage, kHerb ) );
    SW_EXPECT_TRUE( bag.getSlot( 0 ).isEmpty() );
    SW_EXPECT_EQUAL( 2, bag.getSlot( 1 )._count );
    SW_EXPECT_EQUAL( 2, bag.getSlot( 1 )._quality );

    SW_REQUIRE_TRUE( state.withdraw( kVillage, kHerb, 2, bag ) == EstateResult::Ok ); // 찾은 것은 맡긴 그대로 보통 묶음이다
    SW_EXPECT_EQUAL( 2, bag.getSlot( 0 )._count );
    SW_EXPECT_EQUAL( 0, bag.getSlot( 0 )._quality );
}

/** @brief [EstateStateTest] 화제는 대화 중에, 아는 것만, 한 번씩 꺼낸다. 흥미가 차야 친밀도가 오르고 같은 묶음이 이어지면 더 오른다 */
SW_TEST_CASE( EstateStateTest, TopicPickRulesAndCombo )
{
    EstateCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kEstateXML, "estate" ) );
    GameObjectManager         manager;
    LifeSkillComponent* const pLife = manager.createGameObject( hashed_string( "Player" ) )->addComponent<LifeSkillComponent>();
    SW_REQUIRE_TRUE( pLife != nullptr );

    EstateState         state;
    const hashed_string person( "hana" );
    const hashed_string herbs( "herbs" );
    const hashed_string coast( "tides" );
    const hashed_string ores( "ores" );

    SW_EXPECT_TRUE( state.pickTopic( catalog, herbs ) == EstateResult::NotTalking );
    SW_REQUIRE_TRUE( state.startTalk( catalog, person, *pLife ) == EstateResult::Ok );
    SW_EXPECT_TRUE( state.pickTopic( catalog, hashed_string( "weather" ) ) == EstateResult::Unknown );
    SW_EXPECT_TRUE( state.pickTopic( catalog, coast ) == EstateResult::NoKnowledge );
    SW_EXPECT_EQUAL( 3, state._talkTurns ); // 거절은 차례를 쓰지 않는다

    state._listKnowledge.push_back( coast );
    state._listKnowledge.push_back( ores );
    SW_REQUIRE_TRUE( state.pickTopic( catalog, herbs ) == EstateResult::Ok );
    SW_EXPECT_EQUAL( 0, state.getAffinity( person ) ); // 흥미 1 < 2
    SW_EXPECT_TRUE( state.pickTopic( catalog, herbs ) == EstateResult::Already );
    SW_REQUIRE_TRUE( state.pickTopic( catalog, coast ) == EstateResult::Ok );
    SW_EXPECT_EQUAL( 6, state.getAffinity( person ) ); // 1 + 같은 nature 묶음 5
    SW_REQUIRE_TRUE( state.pickTopic( catalog, ores ) == EstateResult::Ok );
    SW_EXPECT_EQUAL( 7, state.getAffinity( person ) ); // 묶음이 바뀌면 덤이 없다
    SW_EXPECT_TRUE( state.pickTopic( catalog, ores ) == EstateResult::NotTalking ); // 차례를 다 썼다

    // 차례가 남은 채 자리를 떠도 다음 대화가 열린다(옛 구현은 끝내는 길이 없어 모두 거절했다). 앞 대화에서 꺼낸 화제는 새 대화에서 다시 꺼낼 수 있다.
    SW_REQUIRE_TRUE( state.startTalk( catalog, person, *pLife ) == EstateResult::Ok );
    SW_REQUIRE_TRUE( state.pickTopic( catalog, herbs ) == EstateResult::Ok );
    SW_EXPECT_EQUAL( 2, state._talkTurns );
    SW_REQUIRE_TRUE( state.startTalk( catalog, hashed_string( "pierre" ), *pLife ) == EstateResult::Ok );
    SW_EXPECT_EQUAL( 1, state._talkTurns );
    SW_EXPECT_TRUE( state.pickTopic( catalog, herbs ) == EstateResult::Ok );
}

/** @brief [EstateStateTest] 지갑이 값을 받지 못해 팔리지 않으면 재고도 시세도 그대로다 */
SW_TEST_CASE( EstateStateTest, RefusedSaleKeepsStockAndDemand )
{
    EstateCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kEstateXML, "estate" ) );
    EstateState state;
    Wallet      wallet;
    state._listStock.push_back( EstateStock{ kHarbor, kHerb, 2 } );
    wallet.setBalance( hashed_string( "Silver" ), MathUtil::kMaxInt64 );
    SW_EXPECT_LOG( "Wallet.BalanceOverflow" );
    SW_EXPECT_TRUE( state.sell( catalog, kHarbor, kHerb, 2, wallet, nullptr ) == EstateResult::NoRoom );
    SW_EXPECT_EQUAL( 2, state.getStock( kHarbor, kHerb ) );
    SW_EXPECT_EQUAL( 20, state.computePrice( catalog, kHarbor, kHerb, nullptr ) ); // 팔 때마다 10 % 씩 내리는 시세가 그대로다
}

/** @brief [EstateStateTest] 이은 거점 · 일꾼 · 창고 · 가는 짐 · 친밀도는 디렉터 상태 바이트를 거쳐 다른 오브젝트에 그대로 옮는다 */
SW_TEST_CASE( EstateStateTest, StateRoundTrip )
{
    EstateCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kEstateXML, "estate" ) );
    GameObjectManager              manager;
    GameObject* const              pSource = manager.createGameObject( hashed_string( "Source" ) );
    GameObject* const              pTarget = manager.createGameObject( hashed_string( "Target" ) );
    EstateGameModeComponent* const pFrom   = pSource->addComponent<EstateGameModeComponent>();
    EstateGameModeComponent* const pTo     = pTarget->addComponent<EstateGameModeComponent>();
    SW_REQUIRE_TRUE( pFrom != nullptr && pTo != nullptr );
    // 열리지 않은 판은 상태를 싣지 않는다. 거점 데이터는 여는 데만 쓰고, 상태는 위 카탈로그로 채운다.
    constexpr const utf8* pDirectorXML = R"(<EstateGameModeComponent _estateDataPath="game/definitions/harvest_valley/harvest_valley.estate.xml"/>)";
    SW_REQUIRE_TRUE( XMLSerializer::deserialize( pFrom, *EstateGameModeComponent::StaticType(), pDirectorXML ).isRead() );
    SW_REQUIRE_TRUE( XMLSerializer::deserialize( pTo, *EstateGameModeComponent::StaticType(), pDirectorXML ).isRead() );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pFrom->isStarted() && pTo->isStarted() );

    EstateState& state = test::ReflectedFieldRead::edit<EstateState>( *pFrom, "_state" );
    Wallet       wallet;
    SW_REQUIRE_TRUE( wallet.add( hashed_string( "Silver" ), 100 ) );
    SW_REQUIRE_TRUE( state.connect( catalog, kHerbField ) == EstateResult::Ok );
    SW_REQUIRE_TRUE( state.hire( catalog, kWorker, kHerbField, wallet ) == EstateResult::Ok );
    state.advanceHours( catalog, 4 );
    SW_REQUIRE_TRUE( state.ship( catalog, kVillage, kHarbor, kHerb, 1 ) == EstateResult::Ok );
    state._listBond.push_back( EstateBond{ hashed_string( "pierre" ), 7 } );

    vector<uint8> bytes;
    SW_REQUIRE_TRUE( StateIO::writeBytes( *pFrom, bytes ) );
    Archive reading( bytes.data(), bytes.size() );
    SW_REQUIRE_TRUE( pTo->readState( reading ) );

    const EstateState& restored = pTo->getState();
    SW_EXPECT_TRUE( restored.isConnected( catalog, kHerbField ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), restored._listHire.size() );
    SW_EXPECT_EQUAL( 2, restored._listHire[0]._stamina );
    SW_EXPECT_EQUAL( 1, restored.getStock( kVillage, kHerb ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), restored._listShipment.size() );
    SW_EXPECT_EQUAL( 2, restored._listShipment[0]._left );
    SW_EXPECT_EQUAL( 7, restored.getAffinity( hashed_string( "pierre" ) ) );
}

SW_TEST_FILE_END()
