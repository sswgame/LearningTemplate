#include "pch.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionPlatformerCatalog.h"
#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionPlatformerCombatSimulation.h"
#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionRogueRun.h"
#include "Game/Framework/Runtime/Gameplay/Progression/RunAccountProgress.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Progression/RunBuildTestAccess.h"

SW_TEST_FILE_BEGIN( TestActionRogueRun )

namespace
{
    constexpr const utf8* kRogueXML = R"(<ActionPlatformer>
  <Motor halfExtents="0.35,0.45" runSpeed="7" groundAcceleration="70" airAcceleration="40" jumpHeight="3.2" timeToApex="0.38" fallGravityScale="1.6" jumpCutRatio="0.45" maxFallSpeed="18" coyoteTime="0.1" jumpBufferTime="0.12" wallSlideSpeed="2.5" wallJumpSpeedX="7.5" wallJumpSpeedY="12" wallJumpLockTime="0.15" dashSpeed="18" dashDuration="0.15" dashCooldown="0.3" climbSpeed="4" dropThroughTime="0.25" dashEndSpeedScale="0.4" climbJumpScale="0.8" climbSideScale="0.5" moveDeadzone="0.1" extraJumpCount="0" airDashCount="1" wallJump="true"/>
  <Grading><Grade id="S" min="90"/></Grading>
  <Pattern id="dummy" start="idle"><State id="idle"/></Pattern>
  <Spell id="bolt" name="Bolt" type="Bolt" damage="2" mana="2" range="10"/>
  <Spell id="nova" name="Nova" type="Nova" damage="1" mana="3" range="5"/>
  <Room id="hall" type="Battle" startX="1.5" startY="1.6"><Row tiles="####"/><Enemy pattern="dummy" x="2" y="1.5"/></Room>
  <Room id="throne" type="Boss" startX="1.5" startY="1.6"><Row tiles="####"/><Enemy pattern="dummy" x="2" y="1.5"/></Room>
  <Rogue id="descent" combos="slash,spear" spells="bolt,nova" health="10" mana="6" manaPerKill="1" gold="10">
    <Chapter floors="2" columns="1" paths="1"><Node type="Battle"/><Floor index="-1" type="Boss"/></Chapter>
  </Rogue>
</ActionPlatformer>)";

    constexpr const utf8* kUpgradeXML = R"(<RunUpgradeCatalog>
  <Upgrade id="glass" name="Glass" type="Boon" curseRooms="1"><Stats melee="1"/><Curse taken="1"/></Upgrade>
  <Upgrade id="vitality" name="Vitality" type="Permanent" price="10"><Stats health="2"/></Upgrade>
  <Upgrade id="insight" name="Insight" type="Permanent" price="10"><Stats mana="2"/></Upgrade>
</RunUpgradeCatalog>)";

    // 가면 판: 싸움 방 → 가면 방 둘 → 보스. `kRogueXML` 의 `</ActionPlatformer>` 앞에 끼운다. 가면마다 콤보가 다르다(`kMaskMoveXML`).
    constexpr const utf8* kMaskRogueXML = R"(<Room id="vestry" type="Vestry" startX="1.5" startY="1.6"><Row tiles="####"/><Enemy pattern="dummy" x="2" y="1.5"/></Room>
  <Rogue id="masks" startMask="plain" maskRooms="Vestry" health="10" mana="6" gold="10">
    <Chapter floors="4" columns="1" paths="1"><Node type="Battle"/><Floor index="1" type="Vestry"/><Floor index="2" type="Vestry"/><Floor index="-1" type="Boss"/></Chapter>
    <Mask id="plain" name="Plain" combo="slash" spell="bolt" swapSpell="nova"/>
    <Mask id="heavy" name="Heavy" combo="spear" spell="nova" swapSpell="bolt"><Stats health="4" melee="1"/></Mask>
    <Mask id="quick" name="Quick" combo="knife" spell="bolt" swapSpell="bolt"><Stats mana="2"/></Mask>
  </Rogue>)";

    // 전환 쿨다운은 그 콤보로 바꾼 뒤의 프레임 수다.
    constexpr const utf8* kMaskMoveXML = R"(<MoveCatalog>
  <Move id="cut" startup="1" active="1" recovery="1"/>
  <Combo id="slash" moves="cut" switchCooldown="5"/>
  <Combo id="spear" moves="cut" switchCooldown="5"/>
  <Combo id="knife" moves="cut"/>
</MoveCatalog>)";

    /** @brief `kRogueXML` 에 가면 판 @p pMaskRogue 를 끼운 글입니다. */
    sw::string makeMaskCatalogText( const utf8* pMaskRogue )
    {
        sw::string text = kRogueXML;
        text.insert( text.find( "</ActionPlatformer>" ), pMaskRogue );
        return text;
    }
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
    SW_EXPECT_EQUAL( sw::hashed_string( "Battle" ), run.getRoomType() );

    run.clearRoom( def, upgrades );
    SW_EXPECT_EQUAL( 10, run.getGold() );
    SW_EXPECT_TRUE( run.getPhase() == sw::ActionRoguePhase::Boon );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, 0 ) );
    SW_EXPECT_EQUAL( 1, sw::RunBuildTestAccess::getCurseRooms( run.getBuild(), sw::hashed_string( "glass" ) ) );
    SW_EXPECT_EQUAL( 0, run.getBonus( def, upgrades, sw::hashed_string( "melee" ) ) );
    run.hurt( def, upgrades, 1 ); // 저주: 받는 피해 +1
    SW_EXPECT_EQUAL( 8, run.getHealth() );

    SW_REQUIRE_TRUE( run.choose( def, upgrades, 0 ) );
    SW_EXPECT_EQUAL( sw::hashed_string( "Boss" ), run.getRoomType() );
    run.clearRoom( def, upgrades );
    SW_EXPECT_TRUE( run.getPhase() == sw::ActionRoguePhase::Won );
    SW_EXPECT_EQUAL( 20, run.getGold() );
    SW_EXPECT_EQUAL( 1, run.getBonus( def, upgrades, sw::hashed_string( "melee" ) ) );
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
    run.describeChoices( def, upgrades, listChoice );
    SW_EXPECT_EQUAL( static_cast<size_t>( 1 ), listChoice.size() ); // 시작뿐이다

    SW_REQUIRE_TRUE( run.choose( def, upgrades, 0 ) );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, 0 ) );
    run.clearRoom( def, upgrades );
    SW_REQUIRE_TRUE( run.getRescued().size() == 1 );
    SW_EXPECT_EQUAL( sw::hashed_string( "smith" ), run.getRescued()[0] );

    // 하나만 구하고 쓰러지면 그 NPC 의 시설만 열린다
    sw::ActionRogueRun fallen = run;
    fallen.fail( def, upgrades );
    fallen.describeChoices( def, upgrades, listChoice );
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
    reopened.describeChoices( def, upgrades, listChoice );
    SW_EXPECT_EQUAL( static_cast<size_t>( 3 ), listChoice.size() );
    SW_REQUIRE_TRUE( reopened.choose( def, upgrades, 1 ) );
    SW_EXPECT_EQUAL( 10, reopened.getGold() );
    SW_REQUIRE_TRUE( reopened.choose( def, upgrades, 0 ) );
    reopened.fail( def, upgrades );
    reopened.describeChoices( def, upgrades, listChoice );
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
                                               BrokenFacilityCase{ R"(<Node type="Shop" weight="0"/>)", R"(<Facility npc="smith" room="Shop" upgrades="vitality"/>)" },
                                               BrokenFacilityCase{ R"(<Node type="Shop" minFloor="5"/>)", R"(<Facility npc="smith" room="Shop" upgrades="vitality"/>)" },
                                               BrokenFacilityCase{ R"(<Node type="Shop" minFloor="1"/>)", R"(<Facility npc="smith" room="Shop" upgrades="vitality"/>)" } } )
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
    text.insert( text.find( "</Rogue>" ), R"(<Chapter floors="2"><Node type="Boss"/><Floor index="-1" type="Battle"/></Chapter>)" );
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
    SW_EXPECT_EQUAL( sw::hashed_string( "Boss" ), run.getRoomType() );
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
    SW_EXPECT_EQUAL( sw::hashed_string( "Boss" ), restored.getRoomType() );
    restored.clearRoom( def, upgrades );
    SW_REQUIRE_TRUE( restored.choose( def, upgrades, 0 ) );
    restored.clearRoom( def, upgrades );
    SW_EXPECT_TRUE( restored.getPhase() == sw::ActionRoguePhase::Won );

    // 둘째 챕터에서 쓰러진 판의 다음 판은 첫 챕터부터다
    run.fail( def, upgrades );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, sw::ActionRogueRun::kStartSlot ) );
    SW_EXPECT_EQUAL( 0, run.getChapterIndex() );
}

/** @brief [ActionRogueRunTest] 챕터가 없거나 지도를 그을 수 없는 챕터면 읽기 오류다 */
SW_TEST_CASE( ActionRogueRunTest, BrokenChapterIsRejected )
{
    SW_EXPECT_LOG( "ActionPlatformerCatalog.RogueNoChapter" );
    SW_EXPECT_LOG( "ActionPlatformerCatalog.RogueChapterMap" );
    SW_EXPECT_LOG( "ActionPlatformerCatalog.RogueFloorOutside" );
    SW_EXPECT_LOG( "RunMap.FloorWithoutType" );
    const sw::string text = kRogueXML;
    for ( const utf8* pRogue : { R"(<Rogue id="a" combos="slash" spells="bolt" health="1" mana="0"/>)",
                                 R"(<Rogue id="a" combos="slash" spells="bolt" health="1" mana="0"><Chapter floors="3"><Node type="Battle" minFloor="1"/></Chapter></Rogue>)",
                                 R"(<Rogue id="a" combos="slash" spells="bolt" health="1" mana="0"><Chapter><Node type="Battle"/><Floor index="2" type="Boss"/></Chapter></Rogue>)" } )
    {
        sw::ActionPlatformerCatalog catalog;
        sw::string                  broken = text;
        broken.insert( broken.find( "</ActionPlatformer>" ), pRogue );
        SW_EXPECT_FALSE( catalog.loadFromDetachedText( broken, "ActionRogueRunTest" ) );
    }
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

/** @brief [ActionRogueRunTest] Bolt 는 겨눈 줄의 가장 가까운 하나, Nova 는 범위 안 모두를 맞힌다 */
SW_TEST_CASE( ActionRogueRunTest, SpellsPickTheirTargets )
{
    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kRogueXML, "ActionRogueRunTest" ) );
    const sw::vector<sw::float2> listPosition{ sw::float2{ -1.0f, 0.0f }, sw::float2{ 6.0f, 0.0f }, sw::float2{ 3.0f, 0.0f }, sw::float2{ 2.0f, 4.0f } };
    sw::vector<int32>            listTarget;

    sw::ActionRogueRun::findSpellTargets( *catalog.findSpell( sw::hashed_string( "bolt" ) ), sw::float2{ 0.0f, 0.0f }, sw::float2{ 1.0f, 0.0f }, 1.0f, listPosition, listTarget );
    SW_REQUIRE_TRUE( listTarget.size() == 1 );
    SW_EXPECT_EQUAL( 2, listTarget[0] );

    // 비스듬히 위로 겨누면 그 줄 위의 것을 맞힌다
    const sw::float2 aim = sw::float2{ 2.0f, 4.0f }.normalized();
    sw::ActionRogueRun::findSpellTargets( *catalog.findSpell( sw::hashed_string( "bolt" ) ), sw::float2{ 0.0f, 0.0f }, aim, 1.0f, listPosition, listTarget );
    SW_REQUIRE_TRUE( listTarget.size() == 1 );
    SW_EXPECT_EQUAL( 3, listTarget[0] );

    sw::ActionRogueRun::findSpellTargets( *catalog.findSpell( sw::hashed_string( "nova" ) ), sw::float2{ 0.0f, 0.0f }, sw::float2{ 1.0f, 0.0f }, 1.0f, listPosition, listTarget );
    SW_EXPECT_EQUAL( 3, static_cast<int32>( listTarget.size() ) );
}

/** @brief [ActionRogueRunTest] 음식은 배부름 한도 안에서만 먹고, 먹으면 회복하고 강화를 얻는다. 방을 지나면 배가 꺼지고, 쓰러지면 가방 · 배부름 · 강화를 잃는다. 상태 바이트로 왕복한다 */
SW_TEST_CASE( ActionRogueRunTest, FoodHealsUntilThePlayerIsFull )
{
    sw::ActionPlatformerCatalog catalog;
    sw::RunUpgradeCatalog       upgrades;
    sw::string                  text        = kRogueXML;
    sw::string                  upgradeText = kUpgradeXML;
    text.insert( text.find( "</ActionPlatformer>" ), R"(<Food id="soup" name="Soup" satiety="60" heal="3" upgrade="full"/><Food id="bread" name="Bread" satiety="40"/>)" );
    text.insert( text.find( "gold=\"10\"" ), "satietyMax=\"100\" satietyPerRoom=\"30\" " );
    upgradeText.insert( upgradeText.find( "</RunUpgradeCatalog>" ), R"(<Upgrade id="full" name="Full" type="Passive"><Stats health="2"/></Upgrade>)" );
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( text, "ActionRogueRunTest" ) );
    SW_REQUIRE_TRUE( upgrades.loadFromDetachedText( upgradeText, "ActionRogueRunTest" ) );
    SW_REQUIRE_TRUE( catalog.validateFoodUpgrades( upgrades ) );
    const sw::ActionRogueDef& def = *catalog.findRogue( sw::hashed_string( "descent" ) );

    sw::ActionRogueRun run;
    run.initialize( def, upgrades, 1 );
    run.takeFood( sw::hashed_string( "soup" ) );
    SW_EXPECT_TRUE( run.eatFood( def, upgrades, catalog ) == nullptr ); // 준비 단계에서는 먹지 않는다
    SW_REQUIRE_TRUE( run.choose( def, upgrades, sw::ActionRogueRun::kStartSlot ) );
    SW_EXPECT_TRUE( run.getFoods().empty() ); // 새 판은 빈 가방이다
    SW_REQUIRE_TRUE( run.choose( def, upgrades, 0 ) );

    for ( const utf8* pFoodID : { "soup", "soup", "bread" } )
    {
        run.takeFood( sw::hashed_string( pFoodID ) );
    }
    run.hurt( def, upgrades, 4 );
    const sw::ActionFoodDef* pEaten = run.eatFood( def, upgrades, catalog );
    SW_REQUIRE_NOT_NULL( pEaten );
    SW_EXPECT_EQUAL( sw::hashed_string( "soup" ), pEaten->_id );
    SW_EXPECT_EQUAL( 9, run.getHealth() );
    SW_EXPECT_EQUAL( 12, run.getMaxHealth( def, upgrades ) );
    // 두 번째 수프는 한도(100)를 넘겨 건너뛰고, 들어가는 빵을 먹는다
    pEaten = run.eatFood( def, upgrades, catalog );
    SW_REQUIRE_NOT_NULL( pEaten );
    SW_EXPECT_EQUAL( sw::hashed_string( "bread" ), pEaten->_id );
    SW_EXPECT_EQUAL( 100, run.getSatiety() );
    SW_EXPECT_TRUE( run.eatFood( def, upgrades, catalog ) == nullptr );
    SW_EXPECT_EQUAL( static_cast<size_t>( 1 ), run.getFoods().size() );

    run.clearRoom( def, upgrades );
    SW_EXPECT_EQUAL( 70, run.getSatiety() );
    sw::ActionRogueRun restored;
    SW_REQUIRE_TRUE( sw::StateBytesTestUtil::roundTrips( run, restored ) );
    SW_EXPECT_EQUAL( 70, restored.getSatiety() );
    SW_EXPECT_EQUAL( static_cast<size_t>( 1 ), restored.getFoods().size() );
    SW_EXPECT_EQUAL( run.getRoomSeed(), restored.getRoomSeed() );

    run.fail( def, upgrades );
    SW_EXPECT_EQUAL( 0, run.getSatiety() );
    SW_EXPECT_TRUE( run.getFoods().empty() );
    SW_EXPECT_EQUAL( 10, run.getMaxHealth( def, upgrades ) );
}

/** @brief [ActionRogueRunTest] 판 안의 축복 · 영구 강화를 적은 음식은 판을 열 때 거절한다 */
SW_TEST_CASE( ActionRogueRunTest, FoodMustGrantAPassiveUpgrade )
{
    SW_EXPECT_LOG( "ActionPlatformer.FoodUnknownUpgrade" );
    sw::ActionPlatformerCatalog catalog;
    sw::RunUpgradeCatalog       upgrades;
    sw::string                  text = kRogueXML;
    text.insert( text.find( "</ActionPlatformer>" ), R"(<Food id="soup" name="Soup" satiety="60" upgrade="vitality"/>)" );
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( text, "ActionRogueRunTest" ) );
    SW_REQUIRE_TRUE( upgrades.loadFromDetachedText( kUpgradeXML, "ActionRogueRunTest" ) );
    SW_EXPECT_FALSE( catalog.validateFoodUpgrades( upgrades ) );
}

/** @brief [ActionRogueRunTest] 방은 적은 부분 뒤에 묶음의 조각을 섞어 붙이고 벽으로 막는다. 조각의 적은 붙은 자리로 옮겨지고, 같은 씨앗은 같은 방이며, 씨앗에 따라 차례가 달라진다 */
SW_TEST_CASE( ActionRogueRunTest, RoomsAreAssembledFromPieces )
{
    sw::ActionPlatformerCatalog catalog;
    sw::string                  text = kRogueXML;
    text.insert( text.find( "</ActionPlatformer>" ), R"(<Room id="tower" type="Tower" startX="1.5" startY="1.6" piecePool="stairs" pieceCount="2" foods="a,b"><Row tiles="#.."/><Row tiles="###"/></Room>
<RoomPiece id="ledge" pool="stairs"><Row tiles=".-."/><Row tiles="###"/><Enemy pattern="dummy" x="1" y="1.5"/></RoomPiece>
<RoomPiece id="block" pool="stairs"><Row tiles=".#.."/><Row tiles="####"/><Enemy pattern="dummy" x="3" y="1.5"/></RoomPiece>
<RoomPiece id="other" pool="cellar"><Row tiles="."/><Enemy pattern="dummy" x="0" y="1.5"/></RoomPiece>
<Food id="a" name="A" satiety="1"/><Food id="b" name="B" satiety="1"/>)" );
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( text, "ActionRogueRunTest" ) );
    const sw::hashed_string type( "Tower" );

    int32 ledgeFirstCount = 0;
    int32 foodACount      = 0;
    for ( uint32 index = 1; index <= 16; ++index )
    {
        const uint32                          seed = sw::DeterministicRandom32::deriveSeed( index, 0u ); // 판이 방 씨앗을 내는 길과 같다. 섞지 않은 작은 씨앗은 첫 난수가 늘 0 가까이다
        const sw::optional<sw::ActionRoomDef> room = catalog.makeRoom( type, 0, seed );
        const sw::optional<sw::ActionRoomDef> same = catalog.makeRoom( type, 0, seed );
        SW_REQUIRE_TRUE( room.has_value() && same.has_value() );
        SW_REQUIRE_TRUE( room->_listRow.size() == 2 && room->_listEnemy.size() == 2 && room->_listFood.size() == 1 );
        SW_EXPECT_TRUE( room->_listRow[0]._tiles == same->_listRow[0]._tiles );
        SW_EXPECT_TRUE( room->_listRow[1]._tiles == "###########" );
        const bool bLedgeFirst = room->_listRow[0]._tiles == "#...-..#..#";
        SW_EXPECT_TRUE( bLedgeFirst || room->_listRow[0]._tiles == "#...#...-.#" );
        SW_EXPECT_EQUAL( bLedgeFirst ? 4.0f : 6.0f, room->_listEnemy[0]._x );
        SW_EXPECT_EQUAL( bLedgeFirst ? 9.0f : 8.0f, room->_listEnemy[1]._x );
        ledgeFirstCount += bLedgeFirst ? 1 : 0;
        foodACount += room->_listFood[0] == sw::hashed_string( "a" ) ? 1 : 0;
    }
    SW_EXPECT_TRUE( 0 < ledgeFirstCount && ledgeFirstCount < 16 );
    SW_EXPECT_TRUE( 0 < foodACount && foodACount < 16 );
    SW_EXPECT_FALSE( catalog.makeRoom( sw::hashed_string( "Nowhere" ), 0, 1 ).has_value() );
}

/** @brief [ActionRogueRunTest] 묶음이 비었거나, 이음 열이 어긋나거나, 줄 · 적이 없는 조각은 읽기 오류다 — 어느 씨앗에서만 막히는 방을 두지 않는다 */
SW_TEST_CASE( ActionRogueRunTest, BrokenRoomPiecesAreRejected )
{
    SW_EXPECT_LOG( "ActionPlatformerCatalog.RoomPieceMissing" );
    SW_EXPECT_LOG( "ActionPlatformerCatalog.RoomPieceSeam" );
    SW_EXPECT_LOG( "ActionPlatformerCatalog.RoomPieceIncomplete" );
    constexpr const utf8* kRoomXML = R"(<Room id="tower" type="Tower" startX="1.5" startY="1.6" piecePool="stairs" pieceCount="1"><Row tiles="#."/><Row tiles="##"/></Room>)";
    for ( const utf8* pPiece : { "",
                                 R"(<RoomPiece id="a" pool="stairs"><Row tiles="#."/><Row tiles="##"/><Enemy pattern="dummy" x="1" y="1.5"/></RoomPiece>)",
                                 R"(<RoomPiece id="a" pool="stairs"><Row tiles="##"/><Enemy pattern="dummy" x="1" y="1.5"/></RoomPiece>)",
                                 R"(<RoomPiece id="a" pool="stairs"><Row tiles=".."/><Row tiles="##"/></RoomPiece>)" } )
    {
        sw::ActionPlatformerCatalog catalog;
        sw::string                  text = kRogueXML;
        text.insert( text.find( "</ActionPlatformer>" ), pPiece );
        text.insert( text.find( "</ActionPlatformer>" ), kRoomXML );
        SW_EXPECT_FALSE( catalog.loadFromDetachedText( text, "ActionRogueRunTest" ) );
    }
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

/**
 * @brief [ActionRogueRunTest] 가면 판은 시작 가면의 콤보 · 주문으로 열리고, 가면 방을 지나면 들지 않은 가면을 골라 둘까지 든다. 바꿔 쓰기는 방에서만 되고 콤보 전환의 쿨다운이 재사용 대기다.
 *        능력치는 쓴 가면 것만 걸린다. 셋째 가면은 셋 가운데 하나를 버려야 얻고, 쓰러지면 가면을 잃는다. 상태 바이트로 왕복한다
 */
SW_TEST_CASE( ActionRogueRunTest, MasksSwapOnCooldownAndTheThirdDiscardsOne )
{
    sw::ActionPlatformerCatalog catalog;
    sw::RunUpgradeCatalog       upgrades;
    sw::MoveCatalog             moves;
    sw::PlatformTileMap         map;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( makeMaskCatalogText( kMaskRogueXML ), "ActionRogueRunTest" ) );
    SW_REQUIRE_TRUE( upgrades.loadFromDetachedText( kUpgradeXML, "ActionRogueRunTest" ) );
    SW_REQUIRE_TRUE( moves.loadFromDetachedText( kMaskMoveXML, "ActionRogueRunTest" ) );
    SW_REQUIRE_TRUE( map.loadFromDetachedText( "   #\n    \n    \n", 1000.0f, sw::float2{ -1500.0f, -1500.0f } ) );
    const sw::ActionRogueDef& def = *catalog.findRogue( sw::hashed_string( "masks" ) );
    const sw::hashed_string   plain( "plain" );
    const sw::hashed_string   heavy( "heavy" );
    const sw::hashed_string   melee( "melee" );

    sw::ActionRogueRun run;
    run.initialize( def, upgrades, 1 );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, sw::ActionRogueRun::kStartSlot ) );
    SW_REQUIRE_TRUE( run.getMasks().size() == 1 );
    SW_EXPECT_EQUAL( plain, run.getMasks().front()._id );
    SW_EXPECT_EQUAL( sw::hashed_string( "slash" ), run.getComboID() );
    SW_EXPECT_EQUAL( sw::hashed_string( "bolt" ), run.getSpellID() );

    sw::ActionPlatformerCombatSimulation combat( catalog, moves );
    SW_REQUIRE_TRUE( combat.initialize( run.getComboID() ) );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, 0 ) );
    SW_EXPECT_TRUE( run.swapMask( def, upgrades, combat ) == nullptr ); // 가면이 하나뿐이다

    // 싸움 방은 가면을 주지 않는다. 하나뿐인 축복을 받고 가면 방으로 간다
    run.clearRoom( def, upgrades );
    SW_REQUIRE_TRUE( run.getPhase() == sw::ActionRoguePhase::Boon );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, 0 ) );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, 0 ) );
    SW_EXPECT_EQUAL( sw::hashed_string( "Vestry" ), run.getRoomType() );
    run.clearRoom( def, upgrades );
    SW_REQUIRE_TRUE( run.getPhase() == sw::ActionRoguePhase::Mask );
    sw::vector<sw::string> listChoice;
    run.describeChoices( def, upgrades, listChoice );
    SW_REQUIRE_TRUE( listChoice.size() == 2 ); // 든 가면은 나오지 않는다
    SW_REQUIRE_TRUE( run.choose( def, upgrades, listChoice[0] == "Heavy" ? 0 : 1 ) );
    SW_EXPECT_TRUE( run.getPhase() == sw::ActionRoguePhase::Path ); // 축복이 바닥나 바로 갈림길이다
    SW_REQUIRE_TRUE( run.getMasks().size() == 2 );
    SW_EXPECT_EQUAL( plain, run.getMasks().front()._id );
    SW_EXPECT_EQUAL( 10, run.getMaxHealth( def, upgrades ) );           // 남는 가면의 능력치는 걸리지 않는다
    SW_EXPECT_TRUE( run.swapMask( def, upgrades, combat ) == nullptr ); // 방 밖에서는 바꾸지 않는다

    SW_REQUIRE_TRUE( run.choose( def, upgrades, 0 ) );
    SW_EXPECT_EQUAL( 1, run.getBonus( def, upgrades, melee ) ); // 저주가 풀린 축복
    const sw::ActionMaskDef* pWorn = run.swapMask( def, upgrades, combat );
    SW_REQUIRE_NOT_NULL( pWorn );
    SW_EXPECT_EQUAL( heavy, pWorn->_id );
    SW_EXPECT_EQUAL( sw::hashed_string( "bolt" ), pWorn->_swapSpellID ); // 부르는 쪽이 낼 교대 기술
    SW_EXPECT_EQUAL( heavy, run.getMasks().front()._id );
    SW_EXPECT_EQUAL( sw::hashed_string( "spear" ), run.getComboID() );
    SW_EXPECT_EQUAL( run.getComboID(), combat.getComboID() );
    SW_EXPECT_EQUAL( sw::hashed_string( "nova" ), run.getSpellID() );
    SW_EXPECT_EQUAL( 14, run.getMaxHealth( def, upgrades ) );
    SW_EXPECT_EQUAL( 2, run.getBonus( def, upgrades, melee ) );

    // 재사용 대기: 새 콤보의 전환 쿨다운(5 프레임)이 지나야 다시 바꾼다
    SW_EXPECT_TRUE( run.swapMask( def, upgrades, combat ) == nullptr );
    SW_EXPECT_EQUAL( heavy, run.getMasks().front()._id );
    for ( int32 frame = 0; frame < 5; ++frame )
    {
        combat.advanceFrame( map, sw::float2{ 0.0f, 0.0f } );
    }
    SW_EXPECT_EQUAL( 0, combat.getSwitchCooldownFrames() );
    pWorn = run.swapMask( def, upgrades, combat );
    SW_REQUIRE_NOT_NULL( pWorn );
    SW_EXPECT_EQUAL( plain, pWorn->_id );
    SW_EXPECT_EQUAL( sw::hashed_string( "slash" ), combat.getComboID() );
    SW_EXPECT_EQUAL( 10, run.getMaxHealth( def, upgrades ) );

    // 둘째 가면 방: 남은 가면은 하나이고, 두 칸이 차 있어 쓴 가면 · 남는 가면 · 새 가면 가운데 하나를 버린다
    run.clearRoom( def, upgrades );
    SW_REQUIRE_TRUE( run.getPhase() == sw::ActionRoguePhase::Mask );
    run.describeChoices( def, upgrades, listChoice );
    SW_REQUIRE_TRUE( listChoice.size() == 1 );
    SW_EXPECT_TRUE( listChoice[0] == "Quick" );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, 0 ) );
    SW_REQUIRE_TRUE( run.getPhase() == sw::ActionRoguePhase::Discard );
    SW_EXPECT_EQUAL( static_cast<size_t>( 2 ), run.getMasks().size() );
    run.describeChoices( def, upgrades, listChoice );
    SW_REQUIRE_TRUE( listChoice.size() == 3 );
    // 버리기 문구는 풀지 않은 현지화 메시지다(가면 이름이 키 인자).
    SW_EXPECT_TRUE( listChoice[0] == SW_LOCALIZED_MESSAGE( "ActionPlatformer", "ChoiceDrop" ).addKey( "name", "Plain" ).str() );
    SW_EXPECT_TRUE( listChoice[1] == SW_LOCALIZED_MESSAGE( "ActionPlatformer", "ChoiceDrop" ).addKey( "name", "Heavy" ).str() );
    SW_EXPECT_TRUE( listChoice[2] == SW_LOCALIZED_MESSAGE( "ActionPlatformer", "ChoiceDrop" ).addKey( "name", "Quick" ).str() );
    SW_EXPECT_FALSE( run.choose( def, upgrades, 3 ) );

    sw::ActionRogueRun restored;
    SW_REQUIRE_TRUE( sw::StateBytesTestUtil::roundTrips( run, restored ) );
    SW_EXPECT_TRUE( restored.getPhase() == sw::ActionRoguePhase::Discard );
    SW_REQUIRE_TRUE( restored.getMasks().size() == 2 );
    SW_EXPECT_EQUAL( plain, restored.getMasks().front()._id );
    SW_EXPECT_EQUAL( heavy, restored.getMasks().back()._id );
    SW_EXPECT_TRUE( restored.isMaskStateValid( def ) );
    SW_EXPECT_FALSE( restored.isMaskStateValid( *catalog.findRogue( sw::hashed_string( "descent" ) ) ) ); // 가면이 없는 판의 상태가 아니다

    // 쓴 가면을 버리면 그 칸의 새 가면을 쓴다
    SW_REQUIRE_TRUE( restored.choose( def, upgrades, 0 ) );
    SW_EXPECT_EQUAL( sw::hashed_string( "quick" ), restored.getMasks().front()._id );
    SW_EXPECT_EQUAL( heavy, restored.getMasks().back()._id );
    SW_EXPECT_EQUAL( sw::hashed_string( "knife" ), restored.getComboID() );
    SW_EXPECT_EQUAL( 8, restored.getMaxMana( def, upgrades ) );
    SW_EXPECT_TRUE( restored.getPhase() == sw::ActionRoguePhase::Path );
    SW_REQUIRE_TRUE( restored.choose( def, upgrades, 0 ) );
    restored.clearRoom( def, upgrades );
    SW_EXPECT_TRUE( restored.getPhase() == sw::ActionRoguePhase::Won );

    // 새 가면을 버리면 그대로다
    SW_REQUIRE_TRUE( run.choose( def, upgrades, 2 ) );
    SW_REQUIRE_TRUE( run.getMasks().size() == 2 );
    SW_EXPECT_EQUAL( plain, run.getMasks().front()._id );
    SW_EXPECT_EQUAL( heavy, run.getMasks().back()._id );

    // 쓰러지면 가면을 잃고, 다음 판은 시작 가면 하나로 연다
    run.fail( def, upgrades );
    SW_EXPECT_TRUE( run.getMasks().empty() );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, sw::ActionRogueRun::kStartSlot ) );
    SW_EXPECT_EQUAL( static_cast<size_t>( 1 ), run.getMasks().size() );
}

/**
 * @brief [ActionRogueRunTest] 가면을 버리면 남은 든 가면의 랭크가 `maxRank` 까지 하나 오르고, 쓴 가면의 능력치는 `<Stats>` + `<PerRank>`×(랭크-1) 이다.
 *        버린 칸에 든 새 가면은 랭크 1 이다. 랭크는 상태 바이트로 왕복하고, 그 가면의 `maxRank` 를 넘는 상태는 거절한다
 */
SW_TEST_CASE( ActionRogueRunTest, DiscardedMaskRanksUpTheKeptMasks )
{
    // `kMaskRogueXML` 과 같은 판에 랭크만 더했다: 시작 가면은 랭크 2 까지, 떡대는 랭크 1 뿐이다.
    constexpr const utf8* kRankedMaskRogueXML = R"(<Room id="vestry" type="Vestry" startX="1.5" startY="1.6"><Row tiles="####"/><Enemy pattern="dummy" x="2" y="1.5"/></Room>
  <Rogue id="masks" startMask="plain" maskRooms="Vestry" health="10" mana="6" gold="10">
    <Chapter floors="4" columns="1" paths="1"><Node type="Battle"/><Floor index="1" type="Vestry"/><Floor index="2" type="Vestry"/><Floor index="-1" type="Boss"/></Chapter>
    <Mask id="plain" name="Plain" combo="slash" spell="bolt" swapSpell="nova" maxRank="2"><PerRank spell="3"/></Mask>
    <Mask id="heavy" name="Heavy" combo="spear" spell="nova" swapSpell="bolt"><Stats health="4"/><PerRank health="2"/></Mask>
    <Mask id="quick" name="Quick" combo="knife" spell="bolt" swapSpell="bolt" maxRank="3"><Stats mana="2"/></Mask>
  </Rogue>)";
    sw::ActionPlatformerCatalog catalog;
    sw::ActionPlatformerCatalog unrankedCatalog;
    sw::RunUpgradeCatalog       upgrades;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( makeMaskCatalogText( kRankedMaskRogueXML ), "ActionRogueRunTest" ) );
    SW_REQUIRE_TRUE( unrankedCatalog.loadFromDetachedText( makeMaskCatalogText( kMaskRogueXML ), "ActionRogueRunTest" ) );
    SW_REQUIRE_TRUE( upgrades.loadFromDetachedText( kUpgradeXML, "ActionRogueRunTest" ) );
    const sw::ActionRogueDef& def = *catalog.findRogue( sw::hashed_string( "masks" ) );
    const sw::hashed_string   spell( "spell" );

    sw::ActionRogueRun run;
    run.initialize( def, upgrades, 1 );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, sw::ActionRogueRun::kStartSlot ) );
    SW_REQUIRE_TRUE( run.getMasks().size() == 1 );
    SW_EXPECT_EQUAL( 1, run.getMasks().front()._rank );
    SW_EXPECT_EQUAL( 0, run.getBonus( def, upgrades, spell ) );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, 0 ) );
    run.clearRoom( def, upgrades );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, 0 ) ); // 하나뿐인 축복
    SW_REQUIRE_TRUE( run.choose( def, upgrades, 0 ) );
    run.clearRoom( def, upgrades );
    SW_REQUIRE_TRUE( run.getPhase() == sw::ActionRoguePhase::Mask );
    sw::vector<sw::string> listChoice;
    run.describeChoices( def, upgrades, listChoice );
    SW_REQUIRE_TRUE( listChoice.size() == 2 );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, listChoice[0] == "Heavy" ? 0 : 1 ) );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, 0 ) );
    run.clearRoom( def, upgrades );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, 0 ) ); // 남은 가면 하나(Quick)
    SW_REQUIRE_TRUE( run.getPhase() == sw::ActionRoguePhase::Discard );

    // 남는 가면(떡대)을 버리면 그 칸의 새 가면은 랭크 1 이고 쓴 가면이 오른다
    sw::ActionRogueRun replaced = run;
    SW_REQUIRE_TRUE( replaced.choose( def, upgrades, 1 ) );
    SW_REQUIRE_TRUE( replaced.getMasks().size() == 2 );
    SW_EXPECT_EQUAL( 2, replaced.getMasks().front()._rank );
    SW_EXPECT_EQUAL( sw::hashed_string( "quick" ), replaced.getMasks().back()._id );
    SW_EXPECT_EQUAL( 1, replaced.getMasks().back()._rank );

    // 새 가면을 버리면 든 가면 둘이 오른다 — 떡대는 최대 랭크가 1 이라 그대로다
    SW_REQUIRE_TRUE( run.choose( def, upgrades, 2 ) );
    SW_REQUIRE_TRUE( run.getMasks().size() == 2 );
    SW_EXPECT_EQUAL( 2, run.getMasks().front()._rank );
    SW_EXPECT_EQUAL( 1, run.getMasks().back()._rank );
    SW_EXPECT_EQUAL( 3, run.getBonus( def, upgrades, spell ) );
    SW_EXPECT_EQUAL( 10, run.getMaxHealth( def, upgrades ) ); // 남는 가면의 능력치는 걸리지 않는다

    sw::ActionRogueRun restored;
    SW_REQUIRE_TRUE( sw::StateBytesTestUtil::roundTrips( run, restored ) );
    SW_REQUIRE_TRUE( restored.getMasks().size() == 2 );
    SW_EXPECT_EQUAL( 2, restored.getMasks().front()._rank );
    SW_EXPECT_TRUE( restored.isMaskStateValid( def ) );
    SW_EXPECT_FALSE( restored.isMaskStateValid( *unrankedCatalog.findRogue( sw::hashed_string( "masks" ) ) ) ); // 그 판의 시작 가면은 랭크 1 뿐이다
}

/** @brief [ActionRogueRunTest] 판을 마치면(이기거나 쓰러져) 들고 돌아가는 금화를 귀환 상한으로 자른다. 판 안에서는 자르지 않는다 */
SW_TEST_CASE( ActionRogueRunTest, ReturnGoldIsCapped )
{
    sw::ActionPlatformerCatalog catalog;
    sw::RunUpgradeCatalog       upgrades;
    sw::string                  text = kRogueXML;
    text.insert( text.find( "gold=\"10\"" ), "returnGoldMax=\"15\" " );
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( text, "ActionRogueRunTest" ) );
    SW_REQUIRE_TRUE( upgrades.loadFromDetachedText( kUpgradeXML, "ActionRogueRunTest" ) );
    const sw::ActionRogueDef& def = *catalog.findRogue( sw::hashed_string( "descent" ) );

    sw::ActionRogueRun run;
    run.initialize( def, upgrades, 1 );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, sw::ActionRogueRun::kStartSlot ) );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, 0 ) );
    run.clearRoom( def, upgrades );
    SW_EXPECT_EQUAL( 10, run.getGold() );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, 0 ) );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, 0 ) );
    run.clearRoom( def, upgrades );
    SW_REQUIRE_TRUE( run.getPhase() == sw::ActionRoguePhase::Won );
    SW_EXPECT_EQUAL( 15, run.getGold() );

    // 모아 둔 금화도 한 벌이라 쓰러져 돌아갈 때 함께 잘린다
    sw::RunAccountProgress progress;
    progress._gold = 40;
    sw::ActionRogueRun fallen;
    fallen.initialize( def, upgrades, 1 );
    SW_REQUIRE_TRUE( fallen.applyProgress( def, upgrades, progress ) );
    SW_EXPECT_EQUAL( 40, fallen.getGold() );
    SW_REQUIRE_TRUE( fallen.choose( def, upgrades, sw::ActionRogueRun::kStartSlot ) );
    SW_REQUIRE_TRUE( fallen.choose( def, upgrades, 0 ) );
    SW_EXPECT_EQUAL( 40, fallen.getGold() );
    fallen.fail( def, upgrades );
    SW_EXPECT_EQUAL( 15, fallen.getGold() );
}

/** @brief [ActionRogueRunTest] 영구 강화를 선행으로 건 축복은 그 강화를 산 뒤의 판부터 나온다 */
SW_TEST_CASE( ActionRogueRunTest, PermanentUpgradeUnlocksABoon )
{
    sw::ActionPlatformerCatalog catalog;
    sw::RunUpgradeCatalog       upgrades;
    sw::string                  upgradeText = kUpgradeXML;
    upgradeText.insert( upgradeText.find( "</RunUpgradeCatalog>" ), R"(<Upgrade id="keen" name="Keen" type="Boon"><Require id="vitality"/><Stats melee="1"/></Upgrade>)" );
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kRogueXML, "ActionRogueRunTest" ) );
    SW_REQUIRE_TRUE( upgrades.loadFromDetachedText( upgradeText, "ActionRogueRunTest" ) );
    const sw::ActionRogueDef& def = *catalog.findRogue( sw::hashed_string( "descent" ) );

    sw::ActionRogueRun     run;
    sw::vector<sw::string> listChoice;
    run.initialize( def, upgrades, 1 );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, sw::ActionRogueRun::kStartSlot ) );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, 0 ) );
    run.clearRoom( def, upgrades );
    run.describeChoices( def, upgrades, listChoice );
    SW_EXPECT_EQUAL( static_cast<size_t>( 1 ), listChoice.size() ); // 저주 축복 하나뿐이다

    run.fail( def, upgrades );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, 1 ) ); // 금화 10 으로 Vitality 를 산다
    SW_REQUIRE_TRUE( run.choose( def, upgrades, sw::ActionRogueRun::kStartSlot ) );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, 0 ) );
    run.clearRoom( def, upgrades );
    run.describeChoices( def, upgrades, listChoice );
    SW_REQUIRE_TRUE( listChoice.size() == 2 );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, listChoice[0] == "Keen" ? 0 : 1 ) );
    SW_EXPECT_EQUAL( 1, run.getBuild().getRank( sw::hashed_string( "keen" ) ) );
    SW_EXPECT_EQUAL( 1, run.getBonus( def, upgrades, sw::hashed_string( "melee" ) ) );
}

/** @brief [ActionRogueRunTest] 겹친 가면 id · 두 가면이 함께 쓰는 콤보 · 판이 읽지 않는 능력치 · 갈림길에 없는 가면 방 · 뽑을 것도 시작 가면도 없는 판 · 없는 시작 가면 · 없는 주문은 읽기 오류다 */
SW_TEST_CASE( ActionRogueRunTest, BrokenMasksAreRejected )
{
    SW_EXPECT_LOG( "ActionPlatformerCatalog.MaskDuplicate" );
    SW_EXPECT_LOG( "ActionPlatformerCatalog.MaskComboShared" );
    SW_EXPECT_LOG( "ActionPlatformerCatalog.MaskRoomUnreachable" );
    SW_EXPECT_LOG( "ActionPlatformerCatalog.RogueIncomplete" );
    SW_EXPECT_LOG( "StatBlock.UnknownName" );
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );
    for ( const utf8* pRogue :
          { R"(<Rogue id="a" startMask="m" health="1" mana="0"><Chapter><Node type="Battle"/></Chapter><Mask id="m" name="M" combo="slash" spell="bolt" swapSpell="nova"/><Mask id="m" name="M" combo="spear" spell="bolt" swapSpell="nova"/></Rogue>)",
            R"(<Rogue id="a" startMask="m" health="1" mana="0"><Chapter><Node type="Battle"/></Chapter><Mask id="m" name="M" combo="slash" spell="bolt" swapSpell="nova"/><Mask id="n" name="N" combo="slash" spell="bolt" swapSpell="nova"/></Rogue>)",
            R"(<Rogue id="a" startMask="m" health="1" mana="0"><Chapter><Node type="Battle"/></Chapter><Mask id="m" name="M" combo="slash" spell="bolt" swapSpell="nova"><Stats might="1"/></Mask></Rogue>)",
            R"(<Rogue id="a" startMask="m" maskRooms="Shop" health="1" mana="0"><Chapter><Node type="Battle"/></Chapter><Mask id="m" name="M" combo="slash" spell="bolt" swapSpell="nova"/></Rogue>)",
            R"(<Rogue id="a" health="1" mana="0"><Chapter><Node type="Battle"/></Chapter><Mask id="m" name="M" combo="slash" spell="bolt" swapSpell="nova"/></Rogue>)",
            R"(<Rogue id="a" startMask="ghost" health="1" mana="0"><Chapter><Node type="Battle"/></Chapter><Mask id="m" name="M" combo="slash" spell="bolt" swapSpell="nova"/></Rogue>)",
            R"(<Rogue id="a" startMask="m" health="1" mana="0"><Chapter><Node type="Battle"/></Chapter><Mask id="m" name="M" combo="slash" spell="bolt" swapSpell="ghost"/></Rogue>)" } )
    {
        sw::ActionPlatformerCatalog catalog;
        SW_EXPECT_FALSE( catalog.loadFromDetachedText( makeMaskCatalogText( pRogue ), "ActionRogueRunTest" ) );
    }
}

SW_TEST_FILE_END()
