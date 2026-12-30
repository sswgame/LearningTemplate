#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/DeterministicRandom32.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/RPG/ClassicJRPG/JRPGBattle.h"
#include "Game/Framework/Kits/Genre/RPG/ClassicJRPG/JRPGCatalog.h"
#include "Game/Framework/Kits/Genre/RPG/ClassicJRPG/JRPGParty.h"
#include "Game/Framework/Runtime/Character/Combat/Damage/ElementChart.h"
#include "Game/Framework/Runtime/Character/Input/TimingJudge.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateIOTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <algorithm>
#include <iterator>

SW_TEST_FILE_BEGIN( TestJRPGRules )
using namespace sw;

namespace
{
    /** @struct JRPGPartyTestAccess @brief `JRPGParty` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct JRPGPartyTestAccess
    {
        static constexpr const utf8* kAddXP = "addXP";
        static constexpr const utf8* kLearnSkillBook = "learnSkillBook";

        static int32 addXP( JRPGParty& self, int32 memberIndex, int64 amount ) { return test::ReflectedMethod<int32( int32, int64 )>::call( self, kAddXP, memberIndex, amount ); }
        static void  learnSkillBook( JRPGParty& self, int32 memberIndex, const hashed_string& manualID ) { test::ReflectedMethod<void( int32, const hashed_string& )>::call( self, kLearnSkillBook, memberIndex, manualID ); }
    };

    /** @struct JRPGBattleTestAccess @brief `JRPGBattle` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct JRPGBattleTestAccess
    {
        static constexpr const utf8* kGetGauge = "getGauge";
        static constexpr const utf8* kComputePhysicalDamage = "computePhysicalDamage";
        static constexpr const utf8* kComputeFleeChance = "computeFleeChance";

        static int32   getGauge( const JRPGBattle& self, int32 memberIndex ) { return test::ReflectedMethod<int32( int32 )>::call( self, kGetGauge, memberIndex ); }
        static int32   computePhysicalDamage( const JRPGBattleRules& settings, int32 attack, int32 defense, DeterministicRandom32& random ) { return test::ReflectedMethod<int32( const JRPGBattleRules&, int32, int32, DeterministicRandom32& )>::callStatic<JRPGBattle>( kComputePhysicalDamage, settings, attack, defense, random ); }
        static float32 computeFleeChance( const JRPGBattle& self ) { return test::ReflectedMethod<float32()>::call( self, kComputeFleeChance ); }
    };
} // namespace

// 클래식 JRPG 키트의 규칙: 전투(피해 공식 · 명령 거절 · 타이밍 · 합동기 · 시전 잠금 · 도망 · 승패 · 내공), 파티(성장 · 전직 · 여관 · 교회 · 장비 · 비급), 걸음 조우, 카탈로그 오류, 상태 바이트의 범위 검사.
// 난수가 끼는 수치는 공식의 범위로 본다(물리 피해 ×0.875..1.125, 주문 ×0.9..1.1). 키트 Game_ClassicJRPG(nogpu).

namespace
{
    // JRPGBattle 의 PROPERTY( RuntimeState ) 칸 이름
    constexpr const utf8* kComboPointsField = "_comboPoints";

    int32 readComboPoints( const sw::JRPGBattle& battle )
    { return sw::test::ReflectedFieldRead::read<int32>( battle, kComboPointsField ); }

    // JRPGRandomEncounter 의 PROPERTY( NoSave ) 칸 이름
    constexpr const utf8* kCounterField = "_counter";

    int32 getStepsSinceEncounter( const sw::JRPGRandomEncounter& walker )
    {
        return sw::test::ReflectedFieldRead::readReference<sw::StepEncounterCounter>( walker, kCounterField ).getStepsSinceEncounter();
    }

    int32 getTotalSteps( const sw::JRPGRandomEncounter& walker )
    {
        return sw::test::ReflectedFieldRead::readReference<sw::StepEncounterCounter>( walker, kCounterField ).getTotalSteps();
    }

    constexpr const utf8* kJRPGXML = R"(<JRPGCatalog currency="Rupee">
  <ExperienceCurve base="100" exponent="0" maxLevel="30"/>
  <Class id="hero" name="Hero" hp="100" mp="10" str="40" agi="50" vit="20" intellect="10" luck="5" attackType="Sword">
    <Growth hp="10" mp="2" str="2" agi="1" vit="2" intellect="2" luck="0"/>
    <Learn level="1" spell="flare"/><Learn level="1" spell="blaze"/><Learn level="1" spell="mend"/><Learn level="3" spell="raise"/>
  </Class>
  <Class id="mage" name="Mage" hp="60" mp="40" str="4" agi="1" vit="4" intellect="100" luck="5" attackType="Blunt"><Growth hp="5" str="2" agi="2" vit="2" intellect="1" luck="1"/><Learn level="1" spell="flare"/></Class>
  <Class id="sage" name="Sage" hp="50" str="5" agi="5" vit="5" intellect="5" luck="5" requires="sagebook"><Growth hp="5" str="2" agi="2" vit="2" intellect="1" luck="1"/></Class>
  <Class id="elder" name="Elder" hp="50" str="5" agi="5" vit="5" intellect="5" luck="5"><Growth hp="5" str="2" agi="2" vit="2" intellect="1" luck="1"/><Require job="mage" level="1"/></Class>
  <Class id="adept" name="Adept" hp="100" mp="20" str="40" agi="60" vit="5" intellect="5" luck="5" attackType="Sword" resourceMax="2" resourceOnAttack="1"><Growth hp="5" str="2" agi="2" vit="2" intellect="1" luck="1"/><Learn level="1" spell="surge"/></Class>
  <Spell id="surge" name="Surge" power="20" damageType="Fire" resource="1" resourceBonus="1"/>
  <Passive id="chase" name="Chase" effect="FollowUp" value="1" cost="3" battles="2" item="charm"/>
  <Passive id="kindle" name="Kindle" effect="BoostStart" value="2" cost="2" battles="1" class="mage"/>
  <Enemy id="shelled" name="Shelled" hp="1000" str="0" agi="1" vit="0" element="Steel" shield="1"/>
  <Spell id="flare" name="Flare" mp="5" power="100" damageType="Fire"/>
  <Spell id="blaze" name="Blaze" mp="5" power="100" damageType="Fire" target="All"/>
  <Spell id="mend" name="Mend" type="Heal" mp="3" power="20"/>
  <Spell id="raise" name="Raise" type="Revive" mp="8"/>
  <Spell id="pine_cut" name="PineCut" manual="pine" inner="20" power="20" damageType="Sword" proficiency="10"/>
  <Spell id="pine_mend" name="PineMend" type="Heal" manual="pine" power="5" proficiency="30"/>
  <Spell id="pine_storm" name="PineStorm" manual="pine" power="50"/>
  <Combo id="eclipse" name="Eclipse" members="hero,mage" points="3" power="40" types="Sun,Moon"/>
  <Manual id="pine" name="Pine"><Stage proficiency="0" technique="pine_cut"/><Stage proficiency="0" technique="pine_mend"/><Stage proficiency="30" technique="pine_storm"/></Manual>
  <Enemy id="slime" name="Slime" hp="1000" str="0" agi="1" vit="0" intellect="0"/>
  <Enemy id="brittle" name="Brittle" hp="1000" str="0" agi="1" vit="0" element="Steel"/>
  <Enemy id="ogre" name="Ogre" hp="1000" str="80" agi="1" vit="0"/>
  <Enemy id="giant" name="Giant" hp="1000" str="400" agi="1" vit="0"/>
  <Enemy id="fencer" name="Fencer" hp="1000" str="80" agi="1" vit="0"><Hit type="Strike" scale="0.5"/><Hit type="Sweep" scale="0.5"/></Enemy>
  <Enemy id="frail" name="Frail" hp="1" str="0" agi="1" vit="0" exp="31" gold="7"/>
  <Enemy id="boss" name="Boss" hp="1000" str="0" agi="1" vit="0" boss="true"/>
  <Enemy id="wyrd" name="Wyrd" hp="1000" str="0" agi="1" vit="0" intellect="0" cast="flare" castTurns="2" castEvery="1" locks="Sword,Fire"/>
  <Area id="field" rate="1" grace="2"><Group enemies="slime,frail" weight="1"/></Area>
  <Area id="quiet" rate="0"><Group enemies="slime"/></Area>
  <Area id="weightless" rate="1"><Group enemies="slime" weight="0"/></Area>
  <Area id="empty" rate="1"/>
  <Area id="cave" stepsMin="3" stepsMax="3"><Group enemies="slime" weight="1"/></Area>
  <Area id="wilds" stepsMin="2" stepsMax="5"><Group enemies="slime" weight="1"/></Area>
</JRPGCatalog>)";

    constexpr const utf8* kChartXML = R"(<ElementChart><Element id="Sword"/><Element id="Steel"/><Rule attack="Sword" defend="Steel" multiplier="1.5"/></ElementChart>)";

    constexpr const utf8* kItemXML = R"(<ItemCatalog>
  <Item id="sagebook" category="Material" maxStack="1" weight="1"/>
  <Item id="charm" category="Armor" slot="Accessory" maxStack="1" weight="1"/>
  <Item id="blade" category="Weapon" slot="Weapon" maxStack="1" weight="1"><Stats attack="12"/></Item>
  <Item id="mail" category="Armor" slot="Armor" maxStack="1" weight="1"><Stats defense="4"/></Item>
  <Item id="sash" category="Armor" slot="Armor" maxStack="1" weight="1"><Stats guardWindow="0.5"/></Item>
</ItemCatalog>)";

    /** @brief 타이밍 입력을 정해 둡니다. 0 이면 판정 창 안, 5 면 창 밖입니다. */
    struct JRPGTestTiming : sw::IJRPGTimingInput
    {
        float32 _attackOffset{ 5.0f };
        float32 _blockOffset{ 5.0f };
        float32 _hitOffset{ 5.0f };
        /** @brief 연속 공격의 첫 타 · 둘째 타를 받는 방법입니다. */
        sw::JRPGDefenseResponse _firstResponse{ sw::JRPGDefenseResponse::Parry };
        sw::JRPGDefenseResponse _secondResponse{ sw::JRPGDefenseResponse::Jump };

        bool tryGetPressOffset( sw::JRPGTimingType type, int32, float32& outOffset ) const override
        {
            outOffset = type == sw::JRPGTimingType::Attack ? _attackOffset : _blockOffset;
            return true;
        }

        bool tryGetHitResponse( int32 hitIndex, sw::JRPGDefenseResponse& outResponse, float32& outOffset ) const override
        {
            outResponse = hitIndex == 0 ? _firstResponse : _secondResponse;
            outOffset   = _hitOffset;
            return true;
        }
    };

    /** @brief 전투 상태를 만듭니다. 초기값은 맞는 상태(적 하나, 멤버 하나)이고 케이스가 칸 하나를 망칩니다. */
    struct JRPGFixtureBattle
    {
        sw::hashed_string   _enemyID{ "slime" };
        sw::hashed_string   _commandID{};
        int32               _lockCount{ 0 };
        int32               _hp{ 500 };
        int32               _castTurnsLeft{ 0 };
        int32               _lockTotal{ 0 };
        int32               _turnsTaken{ 0 };
        int32               _commandCount{ 1 };
        int32               _boostPoint{ 0 };
        int32               _comboPoints{ 0 };
        int32               _round{ 0 };
        int32               _fleeAttempts{ 0 };
        int64               _rewardExp{ 0 };
        int64               _rewardGold{ 0 };
        sw::JRPGCommandType _commandType{ sw::JRPGCommandType::None };
        uint8               _defending{ 0 };
        sw::MatchResult     _result{ sw::MatchResult::Ongoing };

        void write( sw::Archive& written, const sw::JRPGCatalog& catalog, const sw::ElementChart& chart, const sw::TimingJudge& judge, const sw::JRPGBattleRules& settings ) const
        {
            // 깨진 칸을 가진 전투 사본을 리플렉션 칸으로 채워 writeState 로 쓴다. 칸 순서 · 열거 폭을 테스트가 베끼지 않는다(쓰기는 값을 검사하지 않는다)
            sw::JRPGEnemyState enemy;
            enemy._enemyID       = _enemyID;
            enemy._hp            = _hp;
            enemy._castTurnsLeft = _castTurnsLeft;
            enemy._lockTotal     = _lockTotal;
            enemy._turnsTaken    = _turnsTaken;
            for ( int32 lock = 0; lock < _lockCount; ++lock )
            {
                enemy._listLock.push_back( "Sword" );
            }
            sw::JRPGCommand command;
            command._id   = _commandID;
            command._type = _commandType;
            sw::JRPGBattle battle{ catalog, chart, judge, settings, 7 };
            sw::test::ReflectedFieldRead::edit<sw::vector<sw::JRPGEnemyState>>( battle, "_listEnemy" ).push_back( enemy );
            sw::vector<sw::JRPGCommand>& listCommand      = sw::test::ReflectedFieldRead::edit<sw::vector<sw::JRPGCommand>>( battle, "_listCommand" );
            sw::vector<uint8>&           listDefending = sw::test::ReflectedFieldRead::edit<sw::vector<uint8>>( battle, "_listDefending" );
            for ( int32 index = 0; index < _commandCount; ++index )
            {
                listCommand.push_back( command );
                listDefending.push_back( _defending );
            }
            sw::test::ReflectedFieldRead::edit<sw::vector<int32>>( battle, "_listBoostPoint" ).assign( static_cast<size_t>( _commandCount ), _boostPoint );
            sw::test::ReflectedFieldRead::edit<sw::vector<int32>>( battle, "_listGauge" ).assign( static_cast<size_t>( _commandCount ), 0 );
            sw::test::ReflectedFieldRead::edit<sw::vector<int32>>( battle, "_listResource" ).assign( static_cast<size_t>( _commandCount ), 0 );
            sw::test::ReflectedFieldRead::edit<int64>( battle, "_rewardExp" )        = _rewardExp;
            sw::test::ReflectedFieldRead::edit<int64>( battle, "_rewardGold" )       = _rewardGold;
            sw::test::ReflectedFieldRead::edit<int32>( battle, "_comboPoints" )      = _comboPoints;
            sw::test::ReflectedFieldRead::edit<int32>( battle, "_round" )            = _round;
            sw::test::ReflectedFieldRead::edit<int32>( battle, "_fleeAttempts" )     = _fleeAttempts;
            sw::test::ReflectedFieldRead::edit<sw::MatchResult>( battle, "_result" ) = _result;
            battle.writeState( written );
        }
    };

    /** @brief 카탈로그, 파티, 전투 하나입니다. 멤버 0 은 hero(민첩 50 이라 먼저 움직인다)입니다. */
    struct JRPGRulesTest
    {
        sw::JRPGCatalog                 _catalog{};
        sw::ElementChart                _chart{};
        sw::ItemCatalog                 _itemCatalog{};
        sw::Wallet                      _wallet{};
        sw::Inventory                   _inventory{ _itemCatalog, 5 }; ///< 카탈로그는 빌리기만 한다 — 아래 생성자 본문이 읽는다
        sw::TimingJudge                 _judge{};
        JRPGTestTiming                  _timing{};
        sw::JRPGBattleRules             _settings{};
        sw::JRPGParty                   _party{ _catalog, _itemCatalog, _inventory, _wallet }; ///< 카탈로그는 아래 생성자 본문에서 읽는다(빌리기만 하고 그 뒤에 쓴다)
        sw::JRPGBattle                  _battle{ _catalog, _chart, _judge, _settings, 7 };
        sw::vector<sw::JRPGBattleEvent> _listBattleEvent{};
        sw::vector<sw::JRPGPartyEvent>  _listPartyEvent{};

        JRPGRulesTest()
        {
            SW_REQUIRE_TRUE( _catalog.loadFromDetachedText( kJRPGXML, "JRPGTest" ) );
            SW_REQUIRE_TRUE( _itemCatalog.loadFromDetachedText( kItemXML, "JRPGTest" ) );
            SW_REQUIRE_TRUE( _chart.loadFromDetachedText( kChartXML, "JRPGTest" ) );
            sw::TimingWindow window;
            window._grade      = "Good";
            window._earlyWidth = sw::Duration::fromMilliseconds( 100 );
            window._lateWidth  = sw::Duration::fromMilliseconds( 100 );
            sw::vector<sw::TimingWindow> listWindow;
            listWindow.push_back( window );
            _judge.setWindows( listWindow );
        }

        sw::JRPGParty makeParty()
        {
            return sw::JRPGParty{ _catalog, _itemCatalog, _inventory, _wallet };
        }

        /** @brief 지금 설정으로 전투를 처음부터 엽니다(멤버는 앞서 넣어 둡니다). */
        bool startBattle( const sw::hashed_string& enemyID )
        {
            sw::vector<sw::hashed_string> listEnemy;
            listEnemy.push_back( enemyID );
            _battle = sw::JRPGBattle{ _catalog, _chart, _judge, _settings, 7 };
            _battle.setTimingInput( &_timing );
            return _battle.start( _party, listEnemy );
        }

        int32 countBattleEvents( sw::JRPGBattleEvent::Type type )
        {
            _battle.pollEvents( _listBattleEvent );
            return sw::VectorUtil::countBy<&sw::JRPGBattleEvent::_type>( _listBattleEvent, type );
        }

        int32 countPartyEvents( sw::JRPGPartyEvent::Type type )
        {
            _party.pollEvents( _listPartyEvent );
            return sw::VectorUtil::countBy<&sw::JRPGPartyEvent::_type>( _listPartyEvent, type );
        }

        /** @brief 라운드 하나를 돌리고 멤버 0 이 잃은 HP 를 돌려줍니다. */
        int32 resolveAndMeasureHeroLoss()
        {
            const int32 before = _party.getMember( 0 )._hp;
            _battle.resolveRound();
            return before - _party.getMember( 0 )._hp;
        }

        /** @brief 멤버들이 적에게 준 피해 값을 차례로 돌려줍니다. */
        sw::vector<int32> collectMemberDamage()
        {
            _battle.pollEvents( _listBattleEvent );
            sw::vector<int32> listDamage;
            for ( const sw::JRPGBattleEvent& event : _listBattleEvent )
            {
                if ( event._type == sw::JRPGBattleEvent::Type::Damage && event._combatantTeam == sw::kPlayerTeam )
                    listDamage.push_back( event._value );
            }
            return listDamage;
        }

        bool readFixture( const JRPGFixtureBattle& fixture )
        {
            sw::Archive written;
            fixture.write( written, _catalog, _chart, _judge, _settings );
            return sw::StateBytesTestUtil::readFrom( written, _battle );
        }
    };

    /** @brief 전투와 빌려 준 파티 · 지갑 · 가방을 한 판으로 묶습니다. 파티는 전투 밖이라 전투 바이트에 없으므로 결정성 테스트가 함께 싣습니다. */
    struct JRPGBattleRun
    {
        sw::Wallet                   _wallet{};
        sw::optional<sw::Inventory>  _inventory{}; ///< 아이템 카탈로그를 빌려야 만든다 — setup 에서 채운다
        sw::optional<sw::JRPGParty>  _party{};     ///< 파티 · 전투는 기본 생성자가 없다 — 결정성 도우미가 기본 생성하는 이 묶음은 setup 에서 채운다
        sw::optional<sw::JRPGBattle> _battle{};

        /** @brief 지갑 · 파티를 먼저 싣습니다 — 전투 읽기가 연결한 파티의 멤버 수를 본다. */
        SW_DECLARE_STATE_IO( StateReadMode::InPlace )
        {
            io.value( _wallet );
            io.value( *_party );
            io.value( *_battle );
        }
    };
} // namespace

/**
 * @brief [JRPGRulesTest] DQ 식 물리 피해: (공격력 / 2 - 방어력 / 4) × 0.875..1.125, 1 미만이면 0 또는 1
 */
SW_TEST_CASE_F( JRPGRulesTest, PhysicalDamageFormula )
{
    sw::DeterministicRandom32 random;
    random.setSeed( 11 );
    for ( int32 roll = 0; roll < 64; ++roll )
    {
        const int32 normal = JRPGBattleTestAccess::computePhysicalDamage( sw::JRPGBattleRules{}, 40, 0, random );
        SW_EXPECT_TRUE( 17 <= normal && normal <= 22 );
        const int32 weak = JRPGBattleTestAccess::computePhysicalDamage( sw::JRPGBattleRules{}, 1, 100, random );
        SW_EXPECT_TRUE( 0 <= weak && weak <= 1 );
    }
}

/**
 * @brief [JRPGRulesTest] 기본 공격: 범위 밖 대상은 살아 있는 적으로 옮기고, 약점 유형은 ×1.5, 한 타마다 콤보 포인트
 */
SW_TEST_CASE_F( JRPGRulesTest, AttackRetargetsAndUsesWeakness )
{
    SW_REQUIRE_TRUE( _party.addMember( "hero", "Hero", "hero" ) == 0 );
    SW_REQUIRE_TRUE( startBattle( "slime" ) );
    SW_EXPECT_TRUE( _battle.setCommand( 0, sw::JRPGCommand::makeAttack( 9 ) ) );
    _battle.resolveRound();
    SW_EXPECT_EQUAL( 1, _battle.getRound() );
    const int32 dealt = 1000 - _battle.getEnemies()[0]._hp;
    SW_EXPECT_TRUE( 17 <= dealt && dealt <= 22 );
    SW_EXPECT_EQUAL( 1, readComboPoints( _battle ) );

    SW_REQUIRE_TRUE( startBattle( "brittle" ) );
    SW_EXPECT_TRUE( _battle.setCommand( 0, sw::JRPGCommand::makeAttack( 0 ) ) );
    _battle.resolveRound();
    const int32 weakDealt = 1000 - _battle.getEnemies()[0]._hp;
    SW_EXPECT_TRUE( 25 <= weakDealt && weakDealt <= 33 );
}

/**
 * @brief [JRPGRulesTest] 받는 피해: 방어 명령과 타이밍 방어가 각각 절반, 함께면 사분의 일
 */
SW_TEST_CASE_F( JRPGRulesTest, DefendAndTimedBlockReduceDamage )
{
    SW_REQUIRE_TRUE( _party.addMember( "hero", "Hero", "hero" ) == 0 );
    SW_REQUIRE_TRUE( startBattle( "ogre" ) ); // 힘 80, 방어력 10: 38 × 0.875..1.125 = 33..42

    const int32 plain = resolveAndMeasureHeroLoss();
    SW_EXPECT_TRUE( 33 <= plain && plain <= 42 );

    SW_EXPECT_TRUE( _battle.setCommand( 0, sw::JRPGCommand::makeDefend() ) );
    const int32 defended = resolveAndMeasureHeroLoss();
    SW_EXPECT_TRUE( 16 <= defended && defended <= 21 );
    SW_EXPECT_EQUAL( 1, countBattleEvents( sw::JRPGBattleEvent::Type::Defending ) );

    _timing._blockOffset = 0.0f;
    const int32 blocked  = resolveAndMeasureHeroLoss();
    SW_EXPECT_TRUE( 16 <= blocked && blocked <= 21 );
    SW_EXPECT_EQUAL( 1, countBattleEvents( sw::JRPGBattleEvent::Type::TimedBlock ) );

    SW_EXPECT_TRUE( _battle.setCommand( 0, sw::JRPGCommand::makeDefend() ) );
    const int32 both = resolveAndMeasureHeroLoss();
    SW_EXPECT_TRUE( 8 <= both && both <= 10 );
}

/**
 * @brief [JRPGRulesTest] 연속 공격: 타마다 받는다. 치기는 패리 · 회피, 바닥 쓸기는 점프만. 패리 · 점프로 다 받으면 반격하고, 회피가 섞이면 반격은 없다.
 *        회피 창은 패리 창(±0.1)의 1.6 배다.
 */
SW_TEST_CASE_F( JRPGRulesTest, EnemyComboIsAnsweredHitByHit )
{
    SW_REQUIRE_TRUE( _party.addMember( "hero", "Hero", "hero" ) == 0 );
    SW_REQUIRE_TRUE( startBattle( "fencer" ) );

    SW_EXPECT_TRUE( resolveAndMeasureHeroLoss() > 0 ); // 창 밖 — 두 타를 다 맞는다
    SW_EXPECT_EQUAL( 0, countBattleEvents( sw::JRPGBattleEvent::Type::CounterAttack ) );
    _listBattleEvent.clear();

    _timing._hitOffset = 0.0f;
    SW_EXPECT_EQUAL( 0, resolveAndMeasureHeroLoss() );
    SW_EXPECT_EQUAL( 1, countBattleEvents( sw::JRPGBattleEvent::Type::CounterAttack ) );
    SW_EXPECT_EQUAL( 1, sw::VectorUtil::countBy<&sw::JRPGBattleEvent::_type>( _listBattleEvent, sw::JRPGBattleEvent::Type::Parried ) );
    SW_EXPECT_EQUAL( 1, sw::VectorUtil::countBy<&sw::JRPGBattleEvent::_type>( _listBattleEvent, sw::JRPGBattleEvent::Type::Jumped ) );
    SW_EXPECT_TRUE( _battle.getEnemies()[0]._hp < 1000 );
    _listBattleEvent.clear();

    _timing._firstResponse = sw::JRPGDefenseResponse::Dodge;
    _timing._hitOffset     = 0.13f; // 패리 창 밖, 회피 창 안 — 둘째 타의 점프는 창 밖이라 맞는다
    SW_EXPECT_TRUE( resolveAndMeasureHeroLoss() > 0 );
    SW_EXPECT_EQUAL( 1, countBattleEvents( sw::JRPGBattleEvent::Type::Dodged ) );
    SW_EXPECT_EQUAL( 0, sw::VectorUtil::countBy<&sw::JRPGBattleEvent::_type>( _listBattleEvent, sw::JRPGBattleEvent::Type::CounterAttack ) );
    _listBattleEvent.clear();

    _timing._firstResponse  = sw::JRPGDefenseResponse::Jump;  // 치기를 점프로는 받지 못한다
    _timing._secondResponse = sw::JRPGDefenseResponse::Parry; // 바닥 쓸기는 패리할 수 없다
    _timing._hitOffset      = 0.0f;
    SW_EXPECT_TRUE( resolveAndMeasureHeroLoss() > 0 );
    SW_EXPECT_EQUAL( 0, countBattleEvents( sw::JRPGBattleEvent::Type::Parried ) );
}

/** @brief [JRPGRulesTest] 장비의 guardWindow 는 누르는 창을 넓힌다 — 창(±0.1) 밖 0.13 초의 패리가 띠를 두르면 받힌다 */
SW_TEST_CASE_F( JRPGRulesTest, GearWidensTheGuardWindow )
{
    SW_REQUIRE_TRUE( _party.addMember( "hero", "Hero", "hero" ) == 0 );
    SW_REQUIRE_TRUE( startBattle( "fencer" ) );
    _timing._hitOffset = 0.13f;
    SW_EXPECT_TRUE( resolveAndMeasureHeroLoss() > 0 );
    SW_EXPECT_EQUAL( 0, countBattleEvents( sw::JRPGBattleEvent::Type::Parried ) );
    _listBattleEvent.clear();

    sw::InventorySlot belt;
    belt._itemID = "sash";
    belt._count  = 1;
    sw::vector<sw::InventorySlot> listRemoved;
    SW_REQUIRE_TRUE( _party.getMember( 0 ).requireEquipment().equip( "Armor", belt, listRemoved ) == sw::EquipResult::Ok );
    SW_EXPECT_EQUAL( 0, resolveAndMeasureHeroLoss() ); // 창 1.5 배(±0.15)
    SW_EXPECT_EQUAL( 1, countBattleEvents( sw::JRPGBattleEvent::Type::Parried ) );
}

/**
 * @brief [JRPGRulesTest] 타이밍 공격: 맞으면 절반 위력의 추가 타격과 콤보 포인트가 하나 더, 창 밖이면 없다
 */
SW_TEST_CASE_F( JRPGRulesTest, TimedHitAddsAStrike )
{
    SW_REQUIRE_TRUE( _party.addMember( "hero", "Hero", "hero" ) == 0 );
    SW_REQUIRE_TRUE( startBattle( "slime" ) );

    SW_EXPECT_TRUE( _battle.setCommand( 0, sw::JRPGCommand::makeAttack( 0 ) ) );
    _battle.resolveRound();
    SW_EXPECT_EQUAL( 1u, collectMemberDamage().size() );
    SW_EXPECT_EQUAL( 0, countBattleEvents( sw::JRPGBattleEvent::Type::TimedHit ) );
    _listBattleEvent.clear();

    _timing._attackOffset = 0.0f;
    SW_EXPECT_TRUE( _battle.setCommand( 0, sw::JRPGCommand::makeAttack( 0 ) ) );
    _battle.resolveRound();
    const sw::vector<int32> listDamage = collectMemberDamage();
    SW_REQUIRE_EQUAL( 2u, listDamage.size() );
    SW_EXPECT_EQUAL( listDamage[0] / 2, listDamage[1] );
    SW_EXPECT_EQUAL( 1, countBattleEvents( sw::JRPGBattleEvent::Type::TimedHit ) );
    SW_EXPECT_EQUAL( 3, readComboPoints( _battle ) );
}

/**
 * @brief [JRPGRulesTest] 주문: MP 소모, 위력 × (100 + 지능) / 100 × 0.9..1.1, 전체 대상, 실행 때 MP 가 모자라거나 잊었으면 쓰지 않는다
 */
SW_TEST_CASE_F( JRPGRulesTest, DamageSpells )
{
    SW_REQUIRE_TRUE( _party.addMember( "hero", "Hero", "hero" ) == 0 );
    sw::vector<sw::hashed_string> listEnemy;
    listEnemy.push_back( "slime" );
    listEnemy.push_back( "slime" );
    _battle = sw::JRPGBattle{ _catalog, _chart, _judge, _settings, 7 };
    SW_REQUIRE_TRUE( _battle.start( _party, listEnemy ) );

    SW_EXPECT_TRUE( _battle.setCommand( 0, sw::JRPGCommand::makeSpell( "flare", 1 ) ) );
    _battle.resolveRound();
    const int32 dealt = 1000 - _battle.getEnemies()[1]._hp; // 위력 100 × 110% = 110
    SW_EXPECT_TRUE( 99 <= dealt && dealt <= 121 );
    SW_EXPECT_EQUAL( 1000, _battle.getEnemies()[0]._hp );
    SW_EXPECT_EQUAL( 5, _party.getMember( 0 )._mp );

    SW_EXPECT_TRUE( _battle.setCommand( 0, sw::JRPGCommand::makeSpell( "blaze", 0 ) ) );
    _battle.resolveRound();
    SW_EXPECT_TRUE( _battle.getEnemies()[0]._hp < 1000 );
    SW_EXPECT_TRUE( _battle.getEnemies()[1]._hp < 1000 - dealt );
    SW_EXPECT_EQUAL( 0, _party.getMember( 0 )._mp );

    SW_EXPECT_FALSE( _battle.setCommand( 0, sw::JRPGCommand::makeSpell( "flare", 0 ) ) ); // 고를 때 MP 가 모자란다

    _party.getMember( 0 )._mp = 5;
    SW_EXPECT_TRUE( _battle.setCommand( 0, sw::JRPGCommand::makeSpell( "flare", 0 ) ) );
    _party.getMember( 0 )._mp = 0; // 고른 뒤에 잃었다
    _battle.resolveRound();
    SW_EXPECT_EQUAL( 1, countBattleEvents( sw::JRPGBattleEvent::Type::NotEnoughMP ) );

    _party.getMember( 0 )._mp = 5;
    SW_EXPECT_TRUE( _battle.setCommand( 0, sw::JRPGCommand::makeSpell( "flare", 0 ) ) );
    _party.getMember( 0 )._listSpell.clear(); // 고른 뒤에 잊었다
    _battle.resolveRound();
    SW_EXPECT_EQUAL( 1, countBattleEvents( sw::JRPGBattleEvent::Type::CannotUse ) );
    SW_EXPECT_EQUAL( 5, _party.getMember( 0 )._mp );
}

/**
 * @brief [JRPGRulesTest] 회복과 부활: 최대에서 멈추고, 쓰러진 멤버는 회복되지 않으며, 부활은 절반으로 일어난다.
 *        결함: 없는 멤버를 고른 회복이 받아들여져 MP 만 쓰고 아무 일도 없었다 - 명령을 거절한다.
 */
SW_TEST_CASE_F( JRPGRulesTest, HealAndRevive )
{
    SW_REQUIRE_TRUE( _party.addMember( "hero", "Hero", "hero", 3 ) == 0 ); // 레벨 3: HP 120, MP 14, 지능 14 이고 raise 를 배웠다
    SW_REQUIRE_TRUE( _party.addMember( "mage", "Mage", "mage" ) == 1 );
    SW_REQUIRE_TRUE( startBattle( "slime" ) );

    SW_EXPECT_FALSE( _battle.setCommand( 0, sw::JRPGCommand::makeSpell( "mend", 9 ) ) );
    SW_EXPECT_FALSE( _battle.setCommand( 0, sw::JRPGCommand::makeSpell( "mend", -1 ) ) );
    SW_EXPECT_FALSE( _battle.setCommand( 0, sw::JRPGCommand::makeSpell( "raise", 2 ) ) );

    _party.getMember( 1 )._hp = 10;
    SW_EXPECT_TRUE( _battle.setCommand( 0, sw::JRPGCommand::makeSpell( "mend", 1 ) ) ); // 위력 20 + 지능 14 / 2 = 27
    _battle.resolveRound();
    SW_EXPECT_TRUE( 35 <= _party.getMember( 1 )._hp && _party.getMember( 1 )._hp <= 37 ); // 슬라임의 공격이 0..1 깎는다
    SW_EXPECT_EQUAL( 11, _party.getMember( 0 )._mp );

    _party.getMember( 1 )._hp = 55;
    SW_EXPECT_TRUE( _battle.setCommand( 0, sw::JRPGCommand::makeSpell( "mend", 1 ) ) );
    _battle.resolveRound();
    SW_EXPECT_TRUE( _party.getMember( 1 )._hp <= 60 );

    _party.getMember( 1 )._hp = 0;
    SW_EXPECT_TRUE( _battle.setCommand( 0, sw::JRPGCommand::makeSpell( "mend", 1 ) ) );
    _battle.resolveRound();
    SW_EXPECT_EQUAL( 0, _party.getMember( 1 )._hp );

    _party.getMember( 0 )._mp = 8;
    SW_EXPECT_TRUE( _battle.setCommand( 0, sw::JRPGCommand::makeSpell( "raise", 1 ) ) );
    _battle.resolveRound();
    SW_EXPECT_EQUAL( 1, countBattleEvents( sw::JRPGBattleEvent::Type::Revived ) );
    SW_EXPECT_TRUE( _party.getMember( 1 ).isAlive() );
}

/**
 * @brief [JRPGRulesTest] 명령 거절: 없는 멤버, 쓰러진 멤버, 모르는 주문 · 합동기, 배우지 않은 주문
 */
SW_TEST_CASE_F( JRPGRulesTest, CommandRefusals )
{
    SW_REQUIRE_TRUE( _party.addMember( "hero", "Hero", "hero" ) == 0 );
    SW_REQUIRE_TRUE( _party.addMember( "mage", "Mage", "mage" ) == 1 );
    SW_REQUIRE_TRUE( startBattle( "slime" ) );

    SW_EXPECT_FALSE( _battle.setCommand( -1, sw::JRPGCommand::makeDefend() ) );
    SW_EXPECT_FALSE( _battle.setCommand( 2, sw::JRPGCommand::makeDefend() ) );
    SW_EXPECT_FALSE( _battle.setCommand( 0, sw::JRPGCommand::makeSpell( "nope", 0 ) ) );
    SW_EXPECT_FALSE( _battle.setCommand( 0, sw::JRPGCommand::makeCombo( "nope", 0 ) ) );
    SW_EXPECT_FALSE( _battle.setCommand( 1, sw::JRPGCommand::makeSpell( "mend", 0 ) ) ); // 마법사는 mend 를 배우지 않았다

    _party.getMember( 1 )._hp = 0;
    SW_EXPECT_FALSE( _battle.setCommand( 1, sw::JRPGCommand::makeDefend() ) );
}

/**
 * @brief [JRPGRulesTest] 결함: 실패한 `start` 뒤에도 전투가 진행 중이라, 적이 없는 전투의 `resolveRound` 가 곧바로 승리(보상 0)였다. 시작 뒤에 든 멤버는 명령 표를 넘어 썼다.
 *        모르는 적도 말없이 빼고 시작했다 - 이제 시작을 거절한다.
 */
SW_TEST_CASE_F( JRPGRulesTest, FailedStartDoesNotProgress )
{
    SW_EXPECT_FALSE( startBattle( "slime" ) ); // 멤버가 없다

    SW_REQUIRE_TRUE( _party.addMember( "hero", "Hero", "hero" ) == 0 );
    SW_EXPECT_LOG( "JRPGBattle.UnknownEnemy" );
    SW_EXPECT_FALSE( startBattle( "nope" ) );
    SW_EXPECT_FALSE( _battle.setCommand( 0, sw::JRPGCommand::makeDefend() ) );
    _battle.resolveRound();
    SW_EXPECT_EQUAL( sw::MatchResult::Ongoing, _battle.getResult() );
    SW_EXPECT_EQUAL( 0, _battle.getRound() );
    SW_EXPECT_FALSE( _battle.tryFlee() );

    sw::vector<sw::hashed_string> listNone;
    SW_EXPECT_FALSE( _battle.start( _party, listNone ) );

    _party.getMember( 0 )._hp = 0;
    SW_EXPECT_FALSE( startBattle( "slime" ) );
    _party.getMember( 0 )._hp = 1;

    // 시작 뒤에 멤버가 늘면 명령 표와 맞지 않는다.
    SW_REQUIRE_TRUE( startBattle( "slime" ) );
    SW_REQUIRE_TRUE( _party.addMember( "mage", "Mage", "mage" ) == 1 );
    SW_EXPECT_FALSE( _battle.setCommand( 1, sw::JRPGCommand::makeDefend() ) );
    _battle.resolveRound();
    SW_EXPECT_EQUAL( 0, _battle.getRound() );
}

/**
 * @brief [JRPGRulesTest] 합동기: 포인트를 쓰고 참여 멤버의 행동을 함께 쓴다. 위력 + 공격력 합 / 2, 포인트는 상한에서 멈춘다
 */
SW_TEST_CASE_F( JRPGRulesTest, ComboUsesPointsAndParticipants )
{
    _settings._comboPerHit = 3;
    _settings._comboMax    = 4;
    SW_REQUIRE_TRUE( _party.addMember( "hero", "Hero", "hero" ) == 0 );
    SW_REQUIRE_TRUE( _party.addMember( "mage", "Mage", "mage" ) == 1 );
    SW_REQUIRE_TRUE( startBattle( "slime" ) );

    SW_EXPECT_FALSE( _battle.setCommand( 1, sw::JRPGCommand::makeCombo( "eclipse", 0 ) ) ); // 포인트가 없다
    SW_EXPECT_TRUE( _battle.setCommand( 0, sw::JRPGCommand::makeAttack( 0 ) ) );
    _battle.resolveRound();
    SW_EXPECT_EQUAL( 3, readComboPoints( _battle ) );
    SW_EXPECT_TRUE( _battle.setCommand( 0, sw::JRPGCommand::makeAttack( 0 ) ) );
    _battle.resolveRound();
    SW_EXPECT_EQUAL( 4, readComboPoints( _battle ) ); // 상한

    _party.getMember( 1 )._hp = 0;
    SW_EXPECT_FALSE( _battle.setCommand( 0, sw::JRPGCommand::makeCombo( "eclipse", 0 ) ) ); // 참여 멤버가 쓰러졌다
    _party.getMember( 1 )._hp = 60;

    _listBattleEvent.clear();
    _battle.pollEvents( _listBattleEvent );
    _listBattleEvent.clear();
    SW_EXPECT_TRUE( _battle.setCommand( 0, sw::JRPGCommand::makeAttack( 0 ) ) );
    SW_EXPECT_TRUE( _battle.setCommand( 1, sw::JRPGCommand::makeCombo( "eclipse", 0 ) ) );
    _battle.resolveRound();
    const sw::vector<int32> listDamage = collectMemberDamage();
    SW_REQUIRE_EQUAL( 1u, listDamage.size() );                 // hero 의 공격은 합동기에 쓰였다
    SW_EXPECT_TRUE( 55 <= listDamage[0] && listDamage[0] <= 68 ); // 40 + (40 + 4) / 2 = 62 × 0.9..1.1
    SW_EXPECT_EQUAL( 1, countBattleEvents( sw::JRPGBattleEvent::Type::ComboUsed ) );
    SW_EXPECT_EQUAL( 1, readComboPoints( _battle ) );
}

/**
 * @brief [JRPGRulesTest] 시전: 잠금을 깨면 위력이 (남은 수 + 1) / (전체 + 1) 로 줄어 터진다
 */
SW_TEST_CASE_F( JRPGRulesTest, CastReleaseScalesWithRemainingLocks )
{
    SW_REQUIRE_TRUE( _party.addMember( "hero", "Hero", "hero" ) == 0 );
    SW_REQUIRE_TRUE( startBattle( "wyrd" ) );

    _battle.resolveRound();
    SW_EXPECT_EQUAL( 1, countBattleEvents( sw::JRPGBattleEvent::Type::CastStarted ) );
    SW_EXPECT_TRUE( _battle.getEnemies()[0].isCasting() );
    SW_EXPECT_EQUAL( 2, _battle.getEnemies()[0]._lockTotal );

    SW_EXPECT_TRUE( _battle.setCommand( 0, sw::JRPGCommand::makeAttack( 0 ) ) ); // 기본 공격은 Sword 잠금을 깬다
    _battle.resolveRound();
    SW_EXPECT_EQUAL( 1, countBattleEvents( sw::JRPGBattleEvent::Type::LockBroken ) );
    SW_EXPECT_EQUAL( 1u, _battle.getEnemies()[0]._listLock.size() );

    const int32 loss = resolveAndMeasureHeroLoss(); // 위력 100 × 2 / 3 = 66, ×0.9..1.1
    SW_EXPECT_EQUAL( 1, countBattleEvents( sw::JRPGBattleEvent::Type::CastReleased ) );
    SW_EXPECT_TRUE( 59 <= loss && loss <= 72 );
    SW_EXPECT_FALSE( _battle.getEnemies()[0].isCasting() );
    SW_EXPECT_TRUE( _battle.getEnemies()[0]._listLock.empty() );
}

/**
 * @brief [JRPGRulesTest] 시전: 잠금을 모두 깨면 취소되어 터지지 않는다
 */
SW_TEST_CASE_F( JRPGRulesTest, BreakingEveryLockCancelsTheCast )
{
    SW_REQUIRE_TRUE( _party.addMember( "hero", "Hero", "hero" ) == 0 );
    SW_REQUIRE_TRUE( startBattle( "wyrd" ) );

    _battle.resolveRound();
    SW_EXPECT_TRUE( _battle.setCommand( 0, sw::JRPGCommand::makeAttack( 0 ) ) );
    _battle.resolveRound();
    SW_EXPECT_TRUE( _battle.setCommand( 0, sw::JRPGCommand::makeSpell( "flare", 0 ) ) ); // Fire 잠금
    _battle.resolveRound();
    SW_EXPECT_EQUAL( 1, countBattleEvents( sw::JRPGBattleEvent::Type::CastCancelled ) );
    SW_EXPECT_EQUAL( 0, countBattleEvents( sw::JRPGBattleEvent::Type::CastReleased ) );
}

/**
 * @brief [JRPGRulesTest] 부스트: 가진 점수까지만 걸고, 점수마다 한 타가 늘고, 쓴 라운드에는 새 점수가 없다
 */
SW_TEST_CASE_F( JRPGRulesTest, BoostSpendsPointsForExtraHits )
{
    _settings._boostMax = 3;
    SW_REQUIRE_TRUE( _party.addMember( "hero", "Hero", "hero" ) == 0 );
    SW_REQUIRE_TRUE( startBattle( "slime" ) );
    SW_EXPECT_EQUAL( 1, _battle.getBoostPoint( 0 ) );
    sw::JRPGCommand command = sw::JRPGCommand::makeAttack( 0 );
    command._boost          = 2;
    SW_EXPECT_FALSE( _battle.setCommand( 0, command ) );
    command._boost = 1;
    SW_EXPECT_TRUE( _battle.setCommand( 0, command ) );
    _battle.resolveRound();
    SW_EXPECT_EQUAL( 2, static_cast<int32>( collectMemberDamage().size() ) );
    SW_EXPECT_EQUAL( 0, _battle.getBoostPoint( 0 ) );
    _battle.resolveRound();
    SW_EXPECT_EQUAL( 1, _battle.getBoostPoint( 0 ) );

    command        = sw::JRPGCommand::makeSpell( "mend", 0 );
    command._boost = 1;
    SW_EXPECT_FALSE( _battle.setCommand( 0, command ) );

    JRPGFixtureBattle fixture;
    fixture._boostPoint = 99;
    SW_EXPECT_FALSE( readFixture( fixture ) );
}

/**
 * @brief [JRPGRulesTest] 브레이크: 약점 타격이 방패를 깨면 적은 제 차례를 잃고 회복한다
 */
SW_TEST_CASE_F( JRPGRulesTest, WeaknessBreaksShieldAndSkipsTurn )
{
    SW_REQUIRE_TRUE( _party.addMember( "hero", "Hero", "hero" ) == 0 );
    SW_REQUIRE_TRUE( startBattle( "shelled" ) );
    SW_EXPECT_TRUE( _battle.setCommand( 0, sw::JRPGCommand::makeAttack( 0 ) ) );
    _battle.resolveRound();
    SW_EXPECT_EQUAL( 1, countBattleEvents( sw::JRPGBattleEvent::Type::WeaknessRevealed ) );
    SW_EXPECT_EQUAL( 1, countBattleEvents( sw::JRPGBattleEvent::Type::Broken ) );
    SW_EXPECT_EQUAL( 1, countBattleEvents( sw::JRPGBattleEvent::Type::Recovered ) );
    SW_EXPECT_EQUAL( 1, countBattleEvents( sw::JRPGBattleEvent::Type::Attack ) ); // 내 공격 하나뿐이고 적은 차례를 잃었다
}

/**
 * @brief [JRPGRulesTest] 조준 사격은 부스트 점수 하나를 쓰고 조준에 맞으면 급소 배율, 게이지가 차야 궁극기를 쓴다
 */
SW_TEST_CASE_F( JRPGRulesTest, AimedShotAndUltimateGauge )
{
    _settings._boostMax    = 3;
    _settings._gaugeMax    = 25;
    _settings._gaugePerHit = 25;
    SW_REQUIRE_TRUE( _party.addMember( "hero", "Hero", "hero" ) == 0 );
    SW_REQUIRE_TRUE( startBattle( "slime" ) );
    SW_EXPECT_FALSE( _battle.useUltimate( 0, 0 ) );

    _timing._blockOffset = 0.0f; // 조준 판정은 방어와 같은 누름 값을 받는다
    SW_EXPECT_TRUE( _battle.setCommand( 0, sw::JRPGCommand::makeShot( 0 ) ) );
    _battle.resolveRound();
    const int32 shot = 1000 - _battle.getEnemies()[0]._hp;
    SW_EXPECT_TRUE( 20 <= shot && shot <= 28 );
    SW_EXPECT_EQUAL( 0, _battle.getBoostPoint( 0 ) );

    SW_EXPECT_EQUAL( 25, JRPGBattleTestAccess::getGauge( _battle, 0 ) );
    SW_EXPECT_TRUE( _battle.useUltimate( 0, 0 ) );
    SW_EXPECT_EQUAL( 0, JRPGBattleTestAccess::getGauge( _battle, 0 ) );
    SW_EXPECT_TRUE( 1000 - _battle.getEnemies()[0]._hp - shot >= 51 );
}

/**
 * @brief [JRPGRulesTest] 조준 사격의 피해 유형은 전투 규칙이 정하고, 그 유형이 약점이면 방패가 깨진다
 */
SW_TEST_CASE_F( JRPGRulesTest, ShotDamageTypeComesFromTheRules )
{
    _settings._boostMax       = 3;
    _settings._shotDamageType = "Sword"; // 상성표에서 Steel 에 듣는 유형
    SW_REQUIRE_TRUE( _party.addMember( "hero", "Hero", "hero" ) == 0 );
    SW_REQUIRE_TRUE( startBattle( "shelled" ) );
    SW_REQUIRE_TRUE( _battle.setCommand( 0, sw::JRPGCommand::makeShot( 0 ) ) );
    _battle.resolveRound();
    SW_EXPECT_EQUAL( 1, countBattleEvents( sw::JRPGBattleEvent::Type::WeaknessRevealed ) );
    SW_EXPECT_EQUAL( 1, countBattleEvents( sw::JRPGBattleEvent::Type::Broken ) );
}

/**
 * @brief [JRPGRulesTest] 선행 직업: 거치지 않은 직업의 레벨 조건은 못 넘고, 거친 뒤에는 넘는다
 */
SW_TEST_CASE_F( JRPGRulesTest, ClassRequiresPastClassLevel )
{
    SW_REQUIRE_TRUE( _party.addMember( "hero", "Hero", "hero", 20 ) == 0 );
    SW_EXPECT_EQUAL( sw::JRPGClassChangeResult::MissingRequirement, _party.changeClass( 0, "elder" ) );
    SW_EXPECT_EQUAL( sw::JRPGClassChangeResult::Ok, _party.changeClass( 0, "mage" ) );
    SW_EXPECT_EQUAL( sw::JRPGClassChangeResult::Ok, _party.changeClass( 0, "elder", 1 ) );

    const sw::JRPGMember& hero = _party.getMember( 0 );
    SW_EXPECT_TRUE( hero.isStateValid( _catalog ) );
    _party.getMember( 0 )._listPastClass.push_back( sw::NamedCount{ "nope", 1 } );
    SW_EXPECT_FALSE( hero.isStateValid( _catalog ) );
}

/**
 * @brief [JRPGRulesTest] 도망:민첩 차이 · 시도 횟수의 확률, 상한 0.95, 보스는 0 이고 실패하면 적만 움직인다
 */
SW_TEST_CASE_F( JRPGRulesTest, Flee )
{
    SW_REQUIRE_TRUE( _party.addMember( "mage", "Mage", "mage" ) == 0 );
    SW_REQUIRE_TRUE( startBattle( "slime" ) ); // 평균 민첩이 같다
    SW_EXPECT_NEAR( 0.5, JRPGBattleTestAccess::computeFleeChance( _battle ), 1.0e-5 );

    SW_REQUIRE_TRUE( startBattle( "boss" ) );
    SW_EXPECT_NEAR( 0.0, JRPGBattleTestAccess::computeFleeChance( _battle ), 1.0e-5 );
    SW_EXPECT_TRUE( _battle.setCommand( 0, sw::JRPGCommand::makeAttack( 0 ) ) );
    SW_EXPECT_FALSE( _battle.tryFlee() );
    SW_EXPECT_EQUAL( 1, _battle.getRound() );
    SW_EXPECT_EQUAL( 1000, _battle.getEnemies()[0]._hp ); // 공격 명령은 버렸다
    SW_EXPECT_EQUAL( sw::MatchResult::Ongoing, _battle.getResult() );

    _settings._fleeBase = 100.0f;
    SW_REQUIRE_TRUE( startBattle( "slime" ) );
    SW_EXPECT_NEAR( 0.95, JRPGBattleTestAccess::computeFleeChance( _battle ), 1.0e-5 );
    int32 tries = 0;
    while ( tries < 32 && _battle.tryFlee() == false )
    {
        ++tries;
    }
    SW_EXPECT_EQUAL( sw::MatchResult::Fled, _battle.getResult() );
    SW_EXPECT_FALSE( _battle.tryFlee() ); // 끝난 전투
}

/**
 * @brief [JRPGRulesTest] 승리: 경험치를 살아 있는 멤버가 나눠 받고(나머지 버림), 골드는 지갑으로. 끝난 전투는 명령을 받지 않는다
 */
SW_TEST_CASE_F( JRPGRulesTest, VictoryDistributesRewards )
{
    SW_REQUIRE_TRUE( _party.addMember( "hero", "Hero", "hero" ) == 0 );
    SW_REQUIRE_TRUE( _party.addMember( "mage", "Mage", "mage" ) == 1 );
    SW_REQUIRE_TRUE( startBattle( "frail" ) );
    SW_EXPECT_TRUE( _battle.setCommand( 0, sw::JRPGCommand::makeAttack( 0 ) ) );
    _battle.resolveRound();

    SW_EXPECT_EQUAL( sw::MatchResult::Win, _battle.getResult() );
    SW_EXPECT_EQUAL( 31, _battle.getRewardXP() );
    SW_EXPECT_EQUAL( 7, _battle.getRewardGold() );
    SW_EXPECT_EQUAL( 7, _wallet.getBalance( sw::hashed_string( "Rupee" ) ) );
    SW_EXPECT_EQUAL( 15, _party.getMember( 0 )._level.getXP() );
    SW_EXPECT_EQUAL( 15, _party.getMember( 1 )._level.getXP() );
    SW_EXPECT_EQUAL( 2, countPartyEvents( sw::JRPGPartyEvent::Type::ExpGained ) );

    SW_EXPECT_FALSE( _battle.setCommand( 0, sw::JRPGCommand::makeDefend() ) );
    _battle.resolveRound();
    SW_EXPECT_EQUAL( 1, _battle.getRound() );
}

/**
 * @brief [JRPGRulesTest] 패배: 살아 있는 멤버가 없으면 끝난다
 */
SW_TEST_CASE_F( JRPGRulesTest, DefeatWhenEveryMemberFalls )
{
    SW_REQUIRE_TRUE( _party.addMember( "hero", "Hero", "hero" ) == 0 );
    SW_REQUIRE_TRUE( startBattle( "giant" ) );
    _party.getMember( 0 )._hp = 1;
    _battle.resolveRound();
    SW_EXPECT_EQUAL( sw::MatchResult::Lose, _battle.getResult() );
    SW_EXPECT_EQUAL( 1, countBattleEvents( sw::JRPGBattleEvent::Type::Defeated ) );
}

/**
 * @brief [JRPGRulesTest] 무협 옵션의 내공: 때리면 +10, 맞으면 +5, 상한 100. 옵션이 꺼져 있으면 차지 않는다.
 *        결함: 쓰러지는 타격에도 내공이 찼다 - 부활하면 쓰러진 값이 남아 있었다.
 */
SW_TEST_CASE_F( JRPGRulesTest, WuxiaInnerGauge )
{
    SW_REQUIRE_TRUE( _party.addMember( "hero", "Hero", "hero" ) == 0 );
    SW_REQUIRE_TRUE( startBattle( "slime" ) );
    SW_EXPECT_TRUE( _battle.setCommand( 0, sw::JRPGCommand::makeAttack( 0 ) ) );
    _battle.resolveRound();
    SW_EXPECT_EQUAL( 0, _party.getMember( 0 )._inner );

    _settings._bWuxia = true;
    SW_REQUIRE_TRUE( startBattle( "slime" ) );
    SW_EXPECT_TRUE( _battle.setCommand( 0, sw::JRPGCommand::makeAttack( 0 ) ) );
    _battle.resolveRound();
    SW_EXPECT_EQUAL( 15, _party.getMember( 0 )._inner );

    _party.getMember( 0 )._inner = 98;
    SW_EXPECT_TRUE( _battle.setCommand( 0, sw::JRPGCommand::makeAttack( 0 ) ) );
    _battle.resolveRound();
    SW_EXPECT_EQUAL( sw::JRPGParty::kInnerMax, _party.getMember( 0 )._inner );

    _party.getMember( 0 )._inner = 0;
    _party.getMember( 0 )._hp    = 1;
    SW_REQUIRE_TRUE( startBattle( "giant" ) );
    _battle.resolveRound();
    SW_EXPECT_FALSE( _party.getMember( 0 ).isAlive() );
    SW_EXPECT_EQUAL( 0, _party.getMember( 0 )._inner );
}

/**
 * @brief [JRPGRulesTest] 초식: 숙련 단계로 열리고, 내공을 쓰며, 쓰면 숙련이 오른다.
 *        결함: 숙련은 피해 초식에만 올랐다(회복 초식은 `_proficiencyGain` 을 적어도 그대로였다). 숙련 0 을 더하는 호출은 이미 열린 초식을 다시 알렸다.
 */
SW_TEST_CASE_F( JRPGRulesTest, ManualTechniques )
{
    _settings._bWuxia = true;
    SW_REQUIRE_TRUE( _party.addMember( "hero", "Hero", "hero" ) == 0 );
    SW_EXPECT_FALSE( _party.getMember( 0 ).findProficiency( "pine" ).has_value() );
    SW_EXPECT_FALSE( _party.canUseSpell( 0, "pine_cut" ) );

    JRPGPartyTestAccess::learnSkillBook( _party, 0, "nope" );
    _party.addProficiency( 0, "pine", 10 ); // 익히지 않았다
    SW_EXPECT_FALSE( _party.getMember( 0 ).findProficiency( "pine" ).has_value() );

    JRPGPartyTestAccess::learnSkillBook( _party, 0, "pine" );
    SW_EXPECT_TRUE( _party.getMember( 0 ).findProficiency( "pine" ) == 0 );
    SW_EXPECT_EQUAL( 2, countPartyEvents( sw::JRPGPartyEvent::Type::TechniqueUnlocked ) ); // 0 단계 둘
    SW_EXPECT_TRUE( _party.canUseSpell( 0, "pine_cut" ) );
    SW_EXPECT_FALSE( _party.canUseSpell( 0, "pine_storm" ) );

    _party.addProficiency( 0, "pine", 0 );
    JRPGPartyTestAccess::learnSkillBook( _party, 0, "pine" );
    SW_EXPECT_EQUAL( 2, countPartyEvents( sw::JRPGPartyEvent::Type::TechniqueUnlocked ) ); // 다시 알리지 않는다

    SW_REQUIRE_TRUE( startBattle( "slime" ) );
    SW_EXPECT_FALSE( _battle.setCommand( 0, sw::JRPGCommand::makeSpell( "pine_cut", 0 ) ) ); // 내공이 없다
    _party.getMember( 0 )._inner = 20;
    SW_EXPECT_TRUE( _battle.setCommand( 0, sw::JRPGCommand::makeSpell( "pine_cut", 0 ) ) );
    _battle.resolveRound();
    SW_EXPECT_EQUAL( 5, _party.getMember( 0 )._inner ); // 20 을 쓰고 맞아서 5
    SW_EXPECT_TRUE( _party.getMember( 0 ).findProficiency( "pine" ) == 10 );
    SW_EXPECT_EQUAL( 1, countBattleEvents( sw::JRPGBattleEvent::Type::ProficiencyGained ) );

    SW_EXPECT_TRUE( _battle.setCommand( 0, sw::JRPGCommand::makeSpell( "pine_mend", 0 ) ) );
    _battle.resolveRound();
    SW_EXPECT_TRUE( _party.getMember( 0 ).findProficiency( "pine" ) == 40 );
    SW_EXPECT_TRUE( _party.canUseSpell( 0, "pine_storm" ) );
    SW_EXPECT_EQUAL( 3, countPartyEvents( sw::JRPGPartyEvent::Type::TechniqueUnlocked ) );
}

/**
 * @brief [JRPGRulesTest] 멤버 추가: 레벨까지 성장, 정원 · 겹친 id · 빈 id · 모르는 직업 거절, 범위 밖 레벨은 곡선 안으로
 */
SW_TEST_CASE_F( JRPGRulesTest, AddMember )
{
    SW_REQUIRE_TRUE( _party.addMember( "hero", "Hero", "hero", 3 ) == 0 );
    const sw::JRPGMember& hero = _party.getMember( 0 );
    SW_EXPECT_EQUAL( 120, hero.getStat( sw::JRPGStat::MaxHP ) );
    SW_EXPECT_EQUAL( 14, hero.getStat( sw::JRPGStat::MaxMP ) );
    SW_EXPECT_EQUAL( 44, hero.getStat( sw::JRPGStat::Strength ) );
    SW_EXPECT_EQUAL( 120, hero._hp );
    SW_EXPECT_EQUAL( 14, hero._mp );
    SW_EXPECT_TRUE( hero.hasLearnedSpell( "raise" ) );
    SW_EXPECT_EQUAL( 0, countPartyEvents( sw::JRPGPartyEvent::Type::LevelUp ) ); // 처음 만든 멤버의 성장은 알리지 않는다

    SW_EXPECT_FALSE( _party.addMember( "hero", "Again", "mage" ).has_value() );
    SW_EXPECT_FALSE( _party.addMember( "", "Blank", "mage" ).has_value() );
    SW_EXPECT_FALSE( _party.addMember( "ghost", "Ghost", "nope" ).has_value() );

    SW_EXPECT_TRUE( _party.addMember( "a", "A", "mage", 99 ) == 1 );
    SW_EXPECT_EQUAL( 30, _party.getMember( 1 )._level.getLevel() );
    SW_EXPECT_TRUE( _party.addMember( "b", "B", "mage", -5 ) == 2 );
    SW_EXPECT_EQUAL( 1, _party.getMember( 2 )._level.getLevel() );
    SW_EXPECT_TRUE( _party.addMember( "c", "C", "mage" ) == 3 );
    SW_EXPECT_FALSE( _party.addMember( "d", "D", "mage" ).has_value() ); // 정원 4
    SW_EXPECT_EQUAL( 3, _party.findMemberIndex( "c" ).value() );
    SW_EXPECT_FALSE( _party.findMemberIndex( "d" ).has_value() );
}

/**
 * @brief [JRPGRulesTest] 경험치: 레벨마다 성장치와 주문, 쓰러진 멤버의 HP 는 그대로, 최고 레벨에서 멈춘다, 0 이하 · 없는 멤버는 무시
 */
SW_TEST_CASE_F( JRPGRulesTest, AddExpGrowsPerLevel )
{
    SW_REQUIRE_TRUE( _party.addMember( "hero", "Hero", "hero" ) == 0 );
    SW_EXPECT_EQUAL( 0, JRPGPartyTestAccess::addXP( _party, 0, 0 ) );
    SW_EXPECT_EQUAL( 0, JRPGPartyTestAccess::addXP( _party, 0, -5 ) );
    SW_EXPECT_EQUAL( 0, JRPGPartyTestAccess::addXP( _party, 7, 100 ) );

    SW_EXPECT_EQUAL( 2, JRPGPartyTestAccess::addXP( _party, 0, 250 ) );
    const sw::JRPGMember& hero = _party.getMember( 0 );
    SW_EXPECT_EQUAL( 3, hero._level.getLevel() );
    SW_EXPECT_EQUAL( 50, hero._level.getXP() );
    SW_EXPECT_EQUAL( 120, hero._hp );
    SW_EXPECT_EQUAL( 2, countPartyEvents( sw::JRPGPartyEvent::Type::LevelUp ) );
    SW_EXPECT_EQUAL( 1, countPartyEvents( sw::JRPGPartyEvent::Type::LearnedSpell ) );

    _party.getMember( 0 )._hp = 0;
    SW_EXPECT_EQUAL( 1, JRPGPartyTestAccess::addXP( _party, 0, 100 ) );
    SW_EXPECT_EQUAL( 0, hero._hp );
    SW_EXPECT_EQUAL( 130, hero.getStat( sw::JRPGStat::MaxHP ) );

    SW_EXPECT_EQUAL( 26, JRPGPartyTestAccess::addXP( _party, 0, 1000000 ) );
    SW_EXPECT_EQUAL( 30, hero._level.getLevel() );
    SW_EXPECT_EQUAL( 0, JRPGPartyTestAccess::addXP( _party, 0, 100 ) );
}

/**
 * @brief [JRPGRulesTest] 전직: 결과 일곱, 레벨 1 · 능력치 절반 · 주문 유지 · 최대 HP 는 1 이상
 */
SW_TEST_CASE_F( JRPGRulesTest, ClassChange )
{
    SW_REQUIRE_TRUE( _party.addMember( "hero", "Hero", "hero", 20 ) == 0 );
    SW_REQUIRE_TRUE( _party.addMember( "rookie", "Rookie", "mage" ) == 1 );

    SW_EXPECT_EQUAL( sw::JRPGClassChangeResult::UnknownMember, _party.changeClass( 9, "mage" ) );
    SW_EXPECT_EQUAL( sw::JRPGClassChangeResult::UnknownClass, _party.changeClass( 0, "nope" ) );
    SW_EXPECT_EQUAL( sw::JRPGClassChangeResult::SameClass, _party.changeClass( 0, "hero" ) );
    SW_EXPECT_EQUAL( sw::JRPGClassChangeResult::LevelTooLow, _party.changeClass( 1, "hero" ) );
    SW_EXPECT_EQUAL( sw::JRPGClassChangeResult::MissingItem, _party.changeClass( 0, "sage" ) );
    _party.getMember( 0 )._hp = 0;
    SW_EXPECT_EQUAL( sw::JRPGClassChangeResult::Dead, _party.changeClass( 0, "mage" ) );
    _party.getMember( 0 )._hp = 290;

    SW_EXPECT_EQUAL( 1, _inventory.addItem( "sagebook", 1 ) );
    SW_EXPECT_EQUAL( sw::JRPGClassChangeResult::Ok, _party.changeClass( 0, "sage" ) );
    const sw::JRPGMember& hero = _party.getMember( 0 );
    SW_EXPECT_EQUAL( 1, hero._level.getLevel() );
    SW_EXPECT_EQUAL( 145, hero.getStat( sw::JRPGStat::MaxHP ) ); // 100 + 19 × 10 = 290 의 절반
    SW_EXPECT_EQUAL( 145, hero._hp );
    SW_EXPECT_EQUAL( 24, hero._mp ); // 10 + 19 × 2 = 48 의 절반
    SW_EXPECT_EQUAL( 39, hero.getStat( sw::JRPGStat::Strength ) );
    SW_EXPECT_TRUE( hero.hasLearnedSpell( "raise" ) );

    _party.getMember( 1 )._arrStat[static_cast<size_t>( sw::JRPGStat::MaxHP )] = 1;
    _party.getMember( 1 )._hp                                                = 1;
    SW_EXPECT_EQUAL( sw::JRPGClassChangeResult::Ok, _party.changeClass( 1, "hero", 1 ) );
    SW_EXPECT_EQUAL( 1, _party.getMember( 1 ).getStat( sw::JRPGStat::MaxHP ) );
    SW_EXPECT_EQUAL( 1, _party.getMember( 1 )._hp );
}

/**
 * @brief [JRPGRulesTest] 여관 · 교회: 값, 돈이 모자라면 그대로, 음수 값은 공짜, 지갑이 없으면 값이 있는 곳을 못 쓴다
 */
SW_TEST_CASE_F( JRPGRulesTest, InnAndChurch )
{
    SW_REQUIRE_TRUE( _party.addMember( "hero", "Hero", "hero" ) == 0 );
    SW_REQUIRE_TRUE( _party.addMember( "mage", "Mage", "mage", 2 ) == 1 );
    _party.getMember( 0 )._hp        = 10;
    _party.getMember( 0 )._mp        = 1;
    _party.getMember( 1 )._hp        = 0;
    const sw::hashed_string currency = sw::hashed_string( "Rupee" );

    SW_EXPECT_FALSE( _party.restAtInn( 10 ) );
    SW_EXPECT_EQUAL( 10, _party.getMember( 0 )._hp );

    _wallet.add( currency, 15 );
    SW_EXPECT_TRUE( _party.restAtInn( 10 ) ); // 살아 있는 멤버 하나분
    SW_EXPECT_EQUAL( 5, _wallet.getBalance( currency ) );
    SW_EXPECT_EQUAL( 100, _party.getMember( 0 )._hp );
    SW_EXPECT_EQUAL( 10, _party.getMember( 0 )._mp );
    SW_EXPECT_EQUAL( 0, _party.getMember( 1 )._hp );
    SW_EXPECT_TRUE( _party.restAtInn( -3 ) );
    SW_EXPECT_EQUAL( 5, _wallet.getBalance( currency ) );

    SW_EXPECT_FALSE( _party.reviveAtChurch( 9, 1 ) );
    SW_EXPECT_FALSE( _party.reviveAtChurch( 0, 1 ) ); // 살아 있다
    SW_EXPECT_FALSE( _party.reviveAtChurch( 1, 3 ) ); // 레벨 2 × 3 = 6
    SW_EXPECT_FALSE( _party.getMember( 1 ).isAlive() );
    SW_EXPECT_TRUE( _party.reviveAtChurch( 1, 2 ) );
    SW_EXPECT_EQUAL( 1, _wallet.getBalance( currency ) );
    SW_EXPECT_EQUAL( _party.getMember( 1 ).getStat( sw::JRPGStat::MaxHP ), _party.getMember( 1 )._hp );

    sw::Wallet    emptyWallet;
    sw::JRPGParty unfunded{ _catalog, _itemCatalog, _inventory, emptyWallet };
    SW_REQUIRE_TRUE( unfunded.addMember( "hero", "Hero", "hero" ) == 0 );
    SW_EXPECT_FALSE( unfunded.restAtInn( 1 ) );
    SW_EXPECT_TRUE( unfunded.restAtInn( 0 ) );
    SW_EXPECT_EQUAL( 100, unfunded.distributeRewards( 100, 5 ) );
    SW_EXPECT_EQUAL( 5, emptyWallet.getBalance( currency ) );
}

/**
 * @brief [JRPGRulesTest] 장비: 공격력 = 힘 + attack, 방어력 = 체력 / 2 + defense, 상태 왕복에 남는다. 없는 멤버는 0
 */
SW_TEST_CASE_F( JRPGRulesTest, EquipmentStatsAndRoundTrip )
{
    SW_REQUIRE_TRUE( _party.addMember( "hero", "Hero", "hero" ) == 0 );
    SW_EXPECT_EQUAL( 40, _party.computeAttack( 0 ) );
    SW_EXPECT_EQUAL( 10, _party.computeDefense( 0 ) );
    SW_EXPECT_EQUAL( 0, _party.computeAttack( 9 ) );
    SW_EXPECT_EQUAL( 0, _party.computeDefense( -1 ) );

    sw::InventorySlot blade;
    blade._itemID = "blade";
    blade._count  = 1;
    blade._damage = 0.5f;
    sw::InventorySlot mail;
    mail._itemID = "mail";
    mail._count  = 1;
    sw::vector<sw::InventorySlot> listRemoved;
    SW_EXPECT_EQUAL( sw::EquipResult::Ok, _party.getMember( 0 ).requireEquipment().equip( "Weapon", blade, listRemoved ) );
    SW_EXPECT_EQUAL( sw::EquipResult::Ok, _party.getMember( 0 ).requireEquipment().equip( "Armor", mail, listRemoved ) );
    SW_EXPECT_EQUAL( 52, _party.computeAttack( 0 ) );
    SW_EXPECT_EQUAL( 14, _party.computeDefense( 0 ) );

    sw::Archive written;
    _party.writeState( written );
    sw::Archive   reading( written.getData(), written.getSize() );
    sw::JRPGParty restored = makeParty();
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( 52, restored.computeAttack( 0 ) );
    SW_EXPECT_EQUAL( 14, restored.computeDefense( 0 ) );
    const sw::InventorySlot* pRestoredBlade = restored.getMember( 0 ).requireEquipment().findEquipped( "Weapon" );
    SW_REQUIRE_NOT_NULL( pRestoredBlade );
    SW_EXPECT_EQUAL( 0.5f, pRestoredBlade->_damage ); // 인스턴스 상태째 — id 만 실으면 새것이 된다
    SW_EXPECT_TRUE( sw::StateBytesTestUtil::hasSameState( _party, restored ) );
}

/**
 * @brief [JRPGRulesTest] 파티 상태 왕복: 레벨 · 경험치 · 주문 · 비급 · HP · MP · 내공이 그대로이고, 이벤트는 비운다
 */
SW_TEST_CASE_F( JRPGRulesTest, PartyStateRoundTrip )
{
    SW_REQUIRE_TRUE( _party.addMember( "hero", "Hero", "hero", 3 ) == 0 );
    SW_REQUIRE_TRUE( _party.addMember( "mage", "Mage", "mage" ) == 1 );
    JRPGPartyTestAccess::learnSkillBook( _party, 0, "pine" );
    _party.addProficiency( 0, "pine", 35 );
    SW_EXPECT_EQUAL( 0, JRPGPartyTestAccess::addXP( _party, 0, 50 ) );
    _party.getMember( 0 )._hp    = 33;
    _party.getMember( 0 )._mp    = 3;
    _party.getMember( 0 )._inner = 44;

    sw::Archive written;
    _party.writeState( written );
    sw::Archive   reading( written.getData(), written.getSize() );
    sw::JRPGParty restored = makeParty();
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_TRUE( sw::StateBytesTestUtil::hasSameState( _party, restored ) );
    SW_EXPECT_TRUE( restored.getMember( 0 ).findProficiency( "pine" ) == 35 );
    SW_EXPECT_EQUAL( 33, restored.getMember( 0 )._hp );
    SW_EXPECT_EQUAL( 50, restored.getMember( 0 )._level.getXP() );

    restored.pollEvents( _listPartyEvent );
    SW_EXPECT_TRUE( _listPartyEvent.empty() );
}

/**
 * @brief [JRPGRulesTest] 결함: 파티 상태가 값을 보지 않았다. 음수 · 최대를 넘는 HP / MP / 내공, 음수 능력치, 최대 HP 0, 모르는 주문 · 비급, 겹친 주문 · 비급 · 멤버 id, 곡선을 넘는 레벨을 그대로 받았다. 거절하고 상태를 두는지 본다
 */
SW_TEST_CASE_F( JRPGRulesTest, PartyStateRefusals )
{
    const auto refuses = [this]( auto mutate )
    {
        sw::JRPGParty source = makeParty();
        (void)source.addMember( "hero", "Hero", "hero" );
        (void)source.addMember( "mage", "Mage", "mage" );
        JRPGPartyTestAccess::learnSkillBook( source, 0, "pine" );
        mutate( source.getMember( 0 ), source.getMember( 1 ) );
        sw::Archive written;
        source.writeState( written );
        sw::Archive   reading( written.getData(), written.getSize() );
        sw::JRPGParty target = makeParty();
        return target.readState( reading ) == false && target.getMemberCount() == 0;
    };
    const auto keep = []( sw::JRPGMember&, sw::JRPGMember& ) {};
    SW_EXPECT_FALSE( refuses( keep ) );

    SW_EXPECT_TRUE( refuses( []( sw::JRPGMember& hero, sw::JRPGMember& )
    { hero._hp = -1; } ) );
    SW_EXPECT_TRUE( refuses( []( sw::JRPGMember& hero, sw::JRPGMember& )
    { hero._hp = 101; } ) );
    SW_EXPECT_TRUE( refuses( []( sw::JRPGMember& hero, sw::JRPGMember& )
    { hero._mp = -1; } ) );
    SW_EXPECT_TRUE( refuses( []( sw::JRPGMember& hero, sw::JRPGMember& )
    { hero._mp = 11; } ) );
    SW_EXPECT_TRUE( refuses( []( sw::JRPGMember& hero, sw::JRPGMember& )
    { hero._inner = -1; } ) );
    SW_EXPECT_TRUE( refuses( []( sw::JRPGMember& hero, sw::JRPGMember& )
    { hero._inner = sw::JRPGParty::kInnerMax + 1; } ) );
    SW_EXPECT_TRUE( refuses( []( sw::JRPGMember& hero, sw::JRPGMember& )
    { hero._arrStat[static_cast<size_t>( sw::JRPGStat::Luck )] = -1; } ) );
    SW_EXPECT_TRUE( refuses( []( sw::JRPGMember& hero, sw::JRPGMember& )
    {
        hero._arrStat[static_cast<size_t>( sw::JRPGStat::MaxHP )] = 0;
        hero._hp                                                = 0;
    } ) );
    SW_EXPECT_TRUE( refuses( []( sw::JRPGMember& hero, sw::JRPGMember& )
    { hero._classID = "nope"; } ) );
    SW_EXPECT_TRUE( refuses( []( sw::JRPGMember& hero, sw::JRPGMember& )
    { hero._listSpell.push_back( "nope" ); } ) );
    SW_EXPECT_TRUE( refuses( []( sw::JRPGMember& hero, sw::JRPGMember& )
    { hero._listSpell.push_back( "flare" ); } ) ); // 이미 배웠다
    SW_EXPECT_TRUE( refuses( []( sw::JRPGMember& hero, sw::JRPGMember& )
    { hero._listManual[0]._proficiency = -1; } ) );
    SW_EXPECT_TRUE( refuses( []( sw::JRPGMember& hero, sw::JRPGMember& )
    { hero._listManual[0]._manualID = "nope"; } ) );
    SW_EXPECT_TRUE( refuses( []( sw::JRPGMember& hero, sw::JRPGMember& )
    {
        const sw::JRPGSkillBookProgress again = hero._listManual[0];
        hero._listManual.push_back( again );
    } ) );
    SW_EXPECT_TRUE( refuses( []( sw::JRPGMember& hero, sw::JRPGMember& mage )
    { mage._id = hero._id; } ) );
    SW_EXPECT_TRUE( refuses( []( sw::JRPGMember& hero, sw::JRPGMember& )
    { hero._id = sw::hashed_string{}; } ) );
    SW_EXPECT_TRUE( refuses( []( sw::JRPGMember& hero, sw::JRPGMember& )
    {
        sw::ExperienceCurve longer;
        (void)longer.setFormula( sw::ExperienceCurveParams{ 100.0f, 0.0f, 0.0f, 99 } );
        hero._level.setLevel( longer, 50 ); // 이 카탈로그의 최고는 30
    } ) );

    // 정원을 넘는 멤버 수: 정원이 찬 파티가 쓴 바이트에 다른 파티의 멤버 하나(겹치지 않는 id)를 끼운다 — 멤버 칸 · 장비 칸은 저마다 맞아 정원만 넘는다.
    // 바이트는 머리 · 멤버 수 · 멤버 칸들(리플렉션) 뒤에 멤버마다 장비(낀 칸 수 — 아무것도 끼지 않아 0 하나)다.
    sw::JRPGParty         full         = makeParty();
    sw::JRPGParty         extra        = makeParty();
    constexpr const utf8* kArrMemberID[] = { "m0", "m1", "m2", "m3" };
    static_assert( SW_COUNT_OF( kArrMemberID ) == static_cast<size_t>( sw::JRPGParty::kMaxMembers ) );
    for ( int32 member = 0; member < sw::JRPGParty::kMaxMembers; ++member )
    {
        SW_REQUIRE_TRUE( full.addMember( sw::hashed_string( kArrMemberID[member] ), "Hero", "hero" ) == member );
    }
    SW_REQUIRE_TRUE( extra.addMember( "mx", "Hero", "hero" ) == 0 );
    sw::Archive fullBytes;
    sw::Archive extraBytes;
    sw::Archive header;
    full.writeState( fullBytes );
    extra.writeState( extraBytes );
    sw::StateIOTestAccess::writeReflectedHeader<sw::JRPGParty>( header );
    const size_t equipmentBytes  = sizeof( uint32 );
    const size_t membersBegin    = static_cast<size_t>( header.getSize() ) + sizeof( uint32 );
    const size_t fullMembersEnd  = static_cast<size_t>( fullBytes.getSize() ) - equipmentBytes * sw::JRPGParty::kMaxMembers;
    const size_t extraMembersEnd = static_cast<size_t>( extraBytes.getSize() ) - equipmentBytes;
    sw::Archive  oversized;
    oversized.writeBytes( header.getData(), header.getSize() );
    oversized << static_cast<uint32>( sw::JRPGParty::kMaxMembers + 1 );
    oversized.writeBytes( fullBytes.getData() + membersBegin, fullMembersEnd - membersBegin );
    oversized.writeBytes( extraBytes.getData() + membersBegin, extraMembersEnd - membersBegin );
    oversized.writeBytes( fullBytes.getData() + fullMembersEnd, fullBytes.getSize() - fullMembersEnd );
    oversized.writeBytes( extraBytes.getData() + extraMembersEnd, equipmentBytes );
    sw::Archive   readingOversized( oversized.getData(), oversized.getSize() );
    sw::JRPGParty target = makeParty();
    SW_EXPECT_FALSE( target.readState( readingOversized ) );
    // 같은 끼우기로 정원 안(멤버 하나 + 하나)이면 읽힌다 — 위 거절이 꾸민 바이트의 모양 탓이 아님을 본다.
    sw::JRPGParty single = makeParty();
    SW_REQUIRE_TRUE( single.addMember( "m0", "Hero", "hero" ) == 0 );
    sw::Archive singleBytes;
    single.writeState( singleBytes );
    const size_t singleMembersEnd = static_cast<size_t>( singleBytes.getSize() ) - equipmentBytes;
    sw::Archive  pair;
    pair.writeBytes( header.getData(), header.getSize() );
    pair << static_cast<uint32>( 2 );
    pair.writeBytes( singleBytes.getData() + membersBegin, singleMembersEnd - membersBegin );
    pair.writeBytes( extraBytes.getData() + membersBegin, extraMembersEnd - membersBegin );
    pair.writeBytes( singleBytes.getData() + singleMembersEnd, equipmentBytes );
    pair.writeBytes( extraBytes.getData() + extraMembersEnd, equipmentBytes );
    sw::Archive   readingPair( pair.getData(), pair.getSize() );
    sw::JRPGParty pairTarget = makeParty();
    SW_EXPECT_TRUE( pairTarget.readState( readingPair ) );
    SW_EXPECT_EQUAL( 2, pairTarget.getMemberCount() );

    // 장비 슬롯 구성이 다른 상태: 낀 것이 없으면 읽히고, 그 구성에 없는 칸에 낀 것이 있으면 거절한다(낀 칸은 이름으로 실린다).
    SW_REQUIRE_TRUE( _party.addMember( "hero", "Hero", "hero" ) == 0 );
    sw::Archive bare;
    _party.writeState( bare );
    sw::Archive   readingBare( bare.getData(), bare.getSize() );
    sw::JRPGParty bareLayout{ _catalog, _itemCatalog, _inventory, _wallet, "Weapon" };
    SW_EXPECT_TRUE( bareLayout.readState( readingBare ) );

    sw::InventorySlot mail;
    mail._itemID = "mail";
    mail._count  = 1;
    sw::vector<sw::InventorySlot> listRemoved;
    SW_REQUIRE_TRUE( _party.getMember( 0 ).requireEquipment().equip( "Armor", mail, listRemoved ) == sw::EquipResult::Ok );
    sw::Archive written;
    _party.writeState( written );
    sw::Archive   readingLayout( written.getData(), written.getSize() );
    sw::JRPGParty otherLayout{ _catalog, _itemCatalog, _inventory, _wallet, "Weapon" };
    SW_EXPECT_LOG( "Equipment.SavedItemNotWorn" );
    SW_EXPECT_FALSE( otherLayout.readState( readingLayout ) );
    SW_EXPECT_EQUAL( 0, otherLayout.getMemberCount() );
}

/**
 * @brief [JRPGRulesTest] 전투 상태 왕복: 읽은 전투가 같은 명령에 같은 수열을 이어 간다
 */
SW_TEST_CASE_F( JRPGRulesTest, BattleStateRoundTrip )
{
    SW_REQUIRE_TRUE( _party.addMember( "hero", "Hero", "hero" ) == 0 );
    SW_REQUIRE_TRUE( startBattle( "wyrd" ) );
    _battle.resolveRound();
    SW_EXPECT_TRUE( _battle.setCommand( 0, sw::JRPGCommand::makeDefend() ) ); // 정한 명령도 싣는다

    sw::Archive writtenParty;
    sw::Archive writtenBattle;
    _party.writeState( writtenParty );
    _battle.writeState( writtenBattle );

    sw::Archive   readingParty( writtenParty.getData(), writtenParty.getSize() );
    sw::JRPGParty restoredParty = makeParty();
    SW_REQUIRE_TRUE( restoredParty.readState( readingParty ) );
    sw::Archive    readingBattle( writtenBattle.getData(), writtenBattle.getSize() );
    sw::JRPGBattle restored{ _catalog, _chart, _judge, _settings, 99 };
    restored.setTimingInput( &_timing );
    restored.linkParty( restoredParty );
    SW_REQUIRE_TRUE( restored.readState( readingBattle ) );
    SW_EXPECT_TRUE( sw::StateBytesTestUtil::hasSameState( _battle, restored ) );

    for ( int32 round = 0; round < 4; ++round )
    {
        SW_EXPECT_TRUE( _battle.setCommand( 0, sw::JRPGCommand::makeAttack( 0 ) ) );
        SW_EXPECT_TRUE( restored.setCommand( 0, sw::JRPGCommand::makeAttack( 0 ) ) );
        _battle.resolveRound();
        restored.resolveRound();
    }
    SW_EXPECT_TRUE( sw::StateBytesTestUtil::hasSameState( _battle, restored ) );
    SW_EXPECT_TRUE( sw::StateBytesTestUtil::hasSameState( _party, restoredParty ) );

    // 시작 전 전투는 파티 없이 왕복한다.
    sw::JRPGBattle fresh{ _catalog, _chart, _judge, _settings, 5 };
    sw::Archive    writtenFresh;
    fresh.writeState( writtenFresh );
    sw::Archive    readingFresh( writtenFresh.getData(), writtenFresh.getSize() );
    sw::JRPGBattle freshTarget{ _catalog, _chart, _judge, _settings, 6 };
    SW_EXPECT_TRUE( freshTarget.readState( readingFresh ) );
}

/**
 * @brief [JRPGRulesTest] 결함: 전투 상태가 적과 진행 값을 보지 않았다. 잠금 전체 -1 은 시전을 터뜨릴 때 0 으로 나눴고, 음수 · 최대를 넘는 HP, 음수 도망 횟수(확률을 깎는다), 음수 보상, 상한을 넘는 콤보, 모르는 주문 명령을 받았다
 */
SW_TEST_CASE_F( JRPGRulesTest, BattleStateRefusals )
{
    SW_REQUIRE_TRUE( _party.addMember( "hero", "Hero", "hero" ) == 0 );
    SW_REQUIRE_TRUE( startBattle( "slime" ) );

    const auto refuses = [this]( auto mutate )
    {
        JRPGFixtureBattle fixture;
        mutate( fixture );
        return readFixture( fixture ) == false && _battle.getEnemies()[0]._hp == 1000;
    };
    SW_EXPECT_TRUE( refuses( []( JRPGFixtureBattle& fixture )
    { fixture._hp = -1; } ) );
    SW_EXPECT_TRUE( refuses( []( JRPGFixtureBattle& fixture )
    { fixture._hp = 1001; } ) );
    SW_EXPECT_TRUE( refuses( []( JRPGFixtureBattle& fixture )
    { fixture._enemyID = "nope"; } ) );
    SW_EXPECT_TRUE( refuses( []( JRPGFixtureBattle& fixture )
    { fixture._castTurnsLeft = -1; } ) );
    SW_EXPECT_TRUE( refuses( []( JRPGFixtureBattle& fixture )
    { fixture._turnsTaken = -1; } ) );
    SW_EXPECT_TRUE( refuses( []( JRPGFixtureBattle& fixture )
    { fixture._lockTotal = -1; } ) ); // 0 으로 나누는 값
    SW_EXPECT_TRUE( refuses( []( JRPGFixtureBattle& fixture )
    { fixture._lockTotal = 1; } ) ); // 슬라임은 잠금이 없다
    SW_EXPECT_TRUE( refuses( []( JRPGFixtureBattle& fixture )
    {
        fixture._enemyID       = "wyrd";
        fixture._castTurnsLeft = 3; // 이 적의 시전은 2 차례다
        fixture._lockTotal     = 2;
    } ) );
    SW_EXPECT_TRUE( refuses( []( JRPGFixtureBattle& fixture )
    {
        fixture._enemyID   = "wyrd";
        fixture._lockCount = 2; // 시전 중이 아닌데 잠금이 남았다
        fixture._lockTotal = 2;
    } ) );
    SW_EXPECT_TRUE( refuses( []( JRPGFixtureBattle& fixture )
    { fixture._commandCount = 2; } ) );
    SW_EXPECT_TRUE( refuses( []( JRPGFixtureBattle& fixture )
    { fixture._commandType = static_cast<sw::JRPGCommandType>( 9 ); } ) );
    SW_EXPECT_TRUE( refuses( []( JRPGFixtureBattle& fixture )
    { fixture._defending = 2; } ) );
    SW_EXPECT_TRUE( refuses( []( JRPGFixtureBattle& fixture )
    {
        fixture._commandType = sw::JRPGCommandType::Spell;
        fixture._commandID   = "nope";
    } ) );
    SW_EXPECT_TRUE( refuses( []( JRPGFixtureBattle& fixture )
    {
        fixture._commandType = sw::JRPGCommandType::Combo;
        fixture._commandID   = "nope";
    } ) );
    SW_EXPECT_TRUE( refuses( []( JRPGFixtureBattle& fixture )
    { fixture._comboPoints = -1; } ) );
    SW_EXPECT_TRUE( refuses( []( JRPGFixtureBattle& fixture )
    { fixture._comboPoints = 10; } ) );
    SW_EXPECT_TRUE( refuses( []( JRPGFixtureBattle& fixture )
    { fixture._round = -1; } ) );
    SW_EXPECT_TRUE( refuses( []( JRPGFixtureBattle& fixture )
    { fixture._fleeAttempts = -1; } ) );
    SW_EXPECT_TRUE( refuses( []( JRPGFixtureBattle& fixture )
    { fixture._rewardExp = -1; } ) );
    SW_EXPECT_TRUE( refuses( []( JRPGFixtureBattle& fixture )
    { fixture._rewardGold = -1; } ) );
    SW_EXPECT_TRUE( refuses( []( JRPGFixtureBattle& fixture )
    { fixture._result = static_cast<sw::MatchResult>( 9 ); } ) );

    // 맞는 시전 상태는 읽히고, 다음 라운드에 터진다.
    JRPGFixtureBattle casting;
    casting._enemyID       = "wyrd";
    casting._lockCount     = 1;
    casting._lockTotal     = 2;
    casting._castTurnsLeft = 1;
    SW_REQUIRE_TRUE( readFixture( casting ) );
    SW_EXPECT_EQUAL( 500, _battle.getEnemies()[0]._hp );
    _battle.resolveRound(); // 읽은 턴 순서가 비어 있어 syncCombatant 가 배우를 다시 넣는다
    SW_EXPECT_EQUAL( 1, countBattleEvents( sw::JRPGBattleEvent::Type::CastReleased ) );
}

/**
 * @brief [JRPGRulesTest] 걸음 조우: 유예 걸음 동안 굴리지 않고, 끄는 값 · 모르는 지역 · 무리 없음 · 가중치 0 은 조우가 없고, 걸음은 센다
 */
SW_TEST_CASE_F( JRPGRulesTest, StepEncounter )
{
    sw::JRPGRandomEncounter walker{ _catalog, 5 };
    SW_EXPECT_EQUAL( sw::JRPGRandomEncounter::kNoEncounterYet, getStepsSinceEncounter( walker ) );

    const sw::JRPGEncounterGroup* pGroup = walker.step( "field" );
    SW_REQUIRE_TRUE( pGroup != nullptr );
    SW_EXPECT_EQUAL( 2u, pGroup->_listEnemyID.size() );
    SW_EXPECT_EQUAL( 0, getStepsSinceEncounter( walker ) );
    SW_EXPECT_TRUE( walker.step( "field" ) == nullptr ); // 유예 1
    SW_EXPECT_TRUE( walker.step( "field" ) == nullptr ); // 유예 2
    SW_EXPECT_TRUE( walker.step( "field" ) != nullptr );

    walker.restartGrace();
    SW_EXPECT_TRUE( walker.step( "field" ) == nullptr );

    const int32 stepsBefore = getTotalSteps( walker );
    SW_EXPECT_TRUE( walker.step( "quiet" ) == nullptr );
    SW_EXPECT_TRUE( walker.step( "nope" ) == nullptr );
    SW_EXPECT_TRUE( walker.step( "empty" ) == nullptr );
    SW_EXPECT_TRUE( walker.step( "weightless" ) == nullptr );
    SW_EXPECT_EQUAL( stepsBefore + 4, getTotalSteps( walker ) );
}

/**
 * @brief [JRPGRulesTest] 걸은 거리로 정하는 조우: 지역이 stepsMax 를 적으면 조우 사이 걸음 수가 늘 [stepsMin, stepsMax] 안이고, 같은 시드면 같은 걸음에서 나며, 유예를 다시 세면(지도 이동 · 쉼터) 그 자리부터 센다
 */
SW_TEST_CASE_F( JRPGRulesTest, DistanceEncounter )
{
    sw::JRPGRandomEncounter walker{ _catalog, 5 };
    walker.restartGrace(); // 판을 열 때처럼 0 걸음에서 센다
    SW_EXPECT_TRUE( walker.step( "cave" ) == nullptr );
    SW_EXPECT_TRUE( walker.step( "cave" ) == nullptr );
    SW_EXPECT_TRUE( walker.step( "cave" ) != nullptr ); // 하한과 상한이 같은 세 걸음
    SW_EXPECT_TRUE( walker.step( "cave" ) == nullptr );
    walker.restartGrace();
    SW_EXPECT_TRUE( walker.step( "cave" ) == nullptr );
    SW_EXPECT_TRUE( walker.step( "cave" ) == nullptr );
    SW_EXPECT_TRUE( walker.step( "cave" ) != nullptr );

    sw::JRPGRandomEncounter first{ _catalog, 9 };
    sw::JRPGRandomEncounter second{ _catalog, 9 };
    first.restartGrace();
    second.restartGrace();
    int32 sinceEncounter = 0;
    int32 encounterCount = 0;
    bool  bEveryInside   = true;
    for ( int32 step = 0; step < 200; ++step )
    {
        const bool bMet = first.step( "wilds" ) != nullptr;
        SW_EXPECT_EQUAL( bMet, second.step( "wilds" ) != nullptr );
        ++sinceEncounter;
        if ( bMet == false )
            continue;
        bEveryInside   = bEveryInside && 2 <= sinceEncounter && sinceEncounter <= 5;
        sinceEncounter = 0;
        ++encounterCount;
    }
    SW_EXPECT_TRUE( bEveryInside );
    SW_EXPECT_TRUE( encounterCount >= 40 ); // 200 걸음을 다섯 걸음 안쪽으로 나눈다
}

/**
 * @brief [JRPGRulesTest] 걸음 조우 상태: 왕복하면 같은 걸음에 같은 무리가 나오고, 음수 걸음은 거절한다
 */
SW_TEST_CASE_F( JRPGRulesTest, StepEncounterState )
{
    sw::JRPGRandomEncounter walker{ _catalog, 5 };
    (void)walker.step( "field" );

    sw::Archive written;
    walker.writeState( written );
    sw::Archive             reading( written.getData(), written.getSize() );
    sw::JRPGRandomEncounter restored{ _catalog, 77 };
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_TRUE( sw::StateBytesTestUtil::hasSameState( walker, restored ) );
    for ( int32 step = 0; step < 8; ++step )
    {
        SW_EXPECT_EQUAL( walker.step( "field" ) == nullptr, restored.step( "field" ) == nullptr );
    }
    SW_EXPECT_TRUE( sw::StateBytesTestUtil::hasSameState( walker, restored ) );

    sw::DeterministicRandom32 random;
    random.setSeed( 3 );
    const auto refuses = [&]( int32 stepsSince, int32 total )
    {
        sw::Archive fixture;
        sw::StateIOTestAccess::writeRandom( fixture, random );
        fixture << stepsSince;
        fixture << total;
        sw::Archive readingFixture( fixture.getData(), fixture.getSize() );
        return restored.readState( readingFixture ) == false;
    };
    SW_EXPECT_TRUE( refuses( -1, 0 ) );
    SW_EXPECT_TRUE( refuses( 0, -1 ) );
    SW_EXPECT_TRUE( refuses( sw::JRPGRandomEncounter::kNoEncounterYet + 1, 0 ) );
    SW_EXPECT_FALSE( refuses( 3, 9 ) );
}

/**
 * @brief [JRPGTest] 같은 곡선과 정의: 능력치 일곱, 비급 단계, 지역, 예시와 같은 형식으로 읽는다
 */
SW_TEST_CASE( JRPGTest, CatalogReadsDefinitions )
{
    sw::JRPGCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kJRPGXML, "JRPGTest" ) );
    SW_EXPECT_EQUAL( 30, catalog.getCurve().getMaxLevel() );
    SW_EXPECT_EQUAL( 100, catalog.getCurve().getXPToNext( 1 ) );

    const sw::JRPGClassDef* pHero = catalog.findClass( "hero" );
    SW_REQUIRE_TRUE( pHero != nullptr );
    SW_EXPECT_EQUAL( 100, pHero->_base[sw::JRPGStat::MaxHP] );
    SW_EXPECT_EQUAL( 10, pHero->_base[sw::JRPGStat::Intellect] );
    SW_EXPECT_EQUAL( 10, pHero->_growth[sw::JRPGStat::MaxHP] );
    SW_EXPECT_EQUAL( 0, catalog.findEnemy( "slime" )->_stats[sw::JRPGStat::Luck] ); // 적지 않은 칸은 0 이다
    SW_EXPECT_EQUAL( 4u, pHero->_listLearn.size() );

    const sw::JRPGEnemyDef* pWyrd = catalog.findEnemy( "wyrd" );
    SW_REQUIRE_TRUE( pWyrd != nullptr );
    SW_EXPECT_EQUAL( 2u, pWyrd->_listLock.size() );
    SW_EXPECT_EQUAL( 2, pWyrd->_castTurns );
    SW_EXPECT_TRUE( catalog.findEnemy( "boss" )->_bBoss );
    SW_EXPECT_EQUAL( sw::JRPGSpellType::Heal, catalog.findSpell( "mend" )->_type );
    SW_EXPECT_EQUAL( sw::JRPGTargetType::All, catalog.findSpell( "blaze" )->_target );
    SW_EXPECT_EQUAL( 3u, catalog.findSkillBook( "pine" )->_listStage.size() );
    SW_EXPECT_NEAR( 1.0, catalog.findArea( "field" )->_rate, 1.0e-5 );
}

/**
 * @brief [JRPGTest] 결함: 손으로 읽는 원소(직업 · 합동기 · 비급 · 적 · 지역)는 겹친 id 가 앞 정의를 말없이 덮어썼다(주석은 "알리고 버린다"). 겹친 id 는 오류이고 파일째 거절한다(카탈로그는 전부 아니면 없음)
 */
SW_TEST_CASE( JRPGTest, DuplicateIDFailsTheLoad )
{
    sw::JRPGCatalog catalog;
    SW_EXPECT_LOG( "GameDataXML.DuplicateID" );
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<JRPGCatalog currency="Rupee">
  <Enemy id="slime" name="First" hp="10"/><Enemy id="slime" name="Second" hp="20"/>
  <Class id="hero" name="First" hp="10"/><Class id="hero" name="Second" hp="20"/>
  <Combo id="c" name="First" members="a,b" power="1"/><Combo id="c" name="Second" members="a,b" power="2"/>
  <Manual id="m" name="First"/><Manual id="m" name="Second"/>
  <Area id="a" rate="0.5"/><Area id="a" rate="0.25"/>
</JRPGCatalog>)",
                                                   "JRPGTest" ) );
    SW_EXPECT_TRUE( catalog.findEnemy( "slime" ) == nullptr );
    SW_EXPECT_TRUE( catalog.findClass( "hero" ) == nullptr );
    SW_EXPECT_TRUE( catalog.findCombo( "c" ) == nullptr );
    SW_EXPECT_TRUE( catalog.findSkillBook( "m" ) == nullptr );
    SW_EXPECT_TRUE( catalog.findArea( "a" ) == nullptr );
}

/**
 * @brief [JRPGTest] 깨진 원소: 음수 능력치 · HP 0 · 멤버 하나인 합동기 · 빈 무리 · 모르는 원소는 원소마다 오류를 남기고 파일째 거절한다(카탈로그는 전부 아니면 없음)
 */
SW_TEST_CASE( JRPGTest, CatalogRefusesBrokenElements )
{
    sw::JRPGCatalog catalog;
    SW_EXPECT_LOG( "JRPGCatalog.IdNeedsHpMore" );
    SW_EXPECT_LOG( "JRPGCatalog.ComboNeedsTwoMore" );
    SW_EXPECT_LOG( "JRPGCatalog.AreaGroupWithoutEnemies" );
    SW_EXPECT_LOG( "JRPGCatalog.AreaStepRangeInverted" );
    SW_EXPECT_LOG( "JRPGCatalog.UnknownStat" );
    SW_EXPECT_LOG( "Xml.UnknownElement" );
    SW_EXPECT_LOG( "XMLFields.RequiredFieldMissing" );
    SW_EXPECT_LOG( "XMLFields.UnknownField" );
    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" );
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<JRPGCatalog currency="Rupee">
  <Enemy id="good" name="Good" hp="10"/>
  <Enemy id="negative" name="Negative" hp="10" str="-1"/>
  <Class id="grown" name="Grown" hp="10"><Growth speed="1"/></Class>
  <Enemy id="deadborn" name="Deadborn" hp="0"/>
  <Class id="deadclass" name="DeadClass" hp="0"/>
  <Combo id="solo" name="Solo" members="a"/>
  <Area id="hollow"><Group weight="1"/></Area>
  <Area id="inverted" stepsMin="5" stepsMax="2"/>
  <Dragon id="x"/>
  <Spell id="unnamed"/>
  <Spell id="typo" name="Typo" mpp="1"/>
  <Spell id="cheap" name="Cheap" mp="-1"/>
</JRPGCatalog>)",
                                                   "JRPGTest" ) );
    SW_EXPECT_TRUE( catalog.findEnemy( "good" ) == nullptr );
    SW_EXPECT_TRUE( catalog.findEnemy( "negative" ) == nullptr );
    SW_EXPECT_TRUE( catalog.findEnemy( "deadborn" ) == nullptr );
    SW_EXPECT_TRUE( catalog.findClass( "deadclass" ) == nullptr );
    SW_EXPECT_TRUE( catalog.findClass( "grown" ) == nullptr );
    SW_EXPECT_TRUE( catalog.findCombo( "solo" ) == nullptr );
    SW_EXPECT_TRUE( catalog.findArea( "hollow" ) == nullptr );
    SW_EXPECT_TRUE( catalog.findArea( "inverted" ) == nullptr );
    SW_EXPECT_TRUE( catalog.findSpell( "unnamed" ) == nullptr );
    SW_EXPECT_TRUE( catalog.findSpell( "typo" ) == nullptr );
    SW_EXPECT_TRUE( catalog.findSpell( "cheap" ) == nullptr );
}

/**
 * @brief [JRPGTest] 서로 가리키는 id: 모르는 주문 · 초식 · 적을 읽은 뒤 알린다.
 *        결함: 적의 시전 주문과 주문의 비급은 보지 않았다 - 오타가 위력 0 으로 터지는 시전, 영원히 열리지 않는 초식이 되었다.
 */
SW_TEST_CASE( JRPGTest, CatalogReportsUnknownReferences )
{
    sw::JRPGCatalog catalog;
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<JRPGCatalog currency="Rupee">
  <Class id="hero" name="Hero" hp="20"><Learn spell="nope"/></Class>
  <Manual id="m" name="M"><Stage technique="nope"/></Manual>
  <Area id="a"><Group enemies="nope"/></Area>
  <Enemy id="e" name="E" hp="10" cast="nope"/>
  <Spell id="s" name="S" manual="nope"/>
</JRPGCatalog>)",
                                                   "JRPGTest" ) );

    // 진 읽기는 아무 항목도 들이지 않는다(StagedRead) - 모르는 주문을 배우는 직업이 파티에 오를 길이 없다.
    SW_EXPECT_TRUE( catalog.findClass( "hero" ) == nullptr );
    SW_EXPECT_TRUE( catalog.findSpell( "s" ) == nullptr );
}

/**
 * @brief [JRPGRulesTest] 결정성: 같은 명령이면 행동 순서 · 물리 피해 · 주문(난수 폭) · 회복 · 합동기 · 방어가 같은 바이트를 내고, 중간 저장에서 이어도 같다
 */
SW_TEST_CASE_F( JRPGRulesTest, BattleDeterminism )
{
    const auto setup = [this]( JRPGBattleRun& run ) -> bool
    {
        run._inventory.emplace( _itemCatalog, 5 );
        run._party.emplace( _catalog, _itemCatalog, *run._inventory, run._wallet );
        if ( run._party->addMember( "hero", "Hero", "hero" ) != 0 || run._party->addMember( "mage", "Mage", "mage" ) != 1 )
            return false;
        run._battle.emplace( _catalog, _chart, _judge, _settings, 7 );
        run._battle->setTimingInput( &_timing );
        const sw::vector<sw::hashed_string> listEnemy{ sw::hashed_string( "slime" ), sw::hashed_string( "brittle" ) };
        return run._battle->start( *run._party, listEnemy );
    };
    const auto step = []( JRPGBattleRun& run, int32 stepIndex )
    {
        const int32           target = stepIndex % 2;
        const sw::JRPGCommand hero   = stepIndex % 5 == 0  ? sw::JRPGCommand::makeSpell( "flare", target )
                                     : stepIndex % 11 == 4 ? sw::JRPGCommand::makeSpell( "mend", 1 )
                                     : stepIndex % 7 == 3  ? sw::JRPGCommand::makeDefend()
                                                           : sw::JRPGCommand::makeAttack( target );
        const sw::JRPGCommand mage   = stepIndex % 6 == 2 ? sw::JRPGCommand::makeCombo( "eclipse", target )
                                     : stepIndex % 3 == 0 ? sw::JRPGCommand::makeSpell( "flare", target )
                                                          : sw::JRPGCommand::makeAttack( target );
        (void)run._battle->setCommand( 0, hero ); // MP · 포인트가 모자라면 거절된다 — 그 길도 같은 판을 낸다
        (void)run._battle->setCommand( 1, mage );
        run._battle->resolveRound();
    };
    SW_EXPECT_TRUE( sw::StateBytesTestUtil::isDeterministic<JRPGBattleRun>( setup, step, 120 ) );
}

/**
 * @brief [JRPGTest] 차례 난수의 씨앗이 `시드 ^ 상수` 이면 시드가 그 상수일 때 0(난수의 고정점)이라 단언에 걸린다 — 어느 시드로도 연다
 */
SW_TEST_CASE( JRPGTest, SurvivesSeedEqualToMixConstant )
{
    const sw::JRPGCatalog  catalog{};
    const sw::ElementChart chart{};
    const sw::TimingJudge  judge{};
    const sw::JRPGBattle   battle{ catalog, chart, judge, sw::JRPGBattleRules{}, 0x27d4eb2fu };
    SW_EXPECT_TRUE( battle.getResult() == sw::MatchResult::Ongoing );
}

/** @brief [JRPGTest] 자원 주문은 모자라면 거절하고, 공격으로 모은 것을 모두 쓴다 — 전투 상태 바이트는 직업의 상한을 넘는 자원을 거절한다 */
SW_TEST_CASE_F( JRPGRulesTest, ResourceSpellSpendsTheWholeGauge )
{
    SW_REQUIRE_TRUE( _party.addMember( "adept", "Adept", "adept" ) == 0 );
    SW_REQUIRE_TRUE( startBattle( "slime" ) );
    SW_EXPECT_EQUAL( 0, _battle.getResource( 0 ) );
    SW_EXPECT_FALSE( _battle.setCommand( 0, sw::JRPGCommand::makeSpell( "surge", 0 ) ) );
    SW_REQUIRE_TRUE( _battle.setCommand( 0, sw::JRPGCommand::makeAttack( 0 ) ) );
    _battle.resolveRound();
    SW_EXPECT_EQUAL( 1, _battle.getResource( 0 ) );
    SW_REQUIRE_TRUE( _battle.setCommand( 0, sw::JRPGCommand::makeSpell( "surge", 0 ) ) );
    _battle.resolveRound();
    SW_EXPECT_EQUAL( 0, _battle.getResource( 0 ) );

    sw::test::ReflectedFieldRead::edit<sw::vector<int32>>( _battle, "_listResource" )[0] = 3; // 상한 2
    sw::Archive written;
    _battle.writeState( written );
    SW_EXPECT_FALSE( sw::StateBytesTestUtil::readFrom( written, _battle ) );
}

/** @brief [JRPGTest] 부직업의 주문을 쓸 수 있고, 장신구 패시브는 낀 동안 · 직업 패시브는 끼운 뒤에 효과가 나며, 모르는 패시브를 끼운 파티 상태는 거절한다 */
SW_TEST_CASE_F( JRPGRulesTest, SubJobSpellsAndPassives )
{
    SW_REQUIRE_TRUE( _party.addMember( "mage", "Mage", "mage" ) == 0 );
    SW_EXPECT_FALSE( _party.canUseSpell( 0, "surge" ) );
    SW_EXPECT_TRUE( _party.setSubClass( 0, "mage" ) == sw::JRPGClassChangeResult::SameClass );
    SW_REQUIRE_TRUE( _party.setSubClass( 0, "adept" ) == sw::JRPGClassChangeResult::Ok );
    SW_EXPECT_TRUE( _party.canUseSpell( 0, "surge" ) );

    sw::vector<sw::hashed_string> listTraining;
    _party.collectTrainingPassive( 0, listTraining );
    SW_REQUIRE_EQUAL( 1u, listTraining.size() ); // mage 의 kindle 만 — 장신구는 끼지 않았다
    SW_EXPECT_EQUAL( 0.0f, _party.sumPassive( 0, sw::JRPGPassiveEffect::BoostStart ) );
    _party.setPassive( 0, listTraining );
    SW_EXPECT_EQUAL( 2.0f, _party.sumPassive( 0, sw::JRPGPassiveEffect::BoostStart ) );

    SW_REQUIRE_TRUE( _inventory.addItem( "charm", 1 ) == 1 );
    SW_REQUIRE_TRUE( _party.getMember( 0 ).requireEquipment().equipFromInventory( _inventory, 0 ) == sw::EquipResult::Ok );
    SW_EXPECT_EQUAL( 1.0f, _party.sumPassive( 0, sw::JRPGPassiveEffect::FollowUp ) );

    sw::Archive written;
    _party.writeState( written );
    SW_EXPECT_TRUE( sw::StateBytesTestUtil::readFrom( written, _party ) );
    sw::vector<sw::hashed_string> listUnknown;
    listUnknown.push_back( "nothing" );
    _party.setPassive( 0, listUnknown );
    sw::Archive broken;
    _party.writeState( broken );
    SW_EXPECT_FALSE( sw::StateBytesTestUtil::readFrom( broken, _party ) );
}

SW_TEST_FILE_END()
