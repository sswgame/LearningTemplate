#include "pch.h"

#include "Core/Container/string.h"
#include "Core/String/StringBuilder.h"

#include "Game/Framework/Kits/Genre/Action/BeastHunt/BeastHuntCamp.h"
#include "Game/Framework/Kits/Genre/Action/BeastHunt/BeastHuntCatalog.h"
#include "Game/Framework/Kits/Genre/Action/BeastHunt/BeastHuntEncounter.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/LootCatalog.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestBeastHuntEncounter )

using namespace sw;

namespace
{
    constexpr float32 kStep = 1.0f / 60.0f;

    constexpr const utf8* kLootXML = R"(<LootCatalog>
        <Table id="body" rolls="1"><Entry item="hide" weight="1"/></Table>
        <Table id="tail" rolls="1"><Entry item="tail" weight="1"/></Table>
        <Table id="capture" rolls="1"><Entry item="scale" weight="1"/></Table>
        <Table id="wound" rolls="1"><Entry item="fang" weight="1"/></Table>
        <Table id="gather" rolls="1"><Entry item="herb" weight="1"/></Table>
    </LootCatalog>)";

    /** @brief 괴물 하나짜리 수렵 데이터입니다. @p rival 은 `<Rival>` 원소(없으면 빈 글)입니다. */
    string makeHuntXML( const utf8* rival, int32 faints, float32 attackDamage )
    {
        StringBuilder<constant::buffer::kMax4096> xml;
        xml.appendFormat( "<BeastHuntCatalog faints=\"%#\" maxAllies=\"3\">", faints );
        xml.append( R"(
            <Weapon id="blade" kind="Slash" reach="3">
                <Move id="cut" windup="0.1" recovery="0.1" damage="20"/>
                <Move id="leap" windup="0.1" recovery="0.1" damage="10" mount="20" kind="Jump"/>
                <Move id="rend" windup="0.1" recovery="0.1" damage="40" kind="Focus"/>
                <Sharpness points="10" scale="1" minHitzone="0.2"/>
                <Sharpness points="10" scale="0.8" minHitzone="1.5"/>
            </Weapon>
            <Weapon id="bow" kind="Pierce" reach="12" magazine="2" reserve="4" reload="0.5">
                <Move id="shot" windup="0.1" recovery="0.1" damage="10"/>
            </Weapon>
            <Skill id="attack" perLevel="2" maxLevel="3" value="0.1"/>
            <Skill id="health" perLevel="2" maxLevel="3" value="25"/>
            <Armor id="cap" set="mire"><Stats attack="1"/></Armor>
            <Armor id="coat" set="mire"><Stats attack="1"/></Armor>
            <SetBonus set="mire" pieces="2"><Stats attack="2"/></SetBonus>
            <Loadout id="bare"/>
            <Loadout id="mire"><Piece armor="cap"/><Piece armor="coat"/></Loadout>
            <Meal id="bread"/>
            <Meal id="stew"><Stats health="2"/></Meal>
            <Meal id="jerky" duration="1"><Stats attack="4"/><Cost item="meat" count="2"/></Meal>
            <Pantry><Item item="meat" count="3"/></Pantry>
            <Season id="calm" gatherTable="gather"/>
            <Season id="harsh" damageScale="2"/>
            <Party members="1" healthScale="1"/>
            <Party members="2" healthScale="1.5"/>
            <Party members="3" healthScale="2"/>
            <Party members="4" healthScale="2.5"/>
            <Monster id="beast" speed="3" turnRate="2" startX="8" nestX="0" nestZ="14" fleeBelow="0.3" captureBelow="0.3" nestRegen="100"
                     nestWakeRatio="0.6" mountNeed="30" mountAttacks="3" shakeInterval="2" shakeDamage="20" trapDuration="6"
                     carveTable="body" carveCount="2" captureTable="capture" captureRolls="3">
                <Health maxHealth="2000" poiseMax="50" poiseBreakDuration="2"/>
                <Strike>
                    <Part name="head" zone="Front" breakHealth="30" woundHealth="30" woundDamageScale="1.5" woundTable="wound"/>
                    <Part name="tail" zone="Back" damageScale="0.8" severHealth="40" carveTable="tail" carveCount="1"/>
                    <Part name="back" zone="High" damageScale="0.5"/>
                </Strike>)" );
        xml.appendFormat( "<Attack id=\"sweep\" damage=\"%#\" reach=\"3\" halfAngle=\"180\" windup=\"0.5\" interval=\"1\"/>", attackDamage );
        xml.append( rival );
        xml.append( "</Monster></BeastHuntCatalog>" );
        return xml.toString();
    }

    struct Hunt
    {
        BeastHuntCatalog   _catalog;
        LootCatalog        _loot;
        BeastHuntEncounter _encounter;

        [[nodiscard]] bool open( const BeastHuntBuild& build, const utf8* rival = "", int32 faints = 2, float32 attackDamage = 15.0f )
        {
            const string xml = makeHuntXML( rival, faints, attackDamage );
            if ( _catalog.loadFromDetachedText( xml.c_str(), "BeastHuntTest" ) == false || _loot.loadFromDetachedText( kLootXML, "BeastHuntTest" ) == false )
                return false;
            return _encounter.start( _catalog, _loot, hashed_string( "beast" ), build, 7 );
        }

        void step( const BeastHuntCommand& command ) { _encounter.update( GameSeconds{ kStep }, command ); }

        /** @brief 같은 명령으로 @p seconds 동안, 또는 @p stop 이 참이 될 때까지 돌립니다. */
        template <typename TStop>
        void run( float32 seconds, const BeastHuntCommand& command, TStop&& stop )
        {
            const int32 steps = static_cast<int32>( seconds / kStep );
            for ( int32 index = 0; index < steps && stop() == false; ++index )
            {
                step( command );
            }
        }

        void wait( float32 seconds )
        {
            run( seconds, BeastHuntCommand{}, []()
            { return false; } );
        }

        /** @brief 점프 공격으로 올라탈 때까지 돌립니다. */
        void mount()
        {
            BeastHuntCommand jump;
            jump._bJump = true;
            run( 5.0f, jump, [this]()
            { return _encounter.getMood() == BeastHuntMood::Mounted; } );
        }
    };
} // namespace

SW_TEST_CASE( BeastHuntEncounterTest, RearCutsSeverTheTailAndBothTailAndBodyAreCarved )
{
    Hunt hunt;
    SW_REQUIRE_TRUE( hunt.open( BeastHuntBuild{} ) );
    BeastHuntEncounter& encounter = hunt._encounter;
    encounter.setPacified( true );
    encounter.placeHunter( HitZone::Back );
    BeastHuntCommand attack;
    attack._bAttack = true;
    hunt.run( 5.0f, attack, [&encounter]()
    { return encounter.countSeveredParts() == 1; } );
    SW_REQUIRE_TRUE( encounter.countSeveredParts() == 1 );

    BeastHuntCommand carve;
    carve._bCarve = true;
    hunt.step( carve );
    SW_EXPECT_EQUAL( 1, encounter.getCarveCount() );

    encounter.weaken( 0.0f );
    hunt.run( 5.0f, attack, [&encounter]()
    { return encounter.getStage() == BeastHuntStage::Carve; } );
    SW_REQUIRE_TRUE( encounter.getStage() == BeastHuntStage::Carve );
    hunt.run( 1.0f, carve, [&encounter]()
    { return encounter.getStage() == BeastHuntStage::Slain; } );
    SW_EXPECT_TRUE( encounter.getStage() == BeastHuntStage::Slain );
    SW_EXPECT_EQUAL( 3u, static_cast<uint32>( encounter.getHaul().size() ) );
}

SW_TEST_CASE( BeastHuntEncounterTest, DullBladeBouncesUntilSharpened )
{
    Hunt hunt;
    SW_REQUIRE_TRUE( hunt.open( BeastHuntBuild{} ) );
    BeastHuntEncounter& encounter = hunt._encounter;
    encounter.setPacified( true );
    encounter.placeHunter( HitZone::Front );
    BeastHuntCommand attack;
    attack._bAttack = true;
    hunt.run( 10.0f, attack, [&encounter]()
    { return encounter.getBounces() > 0; } );
    SW_REQUIRE_TRUE( encounter.getBounces() > 0 );
    SW_EXPECT_EQUAL( 1, encounter.findSharpnessLevel() );
    SW_EXPECT_EQUAL( 1, encounter.countBrokenParts() );

    hunt.wait( 1.0f );
    BeastHuntCommand sharpen;
    sharpen._bSharpen = true;
    hunt.step( sharpen );
    hunt.wait( 3.0f );
    SW_EXPECT_EQUAL( 1, encounter.getSharpenCount() );
    SW_EXPECT_EQUAL( 20, encounter.getSharpness() );
}

SW_TEST_CASE( BeastHuntEncounterTest, RangedWeaponReloadsFromReserve )
{
    Hunt           hunt;
    BeastHuntBuild build;
    build._weapon = 1;
    SW_REQUIRE_TRUE( hunt.open( build ) );
    BeastHuntEncounter& encounter = hunt._encounter;
    encounter.setPacified( true );
    const int32 steps = static_cast<int32>( 5.0f / kStep );
    for ( int32 index = 0; index < steps && encounter.getReloadCount() == 0; ++index )
    {
        hunt.step( encounter.makeAutoCommand() );
    }
    SW_EXPECT_EQUAL( 1, encounter.getReloadCount() );
    SW_EXPECT_EQUAL( 2, encounter.getAmmo() );
    SW_EXPECT_EQUAL( 2, encounter.getReserve() );
}

SW_TEST_CASE( BeastHuntEncounterTest, JumpAttacksMountAndMountedAttacksTopple )
{
    Hunt hunt;
    SW_REQUIRE_TRUE( hunt.open( BeastHuntBuild{} ) );
    BeastHuntEncounter& encounter = hunt._encounter;
    encounter.setPacified( true );
    encounter.placeHunter( HitZone::Front );
    hunt.mount();
    SW_REQUIRE_TRUE( encounter.getMood() == BeastHuntMood::Mounted );
    BeastHuntCommand attack;
    attack._bAttack = true;
    hunt.run( 1.5f, attack, [&encounter]()
    { return encounter.getMood() != BeastHuntMood::Mounted; } );
    SW_EXPECT_TRUE( encounter.getMood() == BeastHuntMood::Fight );
    SW_EXPECT_EQUAL( 1, encounter.getTopples() );
}

SW_TEST_CASE( BeastHuntEncounterTest, ShakeThrowsOffAHunterWhoDoesNotHoldOn )
{
    Hunt hunt;
    SW_REQUIRE_TRUE( hunt.open( BeastHuntBuild{} ) );
    BeastHuntEncounter& encounter = hunt._encounter;
    encounter.setPacified( true );
    encounter.placeHunter( HitZone::Front );
    hunt.mount();
    SW_REQUIRE_TRUE( encounter.getMood() == BeastHuntMood::Mounted );
    hunt.wait( 3.0f );
    SW_EXPECT_TRUE( encounter.getMood() == BeastHuntMood::Fight );
    SW_EXPECT_EQUAL( 80.0f, encounter.getHunterHealth().getHealth() );
}

SW_TEST_CASE( BeastHuntEncounterTest, TrappedAndTranquilizedBeastIsCaptured )
{
    Hunt hunt;
    SW_REQUIRE_TRUE( hunt.open( BeastHuntBuild{} ) );
    BeastHuntEncounter& encounter = hunt._encounter;
    encounter.setPacified( true );
    encounter.weaken( 0.1f );
    encounter.placeHunter( HitZone::Front );
    BeastHuntCommand trap;
    trap._bTrap = true;
    hunt.step( trap );
    SW_REQUIRE_TRUE( encounter.getMood() == BeastHuntMood::Trapped );
    BeastHuntCommand tranq;
    tranq._bTranq = true;
    hunt.step( tranq );
    hunt.step( tranq );
    SW_EXPECT_TRUE( encounter.getStage() == BeastHuntStage::Captured );
    SW_EXPECT_EQUAL( 3u, static_cast<uint32>( encounter.getHaul().size() ) );
}

SW_TEST_CASE( BeastHuntEncounterTest, WoundedBeastFleesToItsNestAndSleepsItOff )
{
    Hunt hunt;
    SW_REQUIRE_TRUE( hunt.open( BeastHuntBuild{} ) );
    BeastHuntEncounter& encounter = hunt._encounter;
    encounter.weaken( 0.2f );
    hunt.run( 15.0f, BeastHuntCommand{}, [&encounter]()
    { return encounter.getSleeps() == 1; } );
    SW_REQUIRE_TRUE( encounter.getSleeps() == 1 );
    SW_EXPECT_EQUAL( 1, encounter.getFlees() );
    hunt.run( 10.0f, BeastHuntCommand{}, [&encounter]()
    { return encounter.getMood() == BeastHuntMood::Fight; } );
    SW_EXPECT_TRUE( encounter.getMood() == BeastHuntMood::Fight );
    SW_EXPECT_TRUE( encounter.getQuarryHealth().getHealthRatio() >= 0.6f );
}

SW_TEST_CASE( BeastHuntEncounterTest, RivalStartsATurfWarThatHurtsTheBeast )
{
    Hunt hunt;
    SW_REQUIRE_TRUE( hunt.open( BeastHuntBuild{}, R"(<Rival id="other" delay="0.5" fightDuration="1" damage="100" speed="10" range="3" startX="14" startZ="0"/>)" ) );
    BeastHuntEncounter& encounter = hunt._encounter;
    encounter.setPacified( true );
    hunt.run( 5.0f, BeastHuntCommand{}, [&encounter]()
    { return encounter.getTurfWars() == 1; } );
    SW_EXPECT_EQUAL( 1, encounter.getTurfWars() );
    SW_EXPECT_EQUAL( 1900.0f, encounter.getQuarryHealth().getHealth() );
    SW_EXPECT_FALSE( encounter.isRivalPresent() );
}

SW_TEST_CASE( BeastHuntEncounterTest, ArmorSetMealAndPartySizeChangeTheNumbers )
{
    Hunt           hunt;
    BeastHuntBuild build;
    build._loadout = 1;
    build._meal    = 1;
    build._allies  = 3;
    SW_REQUIRE_TRUE( hunt.open( build ) );
    const BeastHuntEncounter& encounter = hunt._encounter;
    SW_EXPECT_EQUAL( 4, encounter.getMembers() );
    SW_EXPECT_EQUAL( 5000.0f, encounter.getQuarryHealth().getHealth() );
    SW_EXPECT_EQUAL( 125.0f, encounter.getHunterHealth().getHealth() );
    SW_EXPECT_TRUE( encounter.getEffects()._attack > 0.19f && encounter.getEffects()._attack < 0.21f );
}

SW_TEST_CASE( BeastHuntEncounterTest, FaintingPastTheLimitFailsTheHunt )
{
    Hunt hunt;
    SW_REQUIRE_TRUE( hunt.open( BeastHuntBuild{}, "", 0, 500.0f ) );
    BeastHuntEncounter& encounter = hunt._encounter;
    hunt.run( 10.0f, BeastHuntCommand{}, [&encounter]()
    { return encounter.getStage() == BeastHuntStage::Failed; } );
    SW_EXPECT_TRUE( encounter.getStage() == BeastHuntStage::Failed );
    SW_EXPECT_EQUAL( 1, encounter.getFaints() );
}

SW_TEST_CASE( BeastHuntEncounterTest, FocusStrikeBurstsTheWoundAndYieldsItsMaterial )
{
    Hunt hunt;
    SW_REQUIRE_TRUE( hunt.open( BeastHuntBuild{} ) );
    BeastHuntEncounter& encounter = hunt._encounter;
    encounter.setPacified( true );
    encounter.placeHunter( HitZone::Front );
    BeastHuntCommand attack;
    attack._bAttack = true;
    hunt.run( 5.0f, attack, [&encounter]()
    { return encounter.countOpenWound() == 1; } );
    SW_REQUIRE_TRUE( encounter.countOpenWound() == 1 );
    SW_EXPECT_EQUAL( 0, encounter.getWoundBursts() );

    attack._bFocus = true;
    hunt.run( 2.0f, attack, [&encounter]()
    { return encounter.getWoundBursts() == 1; } );
    SW_EXPECT_EQUAL( 1, encounter.getWoundBursts() );
    SW_EXPECT_EQUAL( 0, encounter.countOpenWound() );
    SW_REQUIRE_TRUE( encounter.getHaul().size() == 1 );
    SW_EXPECT_TRUE( encounter.getHaul().front() == hashed_string( "fang" ) );
}

SW_TEST_CASE( BeastHuntEncounterTest, HarshSeasonHitsHarder )
{
    Hunt           hunt;
    BeastHuntBuild build;
    build._season = 1;
    SW_REQUIRE_TRUE( hunt.open( build ) );
    BeastHuntEncounter& encounter = hunt._encounter;
    hunt.run( 10.0f, BeastHuntCommand{}, [&encounter]()
    { return encounter.getHunterHealth().getHealth() < 100.0f; } );
    SW_EXPECT_EQUAL( 70.0f, encounter.getHunterHealth().getHealth() );
}

SW_TEST_CASE( BeastHuntEncounterTest, TimedMealWearsOffDuringTheHunt )
{
    Hunt           hunt;
    BeastHuntBuild build;
    build._meal = 2;
    SW_REQUIRE_TRUE( hunt.open( build ) );
    BeastHuntEncounter& encounter = hunt._encounter;
    encounter.setPacified( true );
    SW_EXPECT_TRUE( encounter.getEffects()._attack > 0.19f );
    hunt.wait( 2.0f );
    SW_EXPECT_FALSE( encounter.isMealActive() );
    SW_EXPECT_EQUAL( 0.0f, encounter.getEffects()._attack );
    SW_EXPECT_TRUE( encounter.getMealTimeLeft() == Duration{} );
}

SW_TEST_CASE( BeastHuntEncounterTest, CampCooksFromThePantryAndMovesToTheNextSeason )
{
    Hunt hunt;
    SW_REQUIRE_TRUE( hunt.open( BeastHuntBuild{} ) );
    const BeastHuntMealDef& timedMeal = hunt._catalog.getMeals()[2];
    BeastHuntCamp           camp;
    camp.reset( hunt._catalog );
    SW_EXPECT_FALSE( camp.isMealReady( timedMeal ) );
    SW_REQUIRE_TRUE( camp.cook( timedMeal ) );
    SW_EXPECT_TRUE( camp.isMealReady( timedMeal ) );
    SW_EXPECT_EQUAL( 1, camp.getPantry().getItemCount( hashed_string( "meat" ) ) );
    SW_EXPECT_FALSE( camp.cook( timedMeal ) );

    BeastHuntCamp restored;
    SW_REQUIRE_TRUE( restored.fromText( camp.toText() ) );
    SW_EXPECT_TRUE( restored.isMealReady( timedMeal ) );
    SW_EXPECT_TRUE( restored.findMealTime( timedMeal ) == Duration::fromSeconds( 1 ) );
    SW_EXPECT_FALSE( restored.fromText( "hunts=1\nwhat=2\n" ) );
    SW_EXPECT_FALSE( restored.fromText( "meal=jerky\n" ) );

    const vector<hashed_string> haul{ hashed_string( "hide" ) };
    restored.settleHunt( hunt._catalog, hunt._loot, timedMeal, Duration{}, haul, true, 7 );
    SW_EXPECT_EQUAL( 1, restored.getHuntCount() );
    SW_EXPECT_EQUAL( 1, restored.findSeasonIndex( hunt._catalog ) );
    SW_EXPECT_EQUAL( 1, restored.getPantry().getItemCount( hashed_string( "hide" ) ) );
    SW_EXPECT_EQUAL( 1, restored.getPantry().getItemCount( hashed_string( "herb" ) ) );
    SW_EXPECT_FALSE( restored.isMealReady( timedMeal ) );
}

SW_TEST_FILE_END()
