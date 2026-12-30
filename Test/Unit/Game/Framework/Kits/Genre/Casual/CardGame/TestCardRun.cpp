#include "pch.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Kits/Genre/Casual/CardGame/CardRun.h"

#include "Framework/TestCaseRegistration.h"

// CardRun · CardBattle — 지도는 시드로 같고, 제물 카드는 바칠 패가 맞아야 나가 바친 패가 소멸하고, 전투 체력은 판에 이어지며,
// 보상은 덱에 들어오고, 제단은 바친 카드의 효과를 다른 카드에 새겨 그 카드를 낼 때 함께 적용한다.
SW_TEST_FILE_BEGIN( TestCardRun )

using namespace sw;

namespace
{
    constexpr const utf8* kRunCatalogXML = R"(<CardBattleCatalog>
        <Card id="strike" name="Strike" cost="1"><Effect type="Damage" amount="6"/></Card>
        <Card id="guard" name="Guard" cost="1"><Effect type="Block" amount="5"/></Card>
        <Card id="beast" name="Beast" cost="0" tribute="1"><Effect type="Damage" amount="20"/></Card>
        <Deck id="pair" cards="strike,guard"/>
        <Deck id="trio" cards="strike,strike,beast"/>
        <Enemy id="dummy" name="Dummy" hp="6"><Intent type="Damage" amount="4"/></Enemy>
        <Enemy id="wall" name="Wall" hp="50"><Intent type="Damage" amount="4"/></Enemy>
        <Run id="line" deck="pair" maxHP="30" restHeal="10" floors="4" columns="1" paths="1" rewards="strike" secret="beast">
            <Node type="Battle"/>
            <Floor index="1" type="Altar"/>
            <Floor index="2" type="Rest"/>
            <Encounter type="Battle" enemy="dummy"/>
        </Run>
    </CardBattleCatalog>)";

    CardBattleRules makeRules()
    {
        CardBattleRules rules;
        rules._playerHP      = 99;
        rules._energyPerTurn = 3;
        rules._drawPerTurn   = 5;
        rules._handLimit     = 10;
        return rules;
    }
} // namespace

SW_TEST_CASE( CardRunTest, TributeNeedsAnotherCardAndExhaustsIt )
{
    CardBattleCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kRunCatalogXML, "CardRunTest" ) );
    CardBattleEnemy enemy;
    enemy._hp                            = 50;
    const vector<hashed_string> listDeck = { hashed_string( "strike" ), hashed_string( "strike" ), hashed_string( "beast" ) };
    optional<CardBattle>        battle   = CardBattle::make( catalog, makeRules(), listDeck, enemy, 3 );
    SW_REQUIRE_TRUE( battle.has_value() );

    int32 beastIndex = -1;
    for ( int32 handIndex = 0; handIndex < battle->getHand().getCount(); ++handIndex )
    {
        if ( battle->findCardDef( battle->getHand().getAt( handIndex ) )->_id == hashed_string( "beast" ) )
            beastIndex = handIndex;
    }
    SW_REQUIRE_TRUE( beastIndex >= 0 );
    const int32 otherIndex = beastIndex == 0 ? 1 : 0;

    SW_EXPECT_FALSE( battle->playCard( beastIndex ) );
    SW_EXPECT_FALSE( battle->playCard( beastIndex, vector<int32>{ beastIndex } ) );
    SW_EXPECT_TRUE( battle->playCard( beastIndex, vector<int32>{ otherIndex } ) );
    SW_EXPECT_EQUAL( 30, battle->getEnemy()._hp );
    SW_EXPECT_EQUAL( 1, battle->getHand().getCount() );
}

SW_TEST_CASE( CardRunTest, PathRewardsAltarAndRest )
{
    CardBattleCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kRunCatalogXML, "CardRunTest" ) );
    optional<CardRun> run = CardRun::make( catalog, CatalogKey<CardRunDef>{ hashed_string( "line" ) }, 5 );
    SW_REQUIRE_TRUE( run.has_value() );

    vector<int32> listChoice;
    run->collectChoices( listChoice );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listChoice.size() );
    SW_EXPECT_FALSE( run->takeReward( 0 ) );
    SW_REQUIRE_TRUE( run->chooseNode( catalog, listChoice[0] ) );
    SW_REQUIRE_TRUE( run->getStep() == CardRunPhase::Battle );

    optional<CardBattle> battle = run->makeBattle( catalog, makeRules() );
    SW_REQUIRE_TRUE( battle.has_value() );
    SW_EXPECT_EQUAL( 30, battle->getPlayerHP() );
    for ( int32 handIndex = 0; handIndex < battle->getHand().getCount() && battle->getPhase() == MatchResult::Ongoing; ++handIndex )
    {
        if ( battle->findCardDef( battle->getHand().getAt( handIndex ) )->_id == hashed_string( "strike" ) )
            (void)battle->playCard( handIndex );
    }
    SW_REQUIRE_TRUE( battle->getPhase() == MatchResult::Win );
    SW_EXPECT_TRUE( run->finishBattle( catalog, *battle ) );
    SW_REQUIRE_TRUE( run->getStep() == CardRunPhase::Reward );
    SW_EXPECT_TRUE( run->takeReward( 0 ) );
    SW_EXPECT_EQUAL( 3, run->getDeckSize() );

    // 제단 — 방패(1)를 바쳐 공격(0)에 새긴다
    run->collectChoices( listChoice );
    SW_REQUIRE_TRUE( run->chooseNode( catalog, listChoice[0] ) );
    SW_EXPECT_FALSE( run->mergeImprint( catalog, 1, 1 ) );
    SW_REQUIRE_TRUE( run->mergeImprint( catalog, 1, 0 ) );
    SW_EXPECT_EQUAL( 2, run->getDeckSize() );
    SW_REQUIRE_EQUAL( 1, run->getImprintCount() );
    SW_EXPECT_EQUAL( 0, run->getImprints()[0]._deckIndex );

    run->collectChoices( listChoice );
    SW_REQUIRE_TRUE( run->chooseNode( catalog, listChoice[0] ) );
    SW_EXPECT_TRUE( run->restHeal( catalog ) );
    SW_EXPECT_EQUAL( 30, run->getPlayerHP() );

    // 새긴 방어는 그 카드를 낼 때 함께 적용된다
    CardBattleEnemy enemy;
    enemy._hp                   = 50;
    optional<CardBattle> marked = CardBattle::make( catalog, makeRules(), run->getDeck(), enemy, 9, run->getImprints() );
    SW_REQUIRE_TRUE( marked.has_value() );
    for ( int32 handIndex = 0; handIndex < marked->getHand().getCount(); ++handIndex )
    {
        if ( marked->getHand().getAt( handIndex )._id == 0 )
        {
            SW_REQUIRE_TRUE( marked->playCard( handIndex ) );
            break;
        }
    }
    SW_EXPECT_EQUAL( 5, marked->getPlayerBlock() );
}

/** @brief [CardRunTest] 쉼터 · 제단의 종류 이름은 판 정의가 정하고, 상대가 없는 종류는 고정 층에 적어도 읽기 오류다 */
SW_TEST_CASE( CardRunTest, NodeTypesComeFromTheRunData )
{
    CardBattleCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<CardBattleCatalog>
        <Card id="strike" name="Strike" cost="1"><Effect type="Damage" amount="6"/></Card>
        <Deck id="pair" cards="strike"/>
        <Run id="camp" deck="pair" maxHP="30" floors="2" restType="Camp" altarType="Forge">
            <Node type="Camp"/>
            <Floor index="1" type="Forge"/>
        </Run>
    </CardBattleCatalog>)",
                                                   "CardRunTest" ) );
    optional<CardRun> run = CardRun::make( catalog, CatalogKey<CardRunDef>{ hashed_string( "camp" ) }, 5 );
    SW_REQUIRE_TRUE( run.has_value() );
    vector<int32> listChoice;
    run->collectChoices( listChoice );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listChoice.size() );
    SW_REQUIRE_TRUE( run->chooseNode( catalog, listChoice[0] ) );
    SW_EXPECT_TRUE( run->getStep() == CardRunPhase::Rest );
    SW_REQUIRE_TRUE( run->leaveNode() );
    run->collectChoices( listChoice );
    SW_REQUIRE_TRUE( run->chooseNode( catalog, listChoice[0] ) );
    SW_EXPECT_TRUE( run->getStep() == CardRunPhase::Altar );

    CardBattleCatalog broken;
    SW_EXPECT_LOG( "CardRun.NodeWithoutEncounter" );
    SW_EXPECT_FALSE( broken.loadFromDetachedText( R"(<CardBattleCatalog>
        <Card id="strike" name="Strike" cost="1"><Effect type="Damage" amount="6"/></Card>
        <Deck id="pair" cards="strike"/>
        <Run id="camp" deck="pair" maxHP="30" floors="2">
            <Node type="Rest"/>
            <Floor index="1" type="Boss"/>
        </Run>
    </CardBattleCatalog>)",
                                                  "CardRunTest" ) );
}

SW_TEST_CASE( CardRunTest, StateRoundTrip )
{
    CardBattleCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kRunCatalogXML, "CardRunTest" ) );
    optional<CardRun> run = CardRun::make( catalog, CatalogKey<CardRunDef>{ hashed_string( "line" ) }, 5 );
    SW_REQUIRE_TRUE( run.has_value() );
    vector<int32> listChoice;
    run->collectChoices( listChoice );
    SW_REQUIRE_TRUE( run->chooseNode( catalog, listChoice[0] ) );

    Archive written;
    run->writeState( written );
    CardRun restored;
    Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_TRUE( restored.getStep() == CardRunPhase::Battle );
    SW_EXPECT_EQUAL( 2, restored.getDeckSize() );
    SW_EXPECT_TRUE( restored.getEnemyID() == run->getEnemyID() );
}

SW_TEST_CASE( CardRunTest, RoomPuzzleOpensTheSafeAndTheCartridge )
{
    CardBattleCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kRunCatalogXML, "CardRunTest" ) );
    optional<CardRun> run = CardRun::make( catalog, CatalogKey<CardRunDef>{ hashed_string( "line" ) }, 5 );
    SW_REQUIRE_TRUE( run.has_value() );
    const CardRun::RoomSpots& spots = CardRun::getRoomSpots();
    SW_EXPECT_FALSE( run->searchRoom( catalog, spots._clock ) ); // 앉은 채로는 못 뒤진다
    SW_REQUIRE_TRUE( run->standUp( catalog ) );
    SW_EXPECT_EQUAL( 4, run->getRoomSpotCount() ); // 카트리지는 금고 안에 있다
    SW_EXPECT_FALSE( run->searchRoom( catalog, spots._drawer ) );
    SW_EXPECT_FALSE( run->searchRoom( catalog, spots._safe ) );
    SW_EXPECT_FALSE( run->searchRoom( catalog, spots._cartridge ) );
    for ( int32 turn = 0; turn < run->getPaintingHour(); ++turn )
    {
        SW_REQUIRE_TRUE( run->searchRoom( catalog, spots._clock ) );
    }
    SW_REQUIRE_TRUE( run->searchRoom( catalog, spots._drawer ) );
    SW_REQUIRE_TRUE( run->searchRoom( catalog, spots._safe ) );
    SW_REQUIRE_EQUAL( 5, run->getRoomSpotCount() );
    SW_EXPECT_TRUE( &CardRun::getRoomSpot( 4 ) == &spots._cartridge );
    SW_EXPECT_EQUAL( 3, run->getDeckSize() );
    SW_EXPECT_FALSE( run->searchRoom( catalog, spots._safe ) );
    SW_REQUIRE_TRUE( run->searchRoom( catalog, spots._cartridge ) );
    SW_EXPECT_EQUAL( 1, run->getCartridgeCount() );
    SW_EXPECT_TRUE( run->leaveNode() );
    SW_EXPECT_TRUE( run->getStep() == CardRunPhase::Map );
}

SW_TEST_FILE_END()
