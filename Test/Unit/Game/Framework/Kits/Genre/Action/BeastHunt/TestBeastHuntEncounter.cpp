#include "pch.h"

#include "Core/Container/string.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Kits/Genre/Action/BeastHunt/BeastHuntBoard.h"
#include "Game/Framework/Kits/Genre/Action/BeastHunt/BeastHuntCamp.h"
#include "Game/Framework/Kits/Genre/Action/BeastHunt/BeastHuntCatalog.h"
#include "Game/Framework/Kits/Genre/Action/BeastHunt/BeastHuntEncounter.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/LootCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestBeastHuntEncounter )

using namespace sw;

namespace
{
    /** @struct BeastHuntEncounterTestAccess @brief `BeastHuntEncounter` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct BeastHuntEncounterTestAccess
    {
        static constexpr const utf8* kGetMembers = "getMembers";
        static constexpr const utf8* kFindSharpnessLevel = "findSharpnessLevel";

        static int32 getMembers( const BeastHuntEncounter& self ) { return test::ReflectedMethod<int32()>::call( self, kGetMembers ); }
        static int32 findSharpnessLevel( const BeastHuntEncounter& self ) { return test::ReflectedMethod<int32()>::call( self, kFindSharpnessLevel ); }
    };

    constexpr float32 kStep = 1.0f / 60.0f;

    constexpr const utf8* kLootXML = R"(<LootCatalog>
        <Table id="body" rolls="1"><Entry item="hide" weight="1"/></Table>
        <Table id="tail" rolls="1"><Entry item="tail" weight="1"/></Table>
        <Table id="capture" rolls="1"><Entry item="scale" weight="1"/></Table>
        <Table id="wound" rolls="1"><Entry item="fang" weight="1"/></Table>
        <Table id="gather" rolls="1"><Entry item="herb" weight="1"/></Table>
    </LootCatalog>)";

    /** @brief 괴물 하나짜리 수렵 데이터입니다. @p pRival 은 `<Rival>` 원소, @p pExtra 는 괴물에 더하는 원소, @p pCatalogExtra 는 카탈로그에 더하는 원소입니다(없으면 빈 글). */
    string makeHuntXML( const utf8* pRival, int32 faints, float32 attackDamage, const utf8* pExtra, const utf8* pCatalogExtra )
    {
        StringBuilder<constant::buffer::kMax4096> xml;
        xml.appendFormat( "<BeastHuntCatalog faints=\"%#\" maxAllies=\"3\">", faints );
        xml.append( R"(
            <Weapon id="blade" type="Slash" reach="3">
                <Move id="cut" windup="0.1" recovery="0.1" damage="20"/>
                <Move id="leap" windup="0.1" recovery="0.1" damage="10" mount="20" type="Jump"/>
                <Move id="rend" windup="0.1" recovery="0.1" damage="40" type="Focus"/>
                <Sharpness points="10" scale="1" minHitzone="0.2"/>
                <Sharpness points="10" scale="0.8" minHitzone="1.5"/>
            </Weapon>
            <Weapon id="bow" type="Pierce" reach="12" magazine="2" reserve="4" reload="0.5">
                <Move id="shot" windup="0.1" recovery="0.1" damage="10"/>
            </Weapon>
            <Skill id="attack" effect="Attack" perLevel="2" maxLevel="3" value="0.1"/>
            <Skill id="health" effect="Health" perLevel="2" maxLevel="3" value="25"/>
            <Armor id="cap" set="mire"><Stats attack="1"/></Armor>
            <Armor id="coat" set="mire"><Stats attack="1"/></Armor>
            <Set id="mire"><Bonus count="2"><Stats attack="2"/></Bonus></Set>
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
            <Element id="fire" effect="Burn" threshold="50" thresholdGrowth="20" gaugePerHit="30" ammo="2" duration="1" strength="100"/>
            <Water id="pool" x="-4" z="0" radius="3" table="capture"/>
            <Monster id="beast" speed="3" turnRate="2" startX="8" nestX="0" nestZ="14" fleeBelow="0.3" captureBelow="0.3" nestRegen="100"
                     nestWakeRatio="0.6" mountNeed="30" mountAttacks="3" shakeInterval="2" shakeDamage="20" trapDuration="6"
                     carveTable="body" carveCount="2" captureTable="capture" captureRolls="3" sightRange="4">
                <Health maxHealth="2000" poiseMax="50" poiseBreakDuration="2"/>
                <Strike>
                    <Part name="head" zone="Front" breakHealth="30" woundHealth="30" woundDamageScale="1.5" woundTable="wound"/>
                    <Part name="tail" zone="Back" damageScale="0.8" severHealth="40" carveTable="tail" carveCount="1"/>
                    <Part name="back" zone="High" damageScale="0.5"/>
                </Strike>)" );
        xml.appendFormat( "<Attack id=\"sweep\" damage=\"%#\" reach=\"3\" halfAngle=\"180\" windup=\"0.5\" interval=\"1\"/>", attackDamage );
        xml.append( pRival );
        xml.append( pExtra );
        xml.append( "</Monster>" );
        xml.append( pCatalogExtra );
        xml.append( "</BeastHuntCatalog>" );
        return xml.toString();
    }

    struct Hunt
    {
        BeastHuntCatalog   _catalog;
        LootCatalog        _loot;
        BeastHuntEncounter _encounter;

        [[nodiscard]] bool open( const BeastHuntBuild& build, const utf8* pRival = "", int32 faints = 2, float32 attackDamage = 15.0f, const utf8* pExtra = "", const utf8* pCatalogExtra = "" )
        {
            const string xml = makeHuntXML( pRival, faints, attackDamage, pExtra, pCatalogExtra );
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
            { return _encounter.getMonsterState() == BeastHuntMonsterState::Mounted; } );
        }
    };
} // namespace

// 스킬 id 는 데이터의 것이다. 코드는 effect 로 효과를 고르고, 없는 스킬의 포인트와 effect 없는 스킬은 읽기 오류다.
SW_TEST_CASE( BeastHuntEncounterTest, SkillEffectIsReadFromData )
{
    const auto loadWith = []( const utf8* pExtra )
    {
        BeastHuntCatalog catalog;
        return catalog.loadFromDetachedText( makeHuntXML( "", 2, 15.0f, "", pExtra ).c_str(), "BeastHuntTest" );
    };
    SW_EXPECT_TRUE( loadWith( R"(<Skill id="vigor" effect="Health"/><Meal id="feast"><Stats vigor="2"/></Meal>)" ) );
    SW_EXPECT_LOG( "BeastHunt.UnknownSkill" );
    SW_EXPECT_FALSE( loadWith( R"(<Meal id="typo"><Stats atack="2"/></Meal>)" ) );
    SW_EXPECT_LOG( "BeastHunt.TimedMealHealth" );
    SW_EXPECT_FALSE( loadWith( R"(<Skill id="vigor" effect="Health"/><Meal id="snack" duration="1"><Stats vigor="2"/></Meal>)" ) );
}

// 어느 벌(<Loadout>)로도 채울 수 없는 세트 단계는 읽기 오류다 — 세트 heavy 의 방어구를 입는 벌이 없다.
SW_TEST_CASE( BeastHuntEncounterTest, UnreachableSetBonusIsRejected )
{
    BeastHuntCatalog catalog;
    SW_EXPECT_LOG( "BeastHunt.SetBonusTier" );
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( makeHuntXML( "", 2, 15.0f, "", R"(<Set id="heavy"><Bonus count="1"><Stats attack="1"/></Bonus></Set>)" ).c_str(), "BeastHuntTest" ) );
}

// 같은 인원의 <Party> 가 두 줄이면 뒤 줄은 아무도 읽지 않는다 — 읽기 오류다.
SW_TEST_CASE( BeastHuntEncounterTest, RepeatedPartyRowIsRejected )
{
    BeastHuntCatalog catalog;
    SW_EXPECT_LOG( "BeastHunt.DuplicateParty" );
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( makeHuntXML( "", 2, 15.0f, "", R"(<Party members="2" healthScale="3"/>)" ).c_str(), "BeastHuntTest" ) );
}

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
    { return encounter.getPhase() == BeastHuntPhase::Carve; } );
    SW_REQUIRE_TRUE( encounter.getPhase() == BeastHuntPhase::Carve );
    hunt.run( 1.0f, carve, [&encounter]()
    { return encounter.getPhase() == BeastHuntPhase::Slain; } );
    SW_EXPECT_TRUE( encounter.getPhase() == BeastHuntPhase::Slain );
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
    SW_EXPECT_EQUAL( 1, BeastHuntEncounterTestAccess::findSharpnessLevel( encounter ) );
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
        hunt.step( encounter.makeBotCommand() );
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
    SW_REQUIRE_TRUE( encounter.getMonsterState() == BeastHuntMonsterState::Mounted );
    BeastHuntCommand attack;
    attack._bAttack = true;
    hunt.run( 1.5f, attack, [&encounter]()
    { return encounter.getMonsterState() != BeastHuntMonsterState::Mounted; } );
    SW_EXPECT_TRUE( encounter.getMonsterState() == BeastHuntMonsterState::Fight );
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
    SW_REQUIRE_TRUE( encounter.getMonsterState() == BeastHuntMonsterState::Mounted );
    hunt.wait( 3.0f );
    SW_EXPECT_TRUE( encounter.getMonsterState() == BeastHuntMonsterState::Fight );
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
    SW_REQUIRE_TRUE( encounter.getMonsterState() == BeastHuntMonsterState::Trapped );
    BeastHuntCommand tranq;
    tranq._bTranq = true;
    hunt.step( tranq );
    hunt.step( tranq );
    SW_EXPECT_TRUE( encounter.getPhase() == BeastHuntPhase::Captured );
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
    { return encounter.getMonsterState() == BeastHuntMonsterState::Fight; } );
    SW_EXPECT_TRUE( encounter.getMonsterState() == BeastHuntMonsterState::Fight );
    SW_EXPECT_TRUE( encounter.getMonsterHealth().getHealthRatio() >= 0.6f );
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
    SW_EXPECT_EQUAL( 1900.0f, encounter.getMonsterHealth().getHealth() );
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
    SW_EXPECT_EQUAL( 4, BeastHuntEncounterTestAccess::getMembers( encounter ) );
    SW_EXPECT_EQUAL( 5000.0f, encounter.getMonsterHealth().getHealth() );
    SW_EXPECT_EQUAL( 125.0f, encounter.getHunterHealth().getHealth() );
    SW_EXPECT_TRUE( encounter.getEffects().get( BeastHuntSkillEffect::Attack ) > 0.19f && encounter.getEffects().get( BeastHuntSkillEffect::Attack ) < 0.21f );
}

SW_TEST_CASE( BeastHuntEncounterTest, FaintingPastTheLimitFailsTheHunt )
{
    Hunt hunt;
    SW_REQUIRE_TRUE( hunt.open( BeastHuntBuild{}, "", 0, 500.0f ) );
    BeastHuntEncounter& encounter = hunt._encounter;
    hunt.run( 10.0f, BeastHuntCommand{}, [&encounter]()
    { return encounter.getPhase() == BeastHuntPhase::Failed; } );
    SW_EXPECT_TRUE( encounter.getPhase() == BeastHuntPhase::Failed );
    SW_EXPECT_EQUAL( 1, encounter.getFaints() );
}

SW_TEST_CASE( BeastHuntEncounterTest, SeveredPartDropsAWeaponThatRunsOut )
{
    Hunt hunt;
    SW_REQUIRE_TRUE( hunt.open( BeastHuntBuild{}, "", 2, 15.0f, R"(<Heavy part="tail" damage="50" windup="0.1" recovery="0.1" ammo="2"/>)" ) );
    BeastHuntEncounter& encounter = hunt._encounter;
    encounter.setPacified( true );
    encounter.placeHunter( HitZone::Back );
    BeastHuntCommand attack;
    attack._bAttack = true;
    hunt.run( 5.0f, attack, [&encounter]()
    { return encounter.isHeavyDropped(); } );
    SW_REQUIRE_TRUE( encounter.isHeavyDropped() );
    hunt.wait( 1.0f );

    BeastHuntCommand carve;
    carve._bCarve = true;
    hunt.step( carve );
    SW_EXPECT_EQUAL( 0, encounter.getHeavyAmmo() );
    SW_EXPECT_EQUAL( 1, encounter.getCarveCount() );
    hunt.step( carve );
    SW_EXPECT_EQUAL( 2, encounter.getHeavyAmmo() );
    SW_EXPECT_EQUAL( 1, encounter.getCarveCount() );

    hunt.run( 5.0f, attack, [&encounter]()
    { return encounter.getHeavyAmmo() == 0; } );
    SW_EXPECT_EQUAL( 2, encounter.getHeavyShots() );
    SW_EXPECT_EQUAL( 0, encounter.getHeavyAmmo() );
}

SW_TEST_CASE( BeastHuntEncounterTest, ElementRoundsBuildUpAndTripwiresCatchTheBeast )
{
    Hunt           hunt;
    BeastHuntBuild build;
    build._weapon = 1;
    SW_REQUIRE_TRUE( hunt.open( build ) );
    BeastHuntEncounter& encounter = hunt._encounter;
    encounter.setPacified( true );
    encounter.placeHunter( HitZone::Front );
    BeastHuntCommand element;
    element._bElement = true;
    hunt.step( element );
    SW_EXPECT_EQUAL( 1, encounter.getElement() );
    BeastHuntCommand attack;
    attack._bAttack = true;
    hunt.run( 5.0f, attack, [&encounter]()
    { return encounter.getElementProcs() == 1; } );
    SW_REQUIRE_TRUE( encounter.getElementProcs() == 1 );
    SW_EXPECT_EQUAL( 0, encounter.getElementAmmo() );
    SW_EXPECT_NEAR( 70.0f, encounter.getElementThreshold(), 0.001f ); // 한 번 난 뒤에는 내성이 붙는다
    const float32 burning = encounter.getMonsterHealth().getHealth();
    hunt.wait( 0.5f );
    SW_EXPECT_TRUE( encounter.getMonsterHealth().getHealth() < burning );

    BeastHuntCommand wire;
    wire._bWire = true;
    hunt.step( wire );
    encounter.placeHunter( HitZone::Back );
    hunt.step( wire );
    hunt.wait( 0.1f );
    SW_EXPECT_EQUAL( 1, encounter.getWireTriggers() );
}

SW_TEST_CASE( BeastHuntEncounterTest, ShockLastsLongerOnAWetBeast )
{
    constexpr const utf8* kDry = R"(<Element id="shock" effect="Stun" threshold="30" gaugePerHit="30" ammo="2" duration="1" wetScale="3"/>)";
    constexpr const utf8* kWet = R"(<Element id="shock" effect="Stun" threshold="30" gaugePerHit="30" ammo="2" duration="1" wetScale="3"/>
        <Water id="puddle" x="8" z="0" radius="2"/>)";
    for ( const bool bWet : { false, true } )
    {
        Hunt           hunt;
        BeastHuntBuild build;
        build._weapon = 1;
        SW_REQUIRE_TRUE( hunt.open( build, "", 2, 15.0f, "", bWet ? kWet : kDry ) );
        BeastHuntEncounter& encounter = hunt._encounter;
        encounter.setPacified( true );
        encounter.placeHunter( HitZone::Front );
        BeastHuntCommand element;
        element._bElement = true;
        hunt.step( element );
        hunt.step( BeastHuntCommand{} );
        hunt.step( element );
        SW_REQUIRE_TRUE( encounter.getElement() == 2 );
        BeastHuntCommand attack;
        attack._bAttack = true;
        hunt.run( 5.0f, attack, [&encounter]()
        { return encounter.getElementProcs() == 1; } );
        SW_REQUIRE_TRUE( encounter.getElementProcs() == 1 );
        hunt.wait( 1.5f );
        SW_EXPECT_TRUE( ( encounter.getStunRemaining() > 0.0f ) == bWet );
    }
}

SW_TEST_CASE( BeastHuntEncounterTest, PatrollingBeastIgnoresTheHunterUntilSeen )
{
    Hunt hunt;
    SW_REQUIRE_TRUE( hunt.open( BeastHuntBuild{}, "", 2, 15.0f, R"(<Waypoint x="8" z="6"/><Waypoint x="8" z="0"/>)" ) );
    BeastHuntEncounter& encounter = hunt._encounter;
    BeastHuntCommand    scan;
    scan._bScan = true;
    hunt.step( scan );
    hunt.step( scan ); // 식는 중에는 다시 켜지지 않는다
    SW_EXPECT_EQUAL( 1, encounter.getScanCount() );
    SW_EXPECT_TRUE( encounter.isScanning() );
    hunt.wait( 1.0f );
    SW_EXPECT_TRUE( encounter.isAlerted() == false );
    SW_EXPECT_TRUE( encounter.getMonsterPosition()._y > 0.5f );

    encounter.placeHunter( HitZone::Front );
    hunt.wait( 0.1f );
    SW_EXPECT_TRUE( encounter.isAlerted() );
}

SW_TEST_CASE( BeastHuntEncounterTest, DivingHidesTheHunterAndLootsThePoolOnce )
{
    Hunt hunt;
    SW_REQUIRE_TRUE( hunt.open( BeastHuntBuild{} ) );
    BeastHuntEncounter& encounter = hunt._encounter;
    encounter.setPacified( true );
    BeastHuntCommand walk;
    walk._move = float2{ -1.0f, 0.0f };
    hunt.run( 0.5f, walk, []()
    { return false; } ); // 웅덩이(가운데 -4, 반지름 3) 안으로 2.5 m
    BeastHuntCommand evade;
    evade._bDodge = true;
    hunt.step( evade );
    SW_REQUIRE_TRUE( encounter.isDiving() );
    encounter.setPacified( false );
    BeastHuntCommand carve;
    carve._bCarve = true;
    hunt.step( carve );
    hunt.step( carve );
    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( encounter.getHaul().size() ) );
    hunt.wait( 5.0f );
    SW_EXPECT_TRUE( encounter.getHunterHealth().getHealthRatio() == 1.0f );
    hunt.step( evade );
    SW_EXPECT_TRUE( encounter.isDiving() == false );
}

SW_TEST_CASE( BeastHuntEncounterTest, EvadingAfterAJumpGlidesOnTheShield )
{
    Hunt hunt;
    SW_REQUIRE_TRUE( hunt.open( BeastHuntBuild{} ) );
    BeastHuntEncounter& encounter = hunt._encounter;
    encounter.setPacified( true );
    encounter.placeHunter( HitZone::Back ); // 웅덩이 밖이다
    BeastHuntCommand jump;
    jump._bJump = true;
    hunt.step( jump );
    hunt.wait( 0.12f );
    BeastHuntCommand evade;
    evade._bDodge = true;
    hunt.step( evade );
    SW_EXPECT_TRUE( encounter.isGliding() );
    SW_EXPECT_EQUAL( 1, encounter.getGlideCount() );
    hunt.wait( 2.0f );
    SW_EXPECT_TRUE( encounter.isGliding() == false );
}

SW_TEST_CASE( BeastHuntBoardTest, PiecesMoveStrikeAndScore )
{
    BeastHuntBoardDef def;
    def._size    = 3;
    def._victory = 1;
    def._terrain = "^../.../...";
    BeastHuntPieceDef piece;
    piece._id     = hashed_string( "scout" );
    piece._attack = 2;
    piece._health = 3;
    piece._move   = 1;
    def._listPiece.push_back( piece );
    BeastHuntPlacementDef placement;
    placement._piece = piece._id;
    def._listPlacement.push_back( placement );
    placement._y    = 2;
    placement._side = BeastHuntBoardSide::Beast;
    def._listPlacement.push_back( placement );

    BeastHuntBoard board;
    SW_REQUIRE_TRUE( board.start( def ) );
    board.confirm(); // (0, 0) 의 내 말을 고른다
    SW_REQUIRE_TRUE( board.findSelected().has_value() );
    board.moveCursor( 0, 2 );
    board.confirm(); // 두 칸은 못 간다
    SW_EXPECT_EQUAL( 0, board.getPieces()[0]._y );
    SW_EXPECT_EQUAL( 0, board.getTurnCount() );

    // 높은 곳(+1)에 선 내 말이 (0, 2) 를 칠 거리는 아니다. 차례를 넘기면 상대가 다가와 친다
    board.endTurn();
    SW_EXPECT_EQUAL( 1, board.getTurnCount() );
    SW_EXPECT_EQUAL( 1, board.getPieces()[1]._y );
    SW_EXPECT_EQUAL( 2, board.getPieces()[0]._health ); // 2 - 1(높은 곳) = 1 피해

    board.moveCursor( 0, -2 );
    board.confirm();
    board.confirm(); // 제자리에서 친다: 2 + 1 = 3, 남은 체력 3 을 부순다
    SW_EXPECT_EQUAL( 1, board.getPoints( BeastHuntBoardSide::Hunter ) );
    SW_EXPECT_TRUE( board.getResult() == MatchResult::Win );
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
    for ( const int32 season : { 0, 1 } )
    {
        Hunt           hunt;
        BeastHuntBuild build;
        build._season = season;
        SW_REQUIRE_TRUE( hunt.open( build ) );
        BeastHuntEncounter& encounter = hunt._encounter;
        hunt.run( 10.0f, BeastHuntCommand{}, [&encounter]()
        { return encounter.getHunterHealth().getHealth() < 100.0f; } );
        SW_EXPECT_EQUAL( season == 1 ? 70.0f : 85.0f, encounter.getHunterHealth().getHealth() );
    }
}

SW_TEST_CASE( BeastHuntEncounterTest, TimedMealWearsOffDuringTheHunt )
{
    Hunt           hunt;
    BeastHuntBuild build;
    build._meal = 2;
    SW_REQUIRE_TRUE( hunt.open( build ) );
    BeastHuntEncounter& encounter = hunt._encounter;
    encounter.setPacified( true );
    SW_EXPECT_TRUE( encounter.getEffects().get( BeastHuntSkillEffect::Attack ) > 0.19f );
    hunt.wait( 2.0f );
    SW_EXPECT_FALSE( encounter.isMealActive() );
    SW_EXPECT_EQUAL( 0.0f, encounter.getEffects().get( BeastHuntSkillEffect::Attack ) );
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
    const auto    copyThroughBytes = []( const BeastHuntCamp& source, BeastHuntCamp& outCamp )
    {
        Archive written;
        source.writeState( written );
        Archive reading( written.getData(), written.getSize() );
        return outCamp.readState( reading );
    };
    SW_REQUIRE_TRUE( copyThroughBytes( camp, restored ) );
    SW_EXPECT_TRUE( restored.isMealReady( timedMeal ) );
    SW_EXPECT_TRUE( restored.findMealTime( timedMeal ) == Duration::fromSeconds( 1 ) );
    // 음수 사냥 수와 잘린 바이트는 거절하고 앞 상태를 지킨다
    Archive negative;
    {
        StateIO       io( negative );
        int32         huntCount = -1;
        hashed_string cookedMeal;
        Duration      cookedTime;
        ItemStackList pantry;
        io.header( BeastHuntCamp::kStateFormat );
        io.value( huntCount );
        io.value( cookedMeal );
        io.value( cookedTime );
        io.value( pantry );
    }
    Archive refused( negative.getData(), negative.getSize() );
    SW_EXPECT_FALSE( restored.readState( refused ) );
    Archive truncated( negative.getData(), negative.getSize() / 2 );
    SW_EXPECT_FALSE( restored.readState( truncated ) );
    SW_EXPECT_TRUE( restored.isMealReady( timedMeal ) );

    const vector<hashed_string> listHaul{ hashed_string( "hide" ) };
    restored.settleHunt( hunt._catalog, hunt._loot, timedMeal, Duration{}, listHaul, true, 7 );
    SW_EXPECT_EQUAL( 1, restored.getHuntCount() );
    SW_EXPECT_EQUAL( 1, restored.findSeasonIndex( hunt._catalog ) );
    SW_EXPECT_EQUAL( 1, restored.getPantry().getItemCount( hashed_string( "hide" ) ) );
    SW_EXPECT_EQUAL( 1, restored.getPantry().getItemCount( hashed_string( "herb" ) ) );
    SW_EXPECT_FALSE( restored.isMealReady( timedMeal ) );
}

/** @brief [BeastHuntEncounterTest] 경직이 있는 타격만 괴물을 눕힌다: 칼은 여러 번 맞혀도 못 눕히고, 망치는 경직 게이지(50)를 세 번(20 씩)에 비운다 */
SW_TEST_CASE( BeastHuntEncounterTest, OnlyPoiseDamageTopplesTheBeast )
{
    constexpr const utf8* kBluntWeapon = R"(<Weapon id="maul" type="Blunt" reach="3"><Move id="swing" windup="0.1" recovery="0.1" damage="10" poise="20"/><Sharpness points="50" scale="1" minHitzone="0.2"/></Weapon>)";
    for ( const int32 weapon : { 0, 2 } )
    {
        Hunt           hunt;
        BeastHuntBuild build;
        build._weapon = weapon;
        SW_REQUIRE_TRUE( hunt.open( build, "", 2, 15.0f, "", kBluntWeapon ) );
        BeastHuntEncounter& encounter = hunt._encounter;
        encounter.setPacified( true );
        encounter.placeHunter( HitZone::Front );
        BeastHuntCommand attack;
        attack._bAttack = true;
        hunt.run( 1.5f, attack, [&encounter]()
        { return encounter.getTopples() > 0; } );
        SW_EXPECT_EQUAL( weapon == 2 ? 1 : 0, encounter.getTopples() );
        SW_EXPECT_TRUE( encounter.getMonsterHealth().getHealth() < 2000.0f ); // 둘 다 맞기는 했다
    }
}

/** @brief [BeastHuntEncounterTest] 계절의 배율만큼 경쟁 상대가 일찍 온다 */
SW_TEST_CASE( BeastHuntEncounterTest, PlentifulSeasonBringsTheRivalSooner )
{
    for ( const int32 season : { 0, 2 } )
    {
        Hunt           hunt;
        BeastHuntBuild build;
        build._season = season;
        SW_REQUIRE_TRUE( hunt.open( build, R"(<Rival id="other" delay="2" fightDuration="1" damage="100" speed="1" range="3" startX="14" startZ="0"/>)", 2, 15.0f, "", R"(<Season id="plenty" rivalDelayScale="0.5"/>)" ) );
        BeastHuntEncounter& encounter = hunt._encounter;
        encounter.setPacified( true );
        hunt.wait( 0.9f );
        SW_EXPECT_FALSE( encounter.isRivalPresent() );
        hunt.wait( 0.3f );
        SW_EXPECT_EQUAL( season == 2, encounter.isRivalPresent() );
        hunt.wait( 1.0f );
        SW_EXPECT_TRUE( encounter.isRivalPresent() );
    }
}

SW_TEST_FILE_END()
