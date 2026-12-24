#include "pch.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionPlatformerCatalog.h"
#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionRogueRun.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestActionRogueRun )

namespace
{
    constexpr const utf8* kRogueXML = R"(<ActionPlatformer>
  <Motor halfExtents="0.35,0.45" runSpeed="7" groundAcceleration="70" airAcceleration="40" jumpHeight="3.2" timeToApex="0.38" fallGravityScale="1.6" jumpCutRatio="0.45" maxFallSpeed="18" coyoteTime="0.1" jumpBufferTime="0.12" wallSlideSpeed="2.5" wallJumpSpeedX="7.5" wallJumpSpeedY="12" wallJumpLockTime="0.15" dashSpeed="18" dashDuration="0.15" dashCooldown="0.3" climbSpeed="4" dropThroughTime="0.25" dashEndSpeedScale="0.4" climbJumpScale="0.8" climbSideScale="0.5" moveDeadzone="0.1" extraJumpCount="0" airDashCount="1" wallJump="true"/>
  <Grading><Grade id="S" min="90"/></Grading>
  <Combo id="slash" moves="a"/>
  <Combo id="spear" moves="b"/>
  <Spell id="bolt" name="Bolt" kind="Bolt" damage="2" mana="2" range="10"/>
  <Spell id="nova" name="Nova" kind="Nova" damage="1" mana="3" range="5"/>
  <Room id="hall" kind="Battle" startX="1.5" startY="1.6"><Row tiles="####"/><Enemy pattern="dummy" x="2" y="1.5"/></Room>
  <Room id="throne" kind="Boss" startX="1.5" startY="1.6"><Row tiles="####"/><Enemy pattern="dummy" x="2" y="1.5"/></Room>
  <Rogue id="descent" combos="slash,spear" spells="bolt,nova" health="10" mana="6" manaPerKill="1" gold="10" floors="2" columns="1" paths="1">
    <Node kind="Battle"/>
    <Floor index="-1" kind="Boss"/>
  </Rogue>
</ActionPlatformer>)";

    constexpr const utf8* kUpgradeXML = R"(<RunUpgradeCatalog>
  <Upgrade id="glass" name="Glass" kind="Boon" curseRooms="1"><Stats melee="1"/><Curse taken="1"/></Upgrade>
  <Upgrade id="vitality" name="Vitality" kind="Permanent" price="10"><Stats health="2"/></Upgrade>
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
    run.fail( upgrades );
    SW_EXPECT_TRUE( run.getPhase() == sw::ActionRoguePhase::Prepare );
    SW_EXPECT_EQUAL( 10, run.getGold() );
    SW_EXPECT_TRUE( run.getBuild()._listRank.empty() );
    SW_REQUIRE_TRUE( run.choose( def, upgrades, 1 ) );
    SW_EXPECT_EQUAL( 0, run.getGold() );

    sw::Archive written;
    run.writeState( written );
    sw::Archive        source( written.getData(), written.getSize() );
    sw::ActionRogueRun restored;
    SW_REQUIRE_TRUE( restored.readState( source ) );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( restored.getPermanent()._listRank.size() ) );
    SW_REQUIRE_TRUE( restored.choose( def, upgrades, 0 ) );
    SW_EXPECT_EQUAL( 12, restored.getHealth() );
    SW_EXPECT_EQUAL( 2, restored.getRunCount() );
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
        run.fail( upgrades );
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
    SW_EXPECT_TRUE( pCutscene->findInk( 'r' ) != nullptr );
    SW_EXPECT_TRUE( pCutscene->findInk( '.' ) == nullptr );
}

SW_TEST_FILE_END()
