#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionPlatformerCatalog.h"
#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionRogueRun.h"
#include "Game/Framework/Runtime/Gameplay/Progression/RunAccountProgress.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"

SW_TEST_FILE_BEGIN( TestActionRogueRun )

namespace
{
    constexpr const utf8* kRogueXML = R"(<ActionPlatformer>
  <Motor halfExtents="0.35,0.45" runSpeed="7" groundAcceleration="70" airAcceleration="40" jumpHeight="3.2" timeToApex="0.38" fallGravityScale="1.6" jumpCutRatio="0.45" maxFallSpeed="18" coyoteTime="0.1" jumpBufferTime="0.12" wallSlideSpeed="2.5" wallJumpSpeedX="7.5" wallJumpSpeedY="12" wallJumpLockTime="0.15" dashSpeed="18" dashDuration="0.15" dashCooldown="0.3" climbSpeed="4" dropThroughTime="0.25" dashEndSpeedScale="0.4" climbJumpScale="0.8" climbSideScale="0.5" moveDeadzone="0.1" extraJumpCount="0" airDashCount="1" wallJump="true"/>
  <Grading><Grade id="S" min="90"/></Grading>
  <Spell id="bolt" name="Bolt" kind="Bolt" damage="2" mana="2" range="10"/>
  <Spell id="nova" name="Nova" kind="Nova" damage="1" mana="3" range="5"/>
  <Room id="hall" kind="Battle" startX="1.5" startY="1.6"><Row tiles="####"/><Enemy pattern="dummy" x="2" y="1.5"/></Room>
  <Room id="throne" kind="Boss" startX="1.5" startY="1.6"><Row tiles="####"/><Enemy pattern="dummy" x="2" y="1.5"/></Room>
  <Rogue id="descent" combos="slash,spear" spells="bolt,nova" health="10" mana="6" manaPerKill="1" gold="10">
    <Chapter floors="2" columns="1" paths="1"><Node kind="Battle"/><Floor index="-1" kind="Boss"/></Chapter>
  </Rogue>
</ActionPlatformer>)";

    constexpr const utf8* kUpgradeXML = R"(<RunUpgradeCatalog>
  <Upgrade id="glass" name="Glass" kind="Boon" curseRooms="1"><Stats melee="1"/><Curse taken="1"/></Upgrade>
  <Upgrade id="vitality" name="Vitality" kind="Permanent" price="10"><Stats health="2"/></Upgrade>
  <Upgrade id="insight" name="Insight" kind="Permanent" price="10"><Stats mana="2"/></Upgrade>
</RunUpgradeCatalog>)";
} // namespace

/** @brief [ActionRogueRunTest] 시작 → 길 → 방 → 축복 → 길 → 보스 방을 지나면 이긴다. 방마다 금화를 받고 저주는 다음 방을 지나면 풀린다 */
SW_TEST_CASE( ActionRogueRunTest, RunGoesThroughRoomsAndTurnsTheCurseIntoABoon )
{
    sw::ActionPlatformerCatalog catalog;
    sw::RunUpgradeCatalog       upgrades;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kRogueXML, "ActionRogueRunTest" ) );
    SW_REQUIRE_TRUE( upgrades.loadFromDetachedText( kUpgradeXML, "ActionRogueRunTest" ) );
    const sw::ActionRogueDef& def = *catalog.findRogue( sw::hashed_string( "descent" ) );

    sw::ActionRogueRun run;
    run.initialize( def, upgrades, 1 );
    SW_EXPECT_TRUE( run.getPhase() == sw::ActionRoguePhase::Prepare );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, sw::ActionRogueRun::kStartSlot ) );
    SW_EXPECT_TRUE( run.getPhase() == sw::ActionRoguePhase::Path );
    SW_EXPECT_FALSE( run.getComboID().empty() );
    SW_EXPECT_FALSE( run.getSpellID().empty() );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, 0 ) );
    SW_EXPECT_EQUAL( sw::hashed_string( "Battle" ), run.getRoomKind() );

    run.clearRoom( def, upgrades );
    SW_EXPECT_EQUAL( 10, run.getGold() );
    SW_EXPECT_TRUE( run.getPhase() == sw::ActionRoguePhase::Boon );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, 0 ) );
    SW_EXPECT_EQUAL( 1, run.getBuild().getCurseRooms( sw::hashed_string( "glass" ) ) );
    SW_EXPECT_EQUAL( 0, run.getBonus( upgrades, sw::hashed_string( "melee" ) ) );
    run.hurt( upgrades, 1 ); // 저주: 받는 피해 +1
    SW_EXPECT_EQUAL( 8, run.getHealth() );

    SW_REQUIRE_TRUE( run.choose( def, upgrades, 0 ) );
    SW_EXPECT_EQUAL( sw::hashed_string( "Boss" ), run.getRoomKind() );
    run.clearRoom( def, upgrades );
    SW_EXPECT_TRUE( run.getPhase() == sw::ActionRoguePhase::Won );
    SW_EXPECT_EQUAL( 20, run.getGold() );
    SW_EXPECT_EQUAL( 1, run.getBonus( upgrades, sw::hashed_string( "melee" ) ) );
}

/** @brief [ActionRogueRunTest] 쓰러지면 축복은 버리고 금화와 영구 강화는 남는다. 영구 강화는 값을 내고 사며 다음 판에 걸린다. 상태 바이트로 왕복한다 */
SW_TEST_CASE( ActionRogueRunTest, DeathKeepsGoldAndPermanentUpgrades )
{
    sw::ActionPlatformerCatalog catalog;
    sw::RunUpgradeCatalog       upgrades;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kRogueXML, "ActionRogueRunTest" ) );
    SW_REQUIRE_TRUE( upgrades.loadFromDetachedText( kUpgradeXML, "ActionRogueRunTest" ) );
    const sw::ActionRogueDef& def = *catalog.findRogue( sw::hashed_string( "descent" ) );

    sw::ActionRogueRun run;
    run.initialize( def, upgrades, 1 );
    SW_EXPECT_FALSE( run.choose( def, upgrades, 1 ) ); // 금화가 없다
    SW_REQUIRE_TRUE( run.choose( def, upgrades, 0 ) );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, 0 ) );
    run.clearRoom( def, upgrades );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, 0 ) );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, 0 ) );
    run.fail( def, upgrades );
    SW_EXPECT_TRUE( run.getPhase() == sw::ActionRoguePhase::Prepare );
    SW_EXPECT_EQUAL( 10, run.getGold() );
    SW_EXPECT_TRUE( run.getBuild()._listRank.empty() );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, 1 ) );
    SW_EXPECT_EQUAL( 0, run.getGold() );

    sw::ActionRogueRun restored;
    SW_REQUIRE_TRUE( sw::StateBytesTestUtil::roundTrips( run, restored ) );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( restored.getPermanent()._listRank.size() ) );
    SW_REQUIRE_TRUE( restored.choose( def, upgrades, 0 ) );
    SW_EXPECT_EQUAL( 12, restored.getHealth() );
    SW_EXPECT_EQUAL( 2, restored.getRunCount() );
}

/** @brief [ActionRogueRunTest] 구하기 전에는 시설의 강화를 팔지 않는다. 그 종류의 방을 지나면 구하고, 죽거나 진행 파일을 다시 얹어도 시설이 열려 있다 */
SW_TEST_CASE( ActionRogueRunTest, RescuedNPCOpensItsFacility )
{
    sw::ActionPlatformerCatalog catalog;
    sw::RunUpgradeCatalog       upgrades;
    sw::string                  text = kRogueXML;
    text.insert( text.find( "</Rogue>" ), R"(<Facility npc="smith" room="Battle" upgrades="vitality"/><Facility npc="seer" room="Boss" upgrades="insight"/>)" );
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( text, "ActionRogueRunTest" ) );
    SW_REQUIRE_TRUE( upgrades.loadFromDetachedText( kUpgradeXML, "ActionRogueRunTest" ) );
    const sw::ActionRogueDef& def = *catalog.findRogue( sw::hashed_string( "descent" ) );
    SW_REQUIRE_TRUE( def.validateFacilityUpgrades( upgrades ) );

    sw::ActionRogueRun     run;
    sw::vector<sw::string> listChoice;
    run.initialize( def, upgrades, 1 );
    run.describeChoices( upgrades, listChoice );
    SW_EXPECT_EQUAL( static_cast<size_t>( 1 ), listChoice.size() ); // 시작뿐이다

    SW_REQUIRE_TRUE( run.choose( def, upgrades, 0 ) );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, 0 ) );
    run.clearRoom( def, upgrades );
    SW_REQUIRE_TRUE( run.getRescued().size() == 1 );
    SW_EXPECT_EQUAL( sw::hashed_string( "smith" ), run.getRescued()[0] );

    // 하나만 구하고 쓰러지면 그 NPC 의 시설만 열린다
    sw::ActionRogueRun fallen = run;
    fallen.fail( def, upgrades );
    fallen.describeChoices( upgrades, listChoice );
    SW_REQUIRE_TRUE( listChoice.size() == 2 );
    SW_EXPECT_TRUE( listChoice[1].find( "Vitality" ) != sw::string::npos );

    SW_REQUIRE_TRUE( run.choose( def, upgrades, 0 ) );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, 0 ) );
    run.clearRoom( def, upgrades ); // 마지막 방에서 이긴 판도 구한 NPC 를 센다
    SW_EXPECT_TRUE( run.getPhase() == sw::ActionRoguePhase::Won );
    SW_EXPECT_EQUAL( static_cast<size_t>( 2 ), run.getRescued().size() );

    // 진행 파일로 다시 연 판은 시설이 열린 채 준비 단계에 선다
    sw::RunAccountProgress saved = run.captureProgress();
    sw::RunAccountProgress read;
    SW_REQUIRE_TRUE( sw::StateBytesTestUtil::roundTrips( saved, read ) );
    sw::ActionRogueRun reopened;
    reopened.initialize( def, upgrades, 1 );
    SW_REQUIRE_TRUE( reopened.applyProgress( def, upgrades, read ) );
    reopened.describeChoices( upgrades, listChoice );
    SW_EXPECT_EQUAL( static_cast<size_t>( 3 ), listChoice.size() );
    SW_REQUIRE_TRUE( reopened.choose( def, upgrades, 1 ) );
    SW_EXPECT_EQUAL( 10, reopened.getGold() );
    SW_REQUIRE_TRUE( reopened.choose( def, upgrades, 0 ) );
    reopened.fail( def, upgrades );
    reopened.describeChoices( upgrades, listChoice );
    SW_EXPECT_EQUAL( static_cast<size_t>( 3 ), listChoice.size() );

    // 시설이 없는 NPC 를 적은 진행은 얹지 않는다. 겹친 NPC 는 바이트에서 거절한다
    saved._listRescued.push_back( sw::hashed_string( "ghost" ) );
    SW_EXPECT_FALSE( reopened.applyProgress( def, upgrades, saved ) );
    SW_EXPECT_EQUAL( 10, reopened.getGold() );
    saved._listRescued.back() = saved._listRescued.front();
    sw::Archive written;
    saved.writeState( written );
    sw::Archive reading( written.getData(), written.getSize() );
    SW_EXPECT_FALSE( read.readState( reading ) );
}

/** @brief [ActionRogueRunTest] 갈림길에 나올 수 없는 방 · 겹친 NPC · 두 시설이 파는 같은 강화는 읽기 오류이고, 영구 강화가 아닌 것을 파는 시설은 판을 열 때 거절한다 */
SW_TEST_CASE( ActionRogueRunTest, BrokenFacilityIsRejected )
{
    SW_EXPECT_LOG( "ActionPlatformerCatalog.FacilityUnreachable" );
    SW_EXPECT_LOG( "ActionPlatformerCatalog.FacilityDuplicate" );
    SW_EXPECT_LOG( "ActionPlatformerCatalog.FacilityUpgradeDuplicate" );
    SW_EXPECT_LOG( "ActionPlatformer.FacilityUnknownUpgrade" );
    // 뒤의 셋은 갈림길에 적혔지만 무게가 0 이거나, 층이 지도 밖이거나, 나올 층이 보스로 고정된 방이다
    struct BrokenFacilityCase
    {
        const utf8* _pNode;
        const utf8* _pFacility;
    };
    for ( const BrokenFacilityCase& broken : { BrokenFacilityCase{ "", R"(<Facility npc="smith" room="Battle" upgrades="vitality"/><Facility npc="smith" room="Boss" upgrades="insight"/>)" },
                                               BrokenFacilityCase{ "", R"(<Facility npc="smith" room="Battle" upgrades="vitality"/><Facility npc="seer" room="Boss" upgrades="vitality"/>)" },
                                               BrokenFacilityCase{ "", R"(<Facility npc="smith" room="Shop" upgrades="vitality"/>)" },
                                               BrokenFacilityCase{ R"(<Node kind="Shop" weight="0"/>)", R"(<Facility npc="smith" room="Shop" upgrades="vitality"/>)" },
                                               BrokenFacilityCase{ R"(<Node kind="Shop" minFloor="5"/>)", R"(<Facility npc="smith" room="Shop" upgrades="vitality"/>)" },
                                               BrokenFacilityCase{ R"(<Node kind="Shop" minFloor="1"/>)", R"(<Facility npc="smith" room="Shop" upgrades="vitality"/>)" } } )
    {
        sw::ActionPlatformerCatalog catalog;
        sw::string                  text = kRogueXML;
        text.insert( text.find( "</Rogue>" ), broken._pFacility );
        text.insert( text.find( "</Chapter>" ), broken._pNode );
        SW_EXPECT_FALSE( catalog.loadFromDetachedText( text, "ActionRogueRunTest" ) );
    }

    sw::ActionPlatformerCatalog catalog;
    sw::RunUpgradeCatalog       upgrades;
    sw::string                  text = kRogueXML;
    text.insert( text.find( "</Rogue>" ), R"(<Facility npc="smith" room="Battle" upgrades="glass"/>)" );
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( text, "ActionRogueRunTest" ) );
    SW_REQUIRE_TRUE( upgrades.loadFromDetachedText( kUpgradeXML, "ActionRogueRunTest" ) );
    SW_EXPECT_FALSE( catalog.findRogue( sw::hashed_string( "descent" ) )->validateFacilityUpgrades( upgrades ) );
}

/** @brief [ActionRogueRunTest] 챕터의 보스를 지나면 다음 챕터의 첫 갈림길에 서고, 마지막 챕터의 마지막 방에서 이긴다. 뽑을 축복이 없으면 고르기 없이 이어진다. 챕터 번호는 상태 바이트로 왕복하고 새 판은 첫 챕터다 */
SW_TEST_CASE( ActionRogueRunTest, BossRoomLeadsToTheNextChapter )
{
    sw::ActionPlatformerCatalog catalog;
    sw::RunUpgradeCatalog       upgrades;
    sw::string                  text = kRogueXML;
    text.insert( text.find( "</Rogue>" ), R"(<Chapter floors="2"><Node kind="Boss"/><Floor index="-1" kind="Battle"/></Chapter>)" );
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( text, "ActionRogueRunTest" ) );
    SW_REQUIRE_TRUE( upgrades.loadFromDetachedText( kUpgradeXML, "ActionRogueRunTest" ) );
    const sw::ActionRogueDef& def = *catalog.findRogue( sw::hashed_string( "descent" ) );

    sw::ActionRogueRun run;
    run.initialize( def, upgrades, 1 );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, sw::ActionRogueRun::kStartSlot ) );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, 0 ) );
    run.clearRoom( def, upgrades );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, 0 ) ); // 하나뿐인 축복
    SW_REQUIRE_TRUE( run.choose( def, upgrades, 0 ) );
    SW_EXPECT_EQUAL( sw::hashed_string( "Boss" ), run.getRoomKind() );
    SW_EXPECT_EQUAL( 0, run.getChapterIndex() );

    // 축복이 바닥나 보스를 지나면 바로 다음 챕터의 갈림길이다
    run.clearRoom( def, upgrades );
    SW_EXPECT_TRUE( run.getPhase() == sw::ActionRoguePhase::Path );
    SW_EXPECT_EQUAL( 1, run.getChapterIndex() );
    SW_EXPECT_FALSE( run.isInDungeon() );
    SW_EXPECT_EQUAL( 1, run.getBuild().getRank( sw::hashed_string( "glass" ) ) );

    sw::ActionRogueRun restored;
    SW_REQUIRE_TRUE( sw::StateBytesTestUtil::roundTrips( run, restored ) );
    SW_EXPECT_EQUAL( 1, restored.getChapterIndex() );

    SW_REQUIRE_TRUE( restored.choose( def, upgrades, 0 ) );
    SW_EXPECT_EQUAL( sw::hashed_string( "Boss" ), restored.getRoomKind() );
    restored.clearRoom( def, upgrades );
    SW_REQUIRE_TRUE( restored.choose( def, upgrades, 0 ) );
    restored.clearRoom( def, upgrades );
    SW_EXPECT_TRUE( restored.getPhase() == sw::ActionRoguePhase::Won );

    // 둘째 챕터에서 쓰러진 판의 다음 판은 첫 챕터부터다
    run.fail( def, upgrades );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, sw::ActionRogueRun::kStartSlot ) );
    SW_EXPECT_EQUAL( 0, run.getChapterIndex() );
}

/** @brief [ActionRogueRunTest] 챕터가 없거나, 지도를 그을 수 없는 챕터거나, 진행 파일 이름이 될 수 없는 id 면 읽기 오류다. 진행 파일은 판마다 다르다 */
SW_TEST_CASE( ActionRogueRunTest, BrokenChapterAndProgressNameAreRejected )
{
    SW_EXPECT_LOG( "ActionPlatformerCatalog.RogueNoChapter" );
    SW_EXPECT_LOG( "ActionPlatformerCatalog.RogueChapterMap" );
    SW_EXPECT_LOG( "ActionPlatformerCatalog.RogueFloorOutside" );
    SW_EXPECT_LOG( "ActionPlatformerCatalog.RogueIDNotFileName" );
    SW_EXPECT_LOG( "RunMap.FloorWithoutKind" );
    const sw::string text = kRogueXML;
    for ( const utf8* pRogue : { R"(<Rogue id="a" combos="slash" spells="bolt" health="1" mana="0"/>)",
                                 R"(<Rogue id="a" combos="slash" spells="bolt" health="1" mana="0"><Chapter floors="3"><Node kind="Battle" minFloor="1"/></Chapter></Rogue>)",
                                 R"(<Rogue id="a" combos="slash" spells="bolt" health="1" mana="0"><Chapter><Node kind="Battle"/><Floor index="2" kind="Boss"/></Chapter></Rogue>)",
                                 R"(<Rogue id="Abyss" combos="slash" spells="bolt" health="1" mana="0"><Chapter><Node kind="Battle"/></Chapter></Rogue>)" } )
    {
        sw::ActionPlatformerCatalog catalog;
        sw::string                  broken = text;
        broken.insert( broken.find( "</ActionPlatformer>" ), pRogue );
        SW_EXPECT_FALSE( catalog.loadFromDetachedText( broken, "ActionRogueRunTest" ) );
    }

    sw::ActionPlatformerCatalog catalog;
    sw::string                  twoRogues = text;
    twoRogues.insert( twoRogues.find( "</ActionPlatformer>" ), R"(<Rogue id="ascent" combos="slash" spells="bolt" health="1" mana="0"><Chapter><Node kind="Battle"/></Chapter></Rogue>)" );
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( twoRogues, "ActionRogueRunTest" ) );
    SW_EXPECT_TRUE( catalog.findRogue( sw::hashed_string( "descent" ) )->makeProgressFileName() == "rogue.descent.progress" );
    SW_EXPECT_TRUE( catalog.findRogue( sw::hashed_string( "ascent" ) )->makeProgressFileName() == "rogue.ascent.progress" );
}

/** @brief [ActionRogueRunTest] 판마다 콤보 · 주문 조합이 달라지고, 마나는 모자라면 내지 않으며 쓰러뜨리면 되찾는다 */
SW_TEST_CASE( ActionRogueRunTest, LoadoutVariesAndManaIsSpent )
{
    sw::ActionPlatformerCatalog catalog;
    sw::RunUpgradeCatalog       upgrades;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kRogueXML, "ActionRogueRunTest" ) );
    SW_REQUIRE_TRUE( upgrades.loadFromDetachedText( kUpgradeXML, "ActionRogueRunTest" ) );
    const sw::ActionRogueDef& def = *catalog.findRogue( sw::hashed_string( "descent" ) );

    sw::ActionRogueRun run;
    run.initialize( def, upgrades, 1 );
    int32 slashCount = 0;
    for ( int32 index = 0; index < 16; ++index )
    {
        SW_REQUIRE_TRUE( run.choose( def, upgrades, 0 ) );
        slashCount += run.getComboID() == sw::hashed_string( "slash" ) ? 1 : 0;
        run.fail( def, upgrades );
    }
    SW_EXPECT_TRUE( 0 < slashCount && slashCount < 16 );

    SW_EXPECT_TRUE( run.spendMana( 6 ) );
    SW_EXPECT_FALSE( run.spendMana( 1 ) );
    run.gainMana( def, upgrades );
    SW_EXPECT_EQUAL( 1, run.getMana() );
}

/** @brief [ActionRogueRunTest] Bolt 는 바라보는 쪽 같은 높이의 가장 가까운 하나, Nova 는 범위 안 모두를 맞힌다 */
SW_TEST_CASE( ActionRogueRunTest, SpellsPickTheirTargets )
{
    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kRogueXML, "ActionRogueRunTest" ) );
    const sw::vector<sw::float2> listPosition{ sw::float2{ -1.0f, 0.0f }, sw::float2{ 6.0f, 0.0f }, sw::float2{ 3.0f, 0.0f }, sw::float2{ 2.0f, 4.0f } };
    sw::vector<int32>            listTarget;

    sw::ActionRogueRun::findSpellTargets( *catalog.findSpell( sw::hashed_string( "bolt" ) ), sw::float2{ 0.0f, 0.0f }, 1, 1.0f, listPosition, listTarget );
    SW_REQUIRE_TRUE( listTarget.size() == 1 );
    SW_EXPECT_EQUAL( 2, listTarget[0] );

    sw::ActionRogueRun::findSpellTargets( *catalog.findSpell( sw::hashed_string( "nova" ) ), sw::float2{ 0.0f, 0.0f }, 1, 1.0f, listPosition, listTarget );
    SW_EXPECT_EQUAL( 3, static_cast<int32>( listTarget.size() ) );
}

/** @brief [ActionRogueRunTest] 컷신은 적은 시간만큼 그림을 차례로 보이고 끝나면 번호가 없다. 잉크에 없는 글자는 빈 점이다 */
SW_TEST_CASE( ActionRogueRunTest, CutscenePanelsAdvanceWithTime )
{
    sw::ActionPlatformerCatalog catalog;
    sw::string                  text = kRogueXML;
    const size_t                end  = text.find( "</ActionPlatformer>" );
    text.insert( end, R"(<Cutscene id="intro"><Ink key="r" color="1,0,0,1"/><Panel text="a" time="1"><Row tiles="r."/></Panel><Panel text="b" time="2"/></Cutscene>)" );
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( text, "ActionRogueRunTest" ) );
    const sw::ActionCutsceneDef* pCutscene = catalog.findCutscene( sw::hashed_string( "intro" ) );
    SW_REQUIRE_TRUE( pCutscene != nullptr );

    SW_EXPECT_EQUAL( 0, pCutscene->findPanelIndex( 0.5f ).value() );
    SW_EXPECT_EQUAL( 1, pCutscene->findPanelIndex( 2.5f ).value() );
    SW_EXPECT_FALSE( pCutscene->findPanelIndex( 3.0f ).has_value() );
    SW_EXPECT_TRUE( pCutscene->findPaletteColor( 'r' ) != nullptr );
    SW_EXPECT_TRUE( pCutscene->findPaletteColor( '.' ) == nullptr );
}

SW_TEST_FILE_END()
