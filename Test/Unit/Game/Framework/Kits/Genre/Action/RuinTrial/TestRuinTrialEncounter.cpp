#include "pch.h"

#include "Core/Container/string.h"
#include "Core/String/StringBuilder.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Action/RuinTrial/Component/RuinTrialGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Action/RuinTrial/RuinTrialCatalog.h"
#include "Game/Framework/Kits/Genre/Action/RuinTrial/RuinTrialEncounter.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/RecordingSoundPlayer.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestRuinTrialEncounter )

using namespace sw;

namespace
{
    /** @struct RuinTrialGameModeComponentTestAccess @brief `RuinTrialGameModeComponent` 의 비공개 값을 테스트에 엽니다. */
    struct RuinTrialGameModeComponentTestAccess
    {
        static constexpr const utf8* kEncounterField = "_encounter";

        static void hurtPlayer( RuinTrialGameModeComponent& self, int32 damage )
        {
            if ( self.isEncounterOpen() )
                test::ReflectedFieldRead::edit<RuinTrialEncounter>( self, kEncounterField ).hurtPlayer( static_cast<float32>( damage ) );
        }
    };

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
            <Foe id="duelist" type="sword" x="0" z="14" duelist="true" aggroRange="5"/>
            <Foe id="spear" type="spear" x="0" z="17" aggroRange="5" damage="15" reach="3" attacks="StepIn"/>
            <Foe id="intruder" type="sword" x="20" z="-10" invader="true"/>
            <Phrase id="beware" text="beware"/>
            <Word id="giant" text="giant"/>
            <Boss type="brute" x="30" z="0" reach="4" aggroRange="10" invasionRatio="0.5" attacks="None Jump"><Health maxHealth="900" poiseMax="200"/></Boss>
            <Transform focusCost="40" duration="8"/>
            <Clone focusCost="40" duration="5" count="2"/>
            <Immobilize focusCost="30" duration="5" breakDamage="30"/>
            <Summon x="4" z="-4" interval="0.5"/>
            <Defense guardChip="0.2" riposteMultiplier="2" riposteTime="1" counterPoise="80"><Parry><Window grade="Perfect" early="0.2" late="0.05"/></Parry></Defense>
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

    /** @brief 카탈로그와 필수 소리 칸을 채운 디렉터입니다. 테스트 본문이 범위를 `ScopedGameScope` 로 겁니다. */
    struct TrialGameMode
    {
        RuinTrialCatalog            _catalog;
        RecordingSoundPlayer        _soundPlayer{};
        SubsystemCollection         _scope;
        GameObjectManager           _manager;
        RuinTrialGameModeComponent* _pGameMode{ nullptr };

        [[nodiscard]] bool initialize()
        {
            const string xml = makeRuinXML();
            if ( _catalog.loadFromDetachedText( xml.c_str(), "RuinTrialTest" ) == false )
                return false;
            if ( _scope.registerBorrowed<ISoundPlayer>( &_soundPlayer ) == false || _scope.registerBorrowed<const RuinTrialCatalog>( &_catalog ) == false )
                return false;
            _pGameMode = _manager.createGameObject( hashed_string( "Director" ) )->addComponent<RuinTrialGameModeComponent>();
            return _pGameMode != nullptr && XMLSerializer::deserialize( _pGameMode, *RuinTrialGameModeComponent::StaticType(), R"(<RuinTrialGameModeComponent _chooseSound="Choose" _hitSound="Hit" _hurtSound="Hurt"/>)" ).isRead();
        }

        void restore( const Archive& state ) { ComponentStateCodec::restoreComponent( *_pGameMode, vector<uint8>( state.getData(), state.getData() + state.getSize() ) ); }
    };
} // namespace

// 겹친 id 의 <Load> 는 maxRatio 가 커도 읽기 오류다.
SW_TEST_CASE( RuinTrialEncounterTest, RepeatedLoadRowIsRejected )
{
    string       xml    = makeRuinXML();
    const size_t insert = xml.find( "<Gear " );
    SW_REQUIRE_TRUE( insert != string::npos );
    xml.insert( insert, R"(<Load id="light" maxRatio="2"/>)" );

    RuinTrialCatalog catalog;
    SW_EXPECT_LOG( "GameDataXML.DuplicateID" );
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( xml.c_str(), "RuinTrialTest" ) );
}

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
        attack._bAttack      = true;
        attack._move         = float2{ 0.0f, static_cast<float32>( index ) };
        const float32 before = encounter.getBossHealth().getHealth();
        trial.step( attack );
        trial.wait( 1.0f );
        arrDamage[index] = before - encounter.getBossHealth().getHealth();
    }
    SW_EXPECT_NEAR( 24.0f, arrDamage[0], 0.01f ); // 20 × 말 위 1.2
    SW_EXPECT_NEAR( 36.0f, arrDamage[1], 0.01f ); // 거기에 돌진 1.5
}

/** @brief [RuinTrialEncounterTest] 상성이 아닌 적은 두 타(강인도 15 + 15), 상성인 적은 한 타(15 × 2)에 붕괴하고, 붕괴한 적에게 준 타가 치명타다 */
SW_TEST_CASE( RuinTrialEncounterTest, StanceBreaksItsFavouredFoeOneHitSooner )
{
    const struct
    {
        int32 _foe;
        int32 _breakHits;
    } arrCase[] = {
        {0, 2}, // 칼 — 바람 자세의 상성은 창이다
        {1, 1}
    };
    for ( const auto& testCase : arrCase )
    {
        Trial trial;
        SW_REQUIRE_TRUE( trial.open() );
        RuinTrialEncounter& encounter = trial._encounter;
        encounter.setPacified( true );
        encounter.placeByFoe( testCase._foe );
        RuinTrialCommand attack;
        attack._bAttack = true;
        for ( int32 hit = 0; hit < testCase._breakHits; ++hit )
        {
            trial.step( attack );
            trial.wait( 0.6f ); // 휘두르기 0.2 + 굳기 0.3. 붕괴는 1 초를 간다
        }
        SW_EXPECT_EQUAL( 0, encounter.getStats()._criticals );
        trial.step( attack );
        trial.wait( 0.6f );
        SW_EXPECT_EQUAL( 1, encounter.getStats()._criticals );
        // 체력 60: 칼은 20 + 20 + 40 으로 쓰러지고, 창은 20 + 40 으로 쓰러진다
        SW_EXPECT_EQUAL( 1, encounter.getStats()._kills );
    }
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

/** @brief [RuinTrialEncounterTest] 거인의 쓸기는 뛰어 있으면 되받고 막으면 그대로 맞는다. 되받힌 거인은 강인도가 깎이고 다음 공격은 평범한 차례로 돌아간다 */
SW_TEST_CASE( RuinTrialEncounterTest, JumpAnswersTheSweepButGuardDoesNot )
{
    for ( const bool bJump : { true, false } )
    {
        Trial trial;
        SW_REQUIRE_TRUE( trial.open() );
        RuinTrialEncounter& encounter = trial._encounter;
        encounter.placeByBoss( false );
        // 첫 공격은 평범하다(차례 `None Jump`). 맞고 나면 쓸기 차례다
        SW_EXPECT_TRUE( encounter.findCounterMove() == CounterMove::None );
        trial.run( 10.0f, RuinTrialCommand{}, [&encounter]()
        { return encounter.getPlayerHealth().getHealthRatio() < 1.0f; } );
        trial.run( 10.0f, RuinTrialCommand{}, [&encounter]()
        { return encounter.findCounterMove() == CounterMove::Jump && encounter.getBossWindup() <= 0.25f; } );
        SW_REQUIRE_TRUE( encounter.findCounterMove() == CounterMove::Jump );

        const float32    health = encounter.getPlayerHealth().getHealth();
        const float32    poise  = encounter.getBossHealth().getPoise();
        RuinTrialCommand answer;
        answer._bJump      = bJump;
        answer._bGuardHeld = bJump == false;
        trial.step( answer );
        trial.run( 1.0f, answer, [&encounter]()
        { return encounter.isBossWindingUp() == false; } );
        SW_EXPECT_EQUAL( bJump ? 1 : 0, encounter.getStats()._counters );
        SW_EXPECT_EQUAL( bJump, encounter.getPlayerHealth().getHealth() == health );
        SW_EXPECT_EQUAL( bJump, encounter.getBossHealth().getPoise() < poise );
    }
}

/** @brief [RuinTrialEncounterTest] 찌르기는 공격자 쪽으로 구를 때만 되받는다. 뒤로 구르면 무적으로 흘릴 뿐이다 */
SW_TEST_CASE( RuinTrialEncounterTest, OnlyARollTowardTheThrustCountersIt )
{
    for ( const float32 side : { 1.0f, -1.0f } )
    {
        Trial trial;
        SW_REQUIRE_TRUE( trial.open() );
        RuinTrialEncounter& encounter = trial._encounter;
        encounter.placeByFoe( 1 ); // 창병의 -x 쪽
        trial.run( 10.0f, RuinTrialCommand{}, [&encounter]()
        { return encounter.findCounterMove() == CounterMove::StepIn; } );
        SW_REQUIRE_TRUE( encounter.findCounterMove() == CounterMove::StepIn );
        const vector<RuinTrialFoeState>& listFoe = encounter.getFoes();
        trial.run( 1.0f, RuinTrialCommand{}, [&listFoe]()
        { return listFoe[1]._windup.getRemaining() <= 0.1f; } );
        RuinTrialCommand roll;
        roll._bRoll = true;
        roll._move  = ( listFoe[1]._position - encounter.getPosition() ).normalized() * side;
        trial.step( roll );
        trial.run( 0.3f, RuinTrialCommand{}, [&listFoe]()
        { return listFoe[1]._windup.isActive() == false; } );
        SW_EXPECT_EQUAL( side > 0.0f ? 1 : 0, encounter.getStats()._counters );
    }
}

/** @brief [RuinTrialGameModeTest] 출발해야 시련이 열리고, 열린 시련과 고른 장비는 상태를 거쳐 새 디렉터로 이어진다 */
SW_TEST_CASE( RuinTrialGameModeTest, DepartOpensTheTrialAndItSurvivesARoundTrip )
{
    TrialGameMode source;
    SW_REQUIRE_TRUE( source.initialize() );
    game::ScopedGameScope scopedScope( source._scope );
    source._manager.beginPlay();
    SW_REQUIRE_TRUE( source._pGameMode->isPreparing() );
    SW_EXPECT_FALSE( source._pGameMode->isEncounterOpen() );
    source._pGameMode->cycleGear();
    source._pGameMode->depart();
    SW_REQUIRE_TRUE( source._pGameMode->isEncounterOpen() );
    source._pGameMode->cycleGear(); // 출발한 뒤에는 장비를 바꾸지 않는다
    SW_EXPECT_EQUAL( 1, source._pGameMode->getGear() );
    RuinTrialGameModeComponentTestAccess::hurtPlayer( *source._pGameMode, 10 );
    Archive state;
    source._pGameMode->writeState( state );

    TrialGameMode restored;
    SW_REQUIRE_TRUE( restored.initialize() );
    restored._manager.beginPlay();
    restored.restore( state );
    SW_REQUIRE_TRUE( restored._pGameMode->isEncounterOpen() );
    SW_EXPECT_EQUAL( 1, restored._pGameMode->getGear() );
    SW_EXPECT_EQUAL( source._pGameMode->getEncounter().getPlayerHealth().getHealth(), restored._pGameMode->getEncounter().getPlayerHealth().getHealth() );
    restored._manager.endPlay();
    source._manager.endPlay();
}

/** @brief [RuinTrialGameModeTest] 결함: 카탈로그에 없는 장비의 상태를 오류만 적고 읽기 성공으로 돌려줬다. 거절하고 앞 판을 그대로 둔다 */
SW_TEST_CASE( RuinTrialGameModeTest, StateWithUnknownGearIsRefused )
{
    TrialGameMode source;
    SW_REQUIRE_TRUE( source.initialize() );
    game::ScopedGameScope scopedScope( source._scope );
    source._manager.beginPlay();
    sw::test::ReflectedFieldRead::edit<int32>( *source._pGameMode, "_gear" ) = 9;
    Archive state;
    source._pGameMode->writeState( state );

    TrialGameMode restored;
    SW_REQUIRE_TRUE( restored.initialize() );
    restored._manager.beginPlay();
    SW_EXPECT_LOG( "RuinTrial.StateRejected" );
    SW_EXPECT_LOG( "ComponentStateCodec.SavedStateUnreadable" );
    restored.restore( state );
    SW_EXPECT_TRUE( restored._pGameMode->isPreparing() );
    SW_EXPECT_EQUAL( 0, restored._pGameMode->getGear() );
    restored._manager.endPlay();
    source._manager.endPlay();
}

SW_TEST_FILE_END()
