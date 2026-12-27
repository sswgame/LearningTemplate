#include "pch.h"

#include "Core/Container/string.h"

#include "Game/Framework/Kits/Genre/Strategy/LaneBattle/LaneBattleMatch.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestLaneBattleCatalog )

/** @brief 챔피언 하나씩의 작은 카탈로그 글입니다. @p rules 는 루트에 더 적는 속성, @p items 와 @p places 는 그 자리에 끼우는 `<Item>` · `<Place>` 줄입니다. */
sw::string makeCatalogText( sw::string_view items, sw::string_view places, sw::string_view rules = {} )
{
    sw::string text = "<LaneBattleCatalog teamSize=\"1\" mapSize=\"60\" draft=\"p0 p1\" draftTime=\"1\" spell=\"blink\" trinket=\"totem\" ";
    text.append( rules );
    text.append( ">"
                 "<Champion id=\"a\" q=\"blink\" w=\"blink\" e=\"blink\" r=\"blink\"/><Champion id=\"b\" q=\"blink\" w=\"blink\" e=\"blink\" r=\"blink\"/>"
                      "<Ability id=\"blink\" aim=\"Point\" effect=\"Blink\" range=\"6\"/><Ability id=\"totem\" aim=\"Point\" effect=\"Ward\" range=\"8\"/>"
                      "<Unit id=\"minion\" health=\"100\"/><Unit id=\"turret\"/><Unit id=\"nexus\"/><Unit id=\"ward\"/><Unit id=\"boar\" health=\"777\"/>"
                      "<Place id=\"s0\" kind=\"Spawn\" team=\"0\" x=\"30\" y=\"4\"/><Place id=\"s1\" kind=\"Spawn\" team=\"1\" x=\"30\" y=\"56\"/>" );
    text.append( items );
    text.append( places );
    text.append( "</LaneBattleCatalog>" );
    return text;
}

/** @brief [LaneBattleCatalogTest] 캠프의 모르는 유닛 이름 · 빠진 유닛 이름과 아이템의 모르는 재료는 카탈로그 읽기 실패다(미니언 수치로 서지 않는다) */
SW_TEST_CASE( LaneBattleCatalogTest, RefusesUnknownCampUnitAndItemPart )
{
    sw::LaneBattleCatalog unknownUnit;
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );
    SW_EXPECT_FALSE( unknownUnit.loadFromDetachedText( makeCatalogText( {}, "<Place id=\"c\" kind=\"Camp\" unit=\"bore\" x=\"20\" y=\"30\"/>" ) ) );

    sw::LaneBattleCatalog missingUnit;
    SW_EXPECT_LOG( "LaneBattleCatalog.CampWithoutUnit" );
    SW_EXPECT_FALSE( missingUnit.loadFromDetachedText( makeCatalogText( {}, "<Place id=\"c\" kind=\"Camp\" x=\"20\" y=\"30\"/>" ) ) );

    sw::LaneBattleCatalog unknownPart;
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );
    SW_EXPECT_FALSE( unknownPart.loadFromDetachedText( makeCatalogText( "<Item id=\"cleaver\" cost=\"1000\" from=\"blad\"/>", {} ) ) );
}

/** @brief [LaneBattleCatalogTest] 캠프의 몬스터는 `unit` 이 가리킨 유닛의 수치로 선다 */
SW_TEST_CASE( LaneBattleCatalogTest, CampSpawnsItsUnit )
{
    sw::LaneBattleCatalog catalog;
    SW_EXPECT_TRUE( catalog.loadFromDetachedText( makeCatalogText( "<Item id=\"blade\" cost=\"300\"/><Item id=\"cleaver\" cost=\"1000\" from=\"blade\"/>",
                                                                   "<Place id=\"c\" kind=\"Camp\" unit=\"boar\" x=\"20\" y=\"30\"/>" ) ) );
    sw::LaneBattleMatch match;
    SW_EXPECT_TRUE( match.initialize( catalog, 3 ) );
    for ( int32 step = 0; step < 200 && match.getPhase() == sw::LanePhase::Draft; ++step )
    {
        match.step();
    }
    match.step(); // 캠프 타이머는 0 에서 시작해 전투 첫 걸음에 선다
    int32 monsterCount = 0;
    for ( const sw::LaneUnit& unit : match.getUnits() )
    {
        if ( unit._kind != sw::LaneUnitKind::Monster )
            continue;
        ++monsterCount;
        SW_EXPECT_NEAR( 777.0f, unit._maxHealth, 0.001f );
    }
    SW_EXPECT_EQUAL( 1, monsterCount );
}

/** @brief [LaneBattleCatalogTest] 되팔기 비율은 규칙 데이터다(`sellPercent`) — 적은 값으로 돌려준다 */
SW_TEST_CASE( LaneBattleCatalogTest, SellRefundFollowsTheRules )
{
    sw::LaneBattleCatalog catalog;
    SW_EXPECT_TRUE( catalog.loadFromDetachedText( makeCatalogText( "<Item id=\"blade\" cost=\"300\"/>", {}, "startGold=\"500\" goldPerSecond=\"0\" sellPercent=\"50\"" ) ) );
    sw::LaneBattleMatch match;
    SW_EXPECT_TRUE( match.initialize( catalog, 3 ) );
    for ( int32 step = 0; step < 200 && match.getPhase() == sw::LanePhase::Draft; ++step )
    {
        match.step();
    }
    sw::LaneCommand trade;
    trade._kind = sw::LaneCommandKind::Buy;
    trade._id   = "blade";
    SW_EXPECT_TRUE( match.submit( trade ) );
    SW_EXPECT_NEAR( 200.0f, match.getChampions()[0]._gold, 0.001f );
    trade._kind = sw::LaneCommandKind::Sell;
    SW_EXPECT_TRUE( match.submit( trade ) );
    SW_EXPECT_NEAR( 350.0f, match.getChampions()[0]._gold, 0.001f );
}

SW_TEST_FILE_END()
