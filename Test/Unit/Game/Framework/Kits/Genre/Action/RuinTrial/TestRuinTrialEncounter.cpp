#include "pch.h"

#include "Core/Container/string.h"
#include "Core/String/StringBuilder.h"

#include "Game/Framework/Kits/Genre/Action/RuinTrial/RuinTrialCatalog.h"
#include "Game/Framework/Kits/Genre/Action/RuinTrial/RuinTrialEncounter.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestRuinTrialEncounter )

using namespace sw;

namespace
{
    constexpr float32 kStep = 1.0f / 60.0f;

    /** @brief 장비 둘(가벼움 · 무거움), 일기토 상대와 곁의 적, 침입자, 거인 하나인 작은 판입니다. */
    string makeRuinXML()
    {
        StringBuilder<constant::buffer::kMax4096> xml;
        xml.append( R"(<RuinTrialCatalog capacity="60" maxDeaths="3" revives="1">
            <Load id="light" maxRatio="0.3" rollDistance="5" rollTime="0.5" invulnerable="0.4"/>
            <Load id="heavy" maxRatio="1" rollDistance="2" rollTime="0.7" invulnerable="0.1"/>
            <Gear id="light" weight="12" damage="20" reach="2.5"/>
            <Gear id="heavy" weight="50" damage="40" reach="3"/>
            <Stance id="wind" strongAgainst="spear"/>
            <Foe id="duelist" kind="sword" x="0" z="14" duelist="true" aggroRange="5"/>
            <Foe id="spear" kind="spear" x="0" z="17" aggroRange="5"/>
            <Foe id="intruder" kind="sword" x="20" z="-10" invader="true"/>
            <Phrase id="beware" text="beware"/>
            <Word id="giant" text="giant"/>
            <Boss kind="brute" x="30" z="0" reach="4" aggroRange="10" invasionRatio="0.5"><Health maxHealth="900" poiseMax="200"/></Boss>
            <Transform focusCost="40" duration="8"/>
            <Clone focusCost="40" duration="5" count="2"/>
            <Immobilize focusCost="30" duration="5" breakDamage="30"/>
            <Summon x="4" z="-4" interval="0.5"/>
            <Defense guardChip="0.2"><Parry><Window grade="Perfect" early="0.2" late="0.05"/></Parry></Defense>
            <Stamina max="100" regenRate="30"/>
        </RuinTrialCatalog>)" );
        return xml.toString();
    }

    struct Trial
    {
        RuinTrialCatalog   _catalog;
        RuinTrialEncounter _encounter;

        [[nodiscard]] bool open( int32 gearIndex = 0 )
        {
            const string xml = makeRuinXML();
            if ( _catalog.loadFromDetachedText( xml.c_str(), "RuinTrialTest" ) == false )
                return false;
            return _encounter.start( _catalog, gearIndex, 7 );
        }

        void step( const RuinTrialCommand& command ) { _encounter.update( GameSeconds{ kStep }, command ); }

        /** @brief 같은 명령으로 @p seconds 동안, 또는 @p stop 이 참이 될 때까지 돌립니다. */
        template <typename TStop>
        void run( float32 seconds, const RuinTrialCommand& command, TStop&& stop )
        {
            const int32 steps = static_cast<int32>( seconds / kStep );
            for ( int32 index = 0; index < steps && stop() == false; ++index )
            {
                step( command );
            }
        }

        void wait( float32 seconds )
        {
            run( seconds, RuinTrialCommand{}, []()
            { return false; } );
        }
    };
} // namespace

SW_TEST_CASE( RuinTrialEncounterTest, HeavierGearRollsShorter )
{
    float32 arrDistance[2]{};
    for ( int32 gear = 0; gear < 2; ++gear )
    {
        Trial trial;
        SW_REQUIRE_TRUE( trial.open( gear ) );
        RuinTrialCommand roll;
        roll._bRoll = true;
        roll._move  = float2{ 1.0f, 0.0f };
        trial.step( roll );
        trial.wait( 1.0f );
        arrDistance[gear] = trial._encounter.getPosition()._x;
        SW_EXPECT_EQUAL( 1, trial._encounter.getStats()._rolls );
    }
    SW_EXPECT_TRUE( arrDistance[0] > 4.5f );
    SW_EXPECT_TRUE( arrDistance[1] < 2.5f );
}

SW_TEST_CASE( RuinTrialEncounterTest, ReviveThenDeathLeavesAStainThatCanBeRecovered )
{
    Trial trial;
    SW_REQUIRE_TRUE( trial.open() );
    RuinTrialEncounter& encounter = trial._encounter;
    encounter.setPacified( true );
    encounter.placePlayer( float2{ 8.0f, 2.0f } );
    encounter.hurtPlayer( 500.0f );
    SW_EXPECT_EQUAL( 1, encounter.getStats()._revives );
    SW_EXPECT_EQUAL( 0, encounter.getStats()._deaths );

    trial.wait( 2.5f );
    encounter.hurtPlayer( 500.0f );
    SW_EXPECT_EQUAL( 1, encounter.getStats()._deaths );
    SW_REQUIRE_TRUE( encounter.hasStain() );
    SW_EXPECT_TRUE( encounter.getPosition()._x < 1.0f );

    encounter.placePlayer( encounter.getStainPosition() );
    trial.step( RuinTrialCommand{} );
    SW_EXPECT_TRUE( encounter.hasStain() == false );
    SW_EXPECT_EQUAL( 1, encounter.getStats()._recoveries );
}

SW_TEST_CASE( RuinTrialEncounterTest, StandoffStrikeKillsTheDuelistAndScaresItsNeighbours )
{
    Trial trial;
    SW_REQUIRE_TRUE( trial.open() );
    RuinTrialEncounter& encounter = trial._encounter;
    encounter.setPacified( true );
    encounter.placeByFoe( 0 );

    RuinTrialCommand standoff;
    standoff._bStandoff = true;
    trial.step( standoff );
    SW_REQUIRE_TRUE( encounter.getCue() == RuinTrialCue::Ready );
    trial.run( 20.0f, RuinTrialCommand{}, [&encounter]()
    { return encounter.getCue() == RuinTrialCue::Strike; } );
    SW_REQUIRE_TRUE( encounter.getCue() == RuinTrialCue::Strike );
    trial.step( standoff );

    SW_EXPECT_EQUAL( 1, encounter.getStats()._standoffWins );
    SW_EXPECT_EQUAL( 1, encounter.getStats()._kills );
    SW_EXPECT_EQUAL( 1, encounter.getStats()._terrified );
}

SW_TEST_CASE( RuinTrialEncounterTest, ArtsSpendFocusAndDamageBreaksTheImmobilize )
{
    Trial trial;
    SW_REQUIRE_TRUE( trial.open() );
    RuinTrialEncounter& encounter = trial._encounter;
    encounter.setPacified( true );
    encounter.placeByBoss( false );

    encounter.fillFocus();
    RuinTrialCommand arts;
    arts._bTransform = true;
    arts._bClone     = true;
    trial.step( arts );
    SW_EXPECT_TRUE( encounter.isTransformed() );
    SW_EXPECT_EQUAL( 2, encounter.countClones() );

    encounter.fillFocus();
    RuinTrialCommand immobilize;
    immobilize._bImmobilize = true;
    trial.step( immobilize );
    SW_REQUIRE_TRUE( encounter.isBossImmobilized() );

    RuinTrialCommand attack;
    attack._bAttack = true;
    trial.run( 3.0f, attack, [&encounter]()
    { return encounter.isBossImmobilized() == false; } );
    SW_EXPECT_TRUE( encounter.isBossImmobilized() == false );
}

SW_TEST_CASE( RuinTrialEncounterTest, InvaderArrivesAndTheGiantCanBeClimbedAndFelled )
{
    Trial trial;
    SW_REQUIRE_TRUE( trial.open() );
    RuinTrialEncounter& encounter = trial._encounter;
    encounter.setPacified( true );
    encounter.weakenBoss( 0.4f );
    trial.step( RuinTrialCommand{} );
    SW_EXPECT_EQUAL( 1, encounter.getStats()._invasions );

    encounter.placeByBoss( true );
    RuinTrialCommand interact;
    interact._bInteract = true;
    trial.step( interact );
    SW_REQUIRE_TRUE( encounter.isClimbing() );

    encounter.weakenBoss( 0.01f );
    RuinTrialCommand attack;
    attack._bAttack = true;
    trial.run( 5.0f, attack, [&encounter]()
    { return encounter.getPhase() == RuinTrialPhase::Cleared; } );
    SW_EXPECT_TRUE( encounter.getPhase() == RuinTrialPhase::Cleared );
}

SW_TEST_CASE( RuinTrialEncounterTest, MessagesKeepOnlyTheNewestAndMountBlocksRolling )
{
    Trial trial;
    SW_REQUIRE_TRUE( trial.open() );
    RuinTrialEncounter& encounter = trial._encounter;
    encounter.setPacified( true );

    RuinTrialCommand message;
    message._bMessage = true;
    for ( int32 index = 0; index < 5; ++index )
    {
        trial.step( message );
    }
    SW_EXPECT_EQUAL( 3, static_cast<int32>( encounter.getMessages().size() ) );

    RuinTrialCommand mount;
    mount._bMount = true;
    trial.step( mount );
    SW_REQUIRE_TRUE( encounter.isMounted() );
    RuinTrialCommand roll;
    roll._bRoll = true;
    trial.step( roll );
    SW_EXPECT_EQUAL( 0, encounter.getStats()._rolls );
}

SW_TEST_CASE( RuinTrialEncounterTest, SummonedAllyFightsAgainAfterAStandoff )
{
    Trial trial;
    SW_REQUIRE_TRUE( trial.open() );
    RuinTrialEncounter& encounter = trial._encounter;
    encounter.setPacified( true );
    encounter.placePlayer( float2{ 4.0f, -4.0f } );
    RuinTrialCommand interact;
    interact._bInteract = true;
    trial.step( interact );
    SW_REQUIRE_TRUE( encounter.getStats()._summons == 1 );

    encounter.placeByFoe( 0 );
    RuinTrialCommand standoff;
    standoff._bStandoff = true;
    trial.step( standoff );
    trial.run( 20.0f, RuinTrialCommand{}, [&encounter]()
    { return encounter.getCue() == RuinTrialCue::Strike; } );
    trial.step( standoff );
    SW_REQUIRE_TRUE( encounter.getStats()._standoffWins == 1 );

    encounter.placeByBoss( false );
    const float32 before = encounter.getBossHealth().getHealth();
    trial.wait( 2.0f );
    SW_EXPECT_TRUE( encounter.getBossHealth().getHealth() < before );
}

SW_TEST_CASE( RuinTrialEncounterTest, StandoffSheathesASwingAlreadyStarted )
{
    Trial trial;
    SW_REQUIRE_TRUE( trial.open() );
    RuinTrialEncounter& encounter = trial._encounter;
    encounter.setPacified( true );
    encounter.placeByFoe( 0 );

    RuinTrialCommand attack;
    attack._bAttack = true;
    trial.step( attack );
    RuinTrialCommand standoff;
    standoff._bStandoff = true;
    trial.step( standoff );
    SW_REQUIRE_TRUE( encounter.getCue() == RuinTrialCue::Ready );
    const float32 before = encounter.getFoes()[0]._health.getHealth();
    trial.wait( 0.5f );
    SW_EXPECT_EQUAL( before, encounter.getFoes()[0]._health.getHealth() );
}

SW_TEST_CASE( RuinTrialEncounterTest, FallingCutsTheRollAndTheSwing )
{
    // 첫 번째는 그 자리의 회생, 두 번째는 말뚝에서 되살아나기다
    for ( int32 falls = 1; falls <= 2; ++falls )
    {
        Trial trial;
        SW_REQUIRE_TRUE( trial.open( 1 ) ); // 무거운 장비는 구르기 무적(0.1초)이 구르기(0.7초)보다 짧다
        RuinTrialEncounter& encounter = trial._encounter;
        encounter.setPacified( true );
        if ( falls == 2 )
        {
            encounter.hurtPlayer( 500.0f );
            trial.wait( 2.5f );
        }
        encounter.placePlayer( float2{ 0.0f, -6.0f } );
        RuinTrialCommand roll;
        roll._bRoll = true;
        roll._move  = float2{ 1.0f, 0.0f };
        trial.step( roll );
        trial.wait( 0.3f );
        encounter.hurtPlayer( 500.0f );
        SW_REQUIRE_EQUAL( falls, encounter.getStats()._revives + encounter.getStats()._deaths );
        const float2 risen = encounter.getPosition();
        trial.wait( 0.5f );
        SW_EXPECT_EQUAL( risen._x, encounter.getPosition()._x );
    }
}

SW_TEST_CASE( RuinTrialEncounterTest, OnlyAMovingMountedSwingCharges )
{
    float32 arrDamage[2]{};
    for ( int32 index = 0; index < 2; ++index )
    {
        Trial trial;
        SW_REQUIRE_TRUE( trial.open() );
        RuinTrialEncounter& encounter = trial._encounter;
        encounter.setPacified( true );
        encounter.placeByBoss( false );
        RuinTrialCommand mount;
        mount._bMount = true;
        trial.step( mount );
        RuinTrialCommand attack;
        attack._bAttack = true;
        attack._move    = float2{ 0.0f, static_cast<float32>( index ) };
        const float32 before = encounter.getBossHealth().getHealth();
        trial.step( attack );
        trial.wait( 1.0f );
        arrDamage[index] = before - encounter.getBossHealth().getHealth();
    }
    SW_EXPECT_TRUE( arrDamage[0] > 0.0f );
    SW_EXPECT_TRUE( arrDamage[1] > arrDamage[0] );
}

SW_TEST_CASE( RuinTrialEncounterTest, RebindKeepsTheSpentStamina )
{
    Trial trial;
    SW_REQUIRE_TRUE( trial.open() );
    RuinTrialEncounter& encounter = trial._encounter;
    RuinTrialCommand    roll;
    roll._bRoll = true;
    trial.step( roll );
    const float32 spent = encounter.getStamina().getValue();
    SW_REQUIRE_TRUE( encounter.bind( trial._catalog ) );
    SW_EXPECT_TRUE( encounter.getStamina().getValue() == spent );
}

SW_TEST_FILE_END()
