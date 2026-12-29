#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다
#include "pch.h"

#include "Core/Event/EventBuffer.h"
#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/Component/SRPGGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/GridReachability.h"
#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/SRPGBattlefield.h"
#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/SRPGCampaign.h"
#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/SRPGCatalog.h"
#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/SRPGCombatResult.h"
#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/SRPGCommanderAI.h"
#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/RunMap.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestSRPGRules )
using namespace sw;

namespace
{
    /** @struct SRPGGameModeComponentTestAccess @brief `SRPGGameModeComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SRPGGameModeComponentTestAccess
    {
        static constexpr const utf8* kIsMapFriendlyFire = "isMapFriendlyFire";

        static bool isMapFriendlyFire( const GameObjectManager* pManager, const SRPGRules& rules ) { return test::ReflectedMethod<bool( const GameObjectManager*, const SRPGRules& )>::callStatic<SRPGGameModeComponent>( kIsMapFriendlyFire, pManager, rules ); }
    };

    /** @struct SRPGCommanderAITestAccess @brief `SRPGCommanderAI` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SRPGCommanderAITestAccess
    {
        static constexpr const utf8* kTryMakePlan = "tryMakePlan";
        static constexpr const utf8* kRunUnit     = "runUnit";

        static bool tryMakePlan( const SRPGCommanderAI& self, const SRPGBattlefield& field, int32 unitIndex, SRPGCommanderAIPlan& outPlan ) { return test::ReflectedMethod<bool( const SRPGBattlefield&, int32, SRPGCommanderAIPlan& )>::call( self, kTryMakePlan, field, unitIndex, outPlan ); }
        static bool runUnit( const SRPGCommanderAI& self, SRPGBattlefield& field, int32 unitIndex, SRPGCombatResult* pOutResult = nullptr ) { return test::ReflectedMethod<bool( SRPGBattlefield&, int32, SRPGCombatResult* )>::call( self, kRunUnit, field, unitIndex, pOutResult ); }
    };

    /** @struct SRPGBattlefieldTestAccess @brief `SRPGBattlefield` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SRPGBattlefieldTestAccess
    {
        static constexpr const utf8* kSetTerrain        = "setTerrain";
        static constexpr const utf8* kCollectMapCells   = "collectMapCells";
        static constexpr const utf8* kFindTerrainAt     = "findTerrainAt";
        static constexpr const utf8* kComputeAptitude   = "computeAptitude";
        static constexpr const utf8* kComputeForecast   = "computeForecast";
        static constexpr const utf8* kFindCounterWeapon = "findCounterWeapon";

        static bool                  setTerrain( SRPGBattlefield& self, const int2& cell, const hashed_string& terrainID ) { return test::ReflectedMethod<bool( const int2&, const hashed_string& )>::call( self, kSetTerrain, cell, terrainID ); }
        static bool                  collectMapCells( const SRPGBattlefield& self, int32 unitIndex, int32 weaponIndex, const int2& aimCell, vector<int2>& outListCell ) { return test::ReflectedMethod<bool( int32, int32, const int2&, vector<int2>& )>::call( self, kCollectMapCells, unitIndex, weaponIndex, aimCell, outListCell ); }
        static const SRPGTerrainDef* findTerrainAt( const SRPGBattlefield& self, const int2& cell ) { return test::ReflectedMethod<const SRPGTerrainDef*( const int2& )>::call( self, kFindTerrainAt, cell ); }
        static int32                 computeAptitude( const SRPGBattlefield& self, const SRPGBattlefield::Unit& unit, const int2& cell ) { return test::ReflectedMethod<int32( const SRPGBattlefield::Unit&, const int2& )>::call( self, kComputeAptitude, unit, cell ); }
        static SRPGWeaponStatus      computeForecast( const SRPGBattlefield& self, int32 attackerIndex, int32 weaponIndex, int32 defenderIndex, SRPGBattlefield::Forecast& outForecast ) { return test::ReflectedMethod<SRPGWeaponStatus( int32, int32, int32, SRPGBattlefield::Forecast& )>::call( self, kComputeForecast, attackerIndex, weaponIndex, defenderIndex, outForecast ); }
        static optional<int32>       findCounterWeapon( const SRPGBattlefield& self, int32 defenderIndex, int32 attackerIndex, const int2& attackerCell ) { return test::ReflectedMethod<optional<int32>( int32, int32, const int2& )>::call( self, kFindCounterWeapon, defenderIndex, attackerIndex, attackerCell ); }
    };
} // namespace

// 택틱스 SRPG 키트의 규칙: 전투 공식(명중 · 피해 · 크리티컬), 공격 순서(반격 · 지원 · 동기 · MAP), 전장(지형 · 이동 · ZOC · 차례 · 개발), AI 계획, 승패, 로그라이트 지도와 캠페인, 카탈로그 오류, 상태 바이트의 범위 검사.
// 숫자가 정확히 떨어지도록 능력치 0 인 파일럿과 명중 100 · 크리티컬 0 인 무기(sure)를 쓴다. 땅 빌리기(`claimLand`)는 기반 쪽이라 보지 않는다. 키트 Game_TacticsSRPG(nogpu).

namespace
{
    // SRPGCampaign 의 PROPERTY( RuntimeState ) 칸 이름
    constexpr const utf8* kInMissionField = "_bInMission";

    bool isInMission( const sw::SRPGCampaign& campaign )
    { return sw::test::ReflectedFieldRead::read<uint8>( campaign, kInMissionField ) == SW_TRUE; }

    /** @brief 규칙(`<Rules>`)의 속성 글입니다. 규칙 칸은 모두 필수라, 칸을 더하면 이 한 곳에 적는다(`makeRulesXML` 이 원소로 감싼다). 새 규칙은 꺼진 값이다. */
    constexpr const utf8* kSRPGRuleAttributes = R"(baseHit="70" baseCrit="5" critPercent="150" minimumDamage="10" sizeHitStep="5" moraleStart="100" moraleMin="50" moraleMax="150" moraleOnHit="2" moraleOnKill="5" moraleOnEvade="3" moraleOnDamaged="1" supportDefenseReduction="50" syncDamagePercent="50" dodgePerCell="5" dodgeMax="30" xpHit="10" xpKill="30" xpLevelStep="2" turnMode="Phases" zoneOfControl="false" supportAttack="true" supportDefense="true" syncAttack="false" moveDodge="false" mapFriendlyFire="false" heightHitBonus="10" climbLimit="1" fallDamage="300" surfaceDamage="200" extraActionLimit="0" drawCost="0")";

    /** @brief 규칙 줄입니다. @p extraAttributes 는 테스트마다 다른 칸(원소 표 경로)을 덧붙인다. */
    sw::string makeRulesXML( sw::string_view extraAttributes = {} )
    {
        sw::string xml = "<Rules ";
        xml.append( sw::string_view{ kSRPGRuleAttributes } );
        xml.append( sw::string_view{ " " } );
        xml.append( extraAttributes );
        xml.append( sw::string_view{ "/>" } );
        return xml;
    }

    /** @brief 규칙 칸을 바꾼 규칙 줄입니다. 규칙은 카탈로그를 읽을 때만 들어오므로 바꾼 값은 `<Rules>` 로 다시 쓴다. */
    sw::string makeRulesXML( const sw::SRPGRules& rules )
    {
        sw::XMLDocument   document;
        const sw::XMLNode rulesNode = document.appendRoot( "Rules" );
        sw::XMLFields::writeEveryField( rulesNode, rules );
        sw::string xml = rulesNode.toString();
        return xml;
    }

    /** @brief 규칙 줄을 뺀 카탈로그의 나머지입니다(`makeCatalogXML` 이 규칙 줄을 앞에 붙인다). */
    constexpr const utf8* kSRPGBodyXML = R"(
  <PilotCurve base="100" exponent="0" maxLevel="30"/>
  <UnitCurve base="10" exponent="0" maxLevel="10"/>
  <Terrain id="plain" name="Plain"/>
  <Terrain id="forest" name="Forest" cost="2 1 -1 -1" defense="20" evasion="10"/>
  <Terrain id="wall" name="Wall" cost="-1 -1 -1 -1"/>
  <Terrain id="lake" name="Lake" domain="Water"/>
  <Terrain id="void" name="Void" domain="Space"/>
  <Weapon id="rifle" name="Rifle" minRange="1" maxRange="3" power="2000" hit="10" crit="5" en="10" ammo="2"/>
  <Weapon id="saber" name="Saber" type="Melee" maxRange="1" power="3000"/>
  <Weapon id="cannon" name="Cannon" minRange="2" maxRange="5" power="4000" en="10" morale="120" postMove="false" counter="false"/>
  <Weapon id="beam" name="Beam" map="Self" pattern="1,0 2,0" power="2000" hit="999" crit="-999" en="20"/>
  <Weapon id="bomb" name="Bomb" map="Target" pattern="0,0 1,0" minRange="2" maxRange="4" power="2000" hit="999" crit="-999" ammo="1"/>
  <Weapon id="sure" name="Sure" maxRange="3" power="2000" hit="999" crit="-999"/>
  <Weapon id="surecrit" name="SureCrit" maxRange="3" power="2000" hit="999" crit="999"/>
  <Weapon id="long" name="Long" maxRange="6" power="2000" hit="999" crit="-999" counter="false"/>
  <Weapon id="pea" name="Pea" maxRange="3" power="100" hit="999" crit="-999"/>
  <Weapon id="fixed" name="Fixed" maxRange="2" power="2000" hit="999" crit="-999" postMove="false"/>
  <Unit id="gm" name="GM" hp="3000" en="100" move="3" armor="500" mobility="10" aptitude="A A None B" weapons="rifle,saber,cannon,beam,bomb"><Develop unitID="gundam" requiredLevel="2"/></Unit>
  <Unit id="gundam" name="Gundam" hp="5000" en="200" move="4" armor="800" weapons="sure"/>
  <Unit id="striker" name="Striker" hp="3000" en="50" move="3" armor="500" weapons="sure,surecrit,long"/>
  <Unit id="runner" name="Runner" hp="3000" en="50" move="3" armor="500" weapons="sure" drawWeight="3"/>
  <Unit id="tender" name="Tender" hp="3000" en="0" move="3" armor="500" supportRepair="400" supportSupply="30" drawWeight="1"/>
  <Unit id="weak" name="Weak" hp="3000" en="50" move="3" armor="500" weapons="pea,sure"/>
  <Unit id="fixer" name="Fixer" hp="3000" en="50" move="3" armor="500" weapons="fixed"/>
  <Unit id="dummy" name="Dummy" hp="3000" en="0" move="3" armor="500"/>
  <Unit id="big" name="Big" hp="3000" en="0" move="3" armor="500" size="LL"/>
  <Unit id="heavy" name="Heavy" hp="3000" en="0" move="3" armor="99999"/>
  <Pilot id="rookie" name="Rookie" shooting="0" melee="0" reaction="0" awaken="0" defense="0">
    <Growth shooting="0" melee="0" reaction="0" awaken="0" defense="0"/>
  </Pilot>
  <Pilot id="ace" name="Ace" shooting="50" melee="0" reaction="20" awaken="10" defense="0">
    <Growth shooting="10" melee="0" reaction="0" awaken="0" defense="0"/>
  </Pilot>
</SRPGCatalog>)";

    /** @brief 규칙 줄 @p rulesXML 과 나머지 @p bodyXML(닫는 태그까지, 기본은 `kSRPGBodyXML`)로 카탈로그 글을 만듭니다. */
    sw::string makeCatalogXML( const sw::string& rulesXML, sw::string_view bodyXML = kSRPGBodyXML )
    {
        sw::string xml = "<SRPGCatalog>\n";
        xml.append( sw::string_view{ rulesXML } );
        xml.append( bodyXML );
        return xml;
    }

    /** @brief 카탈로그와 전장 하나입니다. 지원은 꺼 두고 숫자를 그대로 봅니다. */
    struct SRPGRulesTest
    {
        sw::SRPGCatalog                             _catalog{};
        sw::vector<sw::unique_ptr<sw::SRPGCatalog>> _listRuleCatalog{}; ///< `makeField` 가 규칙마다 읽는 카탈로그다(전장이 주소를 빌리므로 힙에 둔다)
        sw::optional<sw::SRPGBattlefield>           _field{};           ///< `open` 이 연다(카탈로그 없는 전장은 형식으로 없다)
        sw::SRPGRules                               _settings{};
        sw::ConsumerToken                           _consumerToken{};
        sw::vector<sw::SRPGEvent>                   _listEvent{};

        SRPGRulesTest()
        {
            SW_REQUIRE_TRUE( _catalog.loadFromDetachedText( makeCatalogXML( makeRulesXML() ).c_str(), "SRPGTest" ) );
            _settings                  = _catalog.getRules(); // 칸 하나씩 바꿔 보는 테스트는 열기 전에 카탈로그 규칙으로 되돌려 쓴다
            _settings._bSupportAttack  = false;
            _settings._bSupportDefense = false;
            open();
        }

        void open( int32 width = 8, int32 height = 8 )
        {
            _field = makeField( width, height, "plain", _settings, 7 );
            SW_REQUIRE_TRUE( _field->makeEventPoller().claim( _consumerToken ) );
        }

        /** @brief 바꾼 규칙을 `<Rules>` 로 써서 읽은 카탈로그로 전장을 엽니다. 카탈로그는 전장마다 따로라 앞서 연 전장은 그대로다. */
        sw::SRPGBattlefield makeField( int32 width, int32 height, const sw::hashed_string& defaultTerrain, const sw::SRPGRules& settings, uint32 seed )
        {
            sw::unique_ptr<sw::SRPGCatalog> pCatalog = sw::make_unique<sw::SRPGCatalog>();
            SW_EXPECT_TRUE( pCatalog->loadFromDetachedText( makeCatalogXML( makeRulesXML( settings ) ).c_str(), "SRPGTest" ) );
            _listRuleCatalog.push_back( std::move( pCatalog ) );
            return sw::SRPGBattlefield( *_listRuleCatalog.back(), width, height, *_listRuleCatalog.back()->findTerrain( defaultTerrain ), seed );
        }

        sw::expected<int32> place( const sw::hashed_string& unitID, int32 team, const sw::int2& cell ) { return _field->addUnit( unitID, "rookie", team, cell ); }

        int32 countEvents( sw::SRPGEvent::Type type )
        {
            _field->makeEventPoller().takeAll( _consumerToken, _listEvent );
            int32 count = 0;
            for ( const sw::SRPGEvent& event : _listEvent )
            {
                count += event._type == type ? 1 : 0;
            }
            return count;
        }

        sw::SRPGBattlefield::Unit& unit( int32 index ) { return *_field->getMutableUnit( index ); }

        /**
         * @brief 유닛 하나인 1x1 전장의 상태를 읽습니다. 형식이 맞으면 결과는 값의 범위만 가른다.
         * @details 바이트는 다른 전장의 `writeState` 로 쓰고 유닛 칸만 바꾼다. 쓰기는 값을 검사하지 않으니 깨진 값도 그대로 실린다.
         *          바이트를 손으로 베끼면 배치(팀 칸 폭, 리플렉션 칸)가 바뀔 때 픽스처만 낡는다.
         */
        bool readFixture( int32 hp, int32 en, int32 morale, int32 dodge, int32 rosterIndex, int32 team, const sw::int2& cell )
        {
            sw::SRPGBattlefield       source    = makeField( 1, 1, "plain", _settings, 3 );
            const sw::expected<int32> unitIndex = source.addUnit( "dummy", "rookie", sw::kPlayerTeam, sw::int2{ 0, 0 } );
            if ( unitIndex.has_value() == false )
                return false; // 맞는 값을 읽는 첫 검사가 드러낸다
            sw::SRPGBattlefield::Unit& broken = *source.getMutableUnit( *unitIndex );
            broken._hp           = hp;
            broken._en           = en;
            broken._morale       = morale;
            broken._dodge        = dodge;
            broken._rosterIndex  = rosterIndex;
            broken._team         = team;
            broken._cell         = cell;
            sw::Archive written;
            source.writeState( written );
            return sw::StateBytesTestUtil::readFrom( written, *_field );
        }
    };

    /** @brief 지도 설정을 만듭니다. */
    struct SRPGTestUtil
    {
        static sw::RunMapRules makeMapSettings( int32 floors, int32 columns, int32 paths )
        {
            sw::RunNodeRule rule;
            rule._type = "Battle";
            sw::RunMapRules settings;
            settings._floorCount  = floors;
            settings._columnCount = columns;
            settings._pathCount   = paths;
            settings._listRule.push_back( rule );
            return settings;
        }
    };

    struct SRPGCommanderTestUtil
    {
        /** @brief 씬 데이터(`kit_demo_tactics.scene.xml`)와 같은 지휘관 가중치입니다(코드에는 기본값이 없다). */
        static sw::SRPGCommanderAIRules makeSettings()
        {
            sw::SRPGCommanderAIRules settings;
            settings._counterRiskPercent = 100;
            settings._killBonus          = 1000;
            settings._commanderBonus     = 500;
            return settings;
        }

        /** @brief @p team 의 페이즈를 `runNext` 로 끝까지 돌리고 움직인 수를 반환합니다. */
        static int32 runPhase( const sw::SRPGCommanderAI& ai, sw::SRPGBattlefield& field, int32 team )
        {
            int32       movedCount = 0;
            const int32 limit      = field.countAlive( team );
            while ( movedCount < limit && ai.runNext( field, team ) )
            {
                ++movedCount;
            }
            return movedCount;
        }
    };
} // namespace

/**
 * @brief [SRPGRulesTest] 공식: 위력 × 능력치 × 적성 × 기력 - 방어(지형 포함), 명중과 크리티컬의 항목들, 최소 피해와 비율, 범위 자르기
 */
SW_TEST_CASE_F( SRPGRulesTest, StrikeFormula )
{
    open();
    SW_REQUIRE_TRUE( SRPGBattlefieldTestAccess::setTerrain( *_field, sw::int2{ 3, 0 }, "forest" ) );
    SW_REQUIRE_TRUE( SRPGBattlefieldTestAccess::setTerrain( *_field, sw::int2{ 0, 3 }, "lake" ) );
    const int32 rookie = place( "gm", sw::kPlayerTeam, sw::int2{ 0, 0 } ).value();
    const int32 ace    = _field->addUnit( "gm", "ace", sw::kPlayerTeam, sw::int2{ 1, 1 } ).value();
    const int32 onLake = place( "gm", sw::kPlayerTeam, sw::int2{ 0, 3 } ).value();
    const int32 plainT = place( "gm", sw::kEnemyTeam, sw::int2{ 1, 0 } ).value();
    const int32 forest = place( "gm", sw::kEnemyTeam, sw::int2{ 3, 0 } ).value();
    const int32 bigT   = place( "big", sw::kEnemyTeam, sw::int2{ 4, 0 } ).value();
    const int32 heavyT = place( "heavy", sw::kEnemyTeam, sw::int2{ 5, 0 } ).value();
    const int32 keen   = place( "striker", sw::kPlayerTeam, sw::int2{ 6, 6 } ).value();
    const auto  strike = [this]( int32 attacker, int32 weapon, int32 defender, int32 percent = 100 )
    { return _field->computeStrike( attacker, unit( attacker )._cell, weapon, defender, unit( defender )._cell, percent ); };

    const sw::SRPGStrikePreview base = strike( rookie, 0, plainT ); // 소총: 2000 - 500, 명중 70 + 10 - 운동성 10, 크리티컬 5 + 5
    SW_EXPECT_EQUAL( 1500, base._damage );
    SW_EXPECT_EQUAL( 2250, base._critDamage );
    SW_EXPECT_EQUAL( 70, base._hit );
    SW_EXPECT_EQUAL( 10, base._crit );

    const sw::SRPGStrikePreview pilot = strike( ace, 0, plainT ); // 사격 50, 반응 20, 각성 10
    SW_EXPECT_EQUAL( 2500, pilot._damage );
    SW_EXPECT_EQUAL( 90, pilot._hit );
    SW_EXPECT_EQUAL( 15, pilot._crit );
    SW_EXPECT_EQUAL( 2500, strike( ace, 1, plainT )._damage ); // 격투 무기는 격투 능력치(0)를 쓴다: 3000 - 500

    unit( ace )._pilotLevel.setLevel( _catalog.getPilotCurve(), 3 );
    SW_EXPECT_EQUAL( 2900, strike( ace, 0, plainT )._damage ); // 사격 50 + 10 × 2

    const sw::SRPGStrikePreview defended = strike( rookie, 0, forest ); // 방어 500 × 120%, 회피 10
    SW_EXPECT_EQUAL( 1400, defended._damage );
    SW_EXPECT_EQUAL( 60, defended._hit );

    const sw::SRPGStrikePreview water = strike( onLake, 0, plainT ); // 수중 적성 B(90): 공격력 1800, 명중 × 90%
    SW_EXPECT_EQUAL( 1300, water._damage );
    SW_EXPECT_EQUAL( 63, water._hit );

    SW_EXPECT_EQUAL( 90, strike( rookie, 0, bigT )._hit ); // 크기 차 2 × 5, 운동성 0

    unit( plainT )._dodge = 15;
    SW_EXPECT_EQUAL( 55, strike( rookie, 0, plainT )._hit );
    unit( plainT )._dodge = 0;

    unit( rookie )._morale = 150;
    SW_EXPECT_EQUAL( 2500, strike( rookie, 0, plainT )._damage );
    unit( rookie )._morale = 100;

    const sw::SRPGStrikePreview floorDamage = strike( rookie, 0, heavyT, 50 ); // 최소 10 × 50%
    SW_EXPECT_EQUAL( 5, floorDamage._damage );
    SW_EXPECT_EQUAL( 7, floorDamage._critDamage );
    SW_EXPECT_EQUAL( 0, strike( rookie, 0, plainT, -30 )._damage ); // 음수 비율은 0

    SW_EXPECT_EQUAL( 100, strike( keen, 0, plainT )._hit );
    SW_EXPECT_EQUAL( 0, strike( keen, 0, plainT )._crit );
    SW_EXPECT_EQUAL( 100, strike( keen, 1, plainT )._crit );

    SW_EXPECT_FALSE( _field->computeStrike( -1, sw::int2{}, 0, plainT, unit( plainT )._cell ).isValid() );
    SW_EXPECT_FALSE( strike( rookie, 9, plainT ).isValid() );
}

/**
 * @brief [SRPGRulesTest] 무기를 쓸 수 있는지: EN · 탄 · 기력 · 이동 뒤 · 없는 번호, 예측의 표적 · 사거리 · MAP 병기 거절
 */
SW_TEST_CASE_F( SRPGRulesTest, WeaponStatusAndForecastRefusals )
{
    open();
    const int32   attacker   = place( "gm", sw::kPlayerTeam, sw::int2{ 0, 0 } ).value();
    const int32   ally       = place( "dummy", sw::kPlayerTeam, sw::int2{ 0, 1 } ).value();
    const int32   closeFoe   = place( "dummy", sw::kEnemyTeam, sw::int2{ 1, 0 } ).value();
    const int32   distantFoe = place( "dummy", sw::kEnemyTeam, sw::int2{ 7, 7 } ).value();
    sw::SRPGBattlefield::Unit& shooter    = unit( attacker );

    SW_EXPECT_EQUAL( sw::SRPGWeaponStatus::InvalidWeapon, _field->computeWeaponStatus( shooter, 9, false ) );
    SW_EXPECT_EQUAL( sw::SRPGWeaponStatus::InvalidWeapon, _field->computeWeaponStatus( shooter, -1, false ) );
    SW_EXPECT_EQUAL( sw::SRPGWeaponStatus::Ok, _field->computeWeaponStatus( shooter, 0, false ) );
    shooter._en = 9;
    SW_EXPECT_EQUAL( sw::SRPGWeaponStatus::NotEnoughEnergy, _field->computeWeaponStatus( shooter, 0, false ) );
    shooter._en = 10; // 딱 맞으면 된다
    SW_EXPECT_EQUAL( sw::SRPGWeaponStatus::Ok, _field->computeWeaponStatus( shooter, 0, false ) );
    shooter._listAmmo[0] = 0;
    SW_EXPECT_EQUAL( sw::SRPGWeaponStatus::NoAmmo, _field->computeWeaponStatus( shooter, 0, false ) );
    shooter._listAmmo[0] = 2;
    SW_EXPECT_EQUAL( sw::SRPGWeaponStatus::LowMorale, _field->computeWeaponStatus( shooter, 2, false ) );
    shooter._morale = 120;
    SW_EXPECT_EQUAL( sw::SRPGWeaponStatus::Ok, _field->computeWeaponStatus( shooter, 2, false ) );
    SW_EXPECT_EQUAL( sw::SRPGWeaponStatus::NotAfterMove, _field->computeWeaponStatus( shooter, 2, true ) );

    shooter._en = 100;
    sw::SRPGBattlefield::Forecast forecast;
    SW_EXPECT_EQUAL( sw::SRPGWeaponStatus::InvalidTarget, SRPGBattlefieldTestAccess::computeForecast( *_field, attacker, 0, ally, forecast ) ); // 아군
    SW_EXPECT_EQUAL( sw::SRPGWeaponStatus::InvalidTarget, SRPGBattlefieldTestAccess::computeForecast( *_field, attacker, 0, 99, forecast ) );
    SW_EXPECT_EQUAL( sw::SRPGWeaponStatus::InvalidTarget, SRPGBattlefieldTestAccess::computeForecast( *_field, 99, 0, closeFoe, forecast ) );
    SW_EXPECT_EQUAL( sw::SRPGWeaponStatus::OutOfRange, SRPGBattlefieldTestAccess::computeForecast( *_field, attacker, 0, distantFoe, forecast ) );
    SW_EXPECT_EQUAL( sw::SRPGWeaponStatus::OutOfRange, SRPGBattlefieldTestAccess::computeForecast( *_field, attacker, 2, closeFoe, forecast ) );    // 최소 사거리 2
    SW_EXPECT_EQUAL( sw::SRPGWeaponStatus::InvalidWeapon, SRPGBattlefieldTestAccess::computeForecast( *_field, attacker, 3, closeFoe, forecast ) ); // MAP 병기
    SW_EXPECT_EQUAL( sw::SRPGWeaponStatus::Ok, SRPGBattlefieldTestAccess::computeForecast( *_field, attacker, 0, closeFoe, forecast ) );

    unit( closeFoe )._bAlive = SW_FALSE;
    SW_EXPECT_EQUAL( sw::SRPGWeaponStatus::InvalidTarget, SRPGBattlefieldTestAccess::computeForecast( *_field, attacker, 0, closeFoe, forecast ) );
}

/**
 * @brief [SRPGRulesTest] 공격 한 번: 피해 · EN과 탄 · 공격 표시 · 기력 · 경험치. 다시 공격하거나 차례가 아니면 아무것도 바꾸지 않는다
 */
SW_TEST_CASE_F( SRPGRulesTest, ExecuteAttackAppliesEverything )
{
    open();
    const int32 attacker = place( "striker", sw::kPlayerTeam, sw::int2{ 0, 0 } ).value();
    const int32 rifleman = place( "gm", sw::kPlayerTeam, sw::int2{ 0, 1 } ).value();
    const int32 target   = place( "dummy", sw::kEnemyTeam, sw::int2{ 1, 0 } ).value();
    _field->startBattle();

    sw::SRPGCombatResult result;
    SW_EXPECT_EQUAL( sw::SRPGWeaponStatus::CannotAct, _field->executeAttack( target, 0, attacker, result ) ); // 적 차례가 아니다

    SW_REQUIRE_EQUAL( sw::SRPGWeaponStatus::Ok, _field->executeAttack( attacker, 0, target, result ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), result._listStrike.size() ); // 표적은 무기가 없어 반격이 없다
    SW_EXPECT_EQUAL( sw::SRPGStrikeRole::Main, result._listStrike[0]._role );
    SW_EXPECT_TRUE( result._listStrike[0]._bHit == SW_TRUE );
    SW_EXPECT_EQUAL( 1500, result._listStrike[0]._damage );
    SW_EXPECT_EQUAL( 1500, unit( target )._hp );
    SW_EXPECT_TRUE( unit( attacker )._bAttacked == SW_TRUE );
    SW_EXPECT_TRUE( unit( attacker )._bMoved == SW_TRUE );
    SW_EXPECT_EQUAL( 102, unit( attacker )._morale );
    SW_EXPECT_EQUAL( 101, unit( target )._morale );
    SW_EXPECT_EQUAL( 2, unit( attacker )._unitLevel.getLevel() ); // 맞힌 경험치 10 — 기체 곡선 10
    SW_EXPECT_EQUAL( 1, countEvents( sw::SRPGEvent::Type::UnitLevelUp ) );
    SW_EXPECT_EQUAL( 1, countEvents( sw::SRPGEvent::Type::Hit ) );

    SW_EXPECT_EQUAL( sw::SRPGWeaponStatus::CannotAct, _field->executeAttack( attacker, 0, target, result ) );
    SW_EXPECT_TRUE( result._listStrike.empty() );
    SW_EXPECT_EQUAL( 1500, unit( target )._hp );

    SW_REQUIRE_EQUAL( sw::SRPGWeaponStatus::Ok, _field->executeAttack( rifleman, 0, target, result ) );
    SW_EXPECT_EQUAL( 90, unit( rifleman )._en );
    SW_EXPECT_EQUAL( 1, unit( rifleman )._listAmmo[0] );
}

/**
 * @brief [SRPGRulesTest] 크리티컬은 배율을 곱하고 격파는 격파 경험치 · 기력을 더한다. 격파하면 반격이 없고 슬롯은 남으며 그 셀은 빈다
 */
SW_TEST_CASE_F( SRPGRulesTest, CritAndKill )
{
    open();
    const int32 attacker = place( "striker", sw::kPlayerTeam, sw::int2{ 0, 0 } ).value();
    const int32 tough    = place( "weak", sw::kEnemyTeam, sw::int2{ 1, 0 } ).value();
    _field->startBattle();
    unit( tough )._hp = 2000;

    sw::SRPGCombatResult result;
    SW_REQUIRE_EQUAL( sw::SRPGWeaponStatus::Ok, _field->executeAttack( attacker, 1, tough, result ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), result._listStrike.size() ); // 격파되어 반격이 없다
    SW_EXPECT_TRUE( result._listStrike[0]._bCrit == SW_TRUE );
    SW_EXPECT_EQUAL( 2250, result._listStrike[0]._damage );
    SW_EXPECT_TRUE( result._listStrike[0]._bDestroyed == SW_TRUE );
    SW_EXPECT_TRUE( unit( tough )._bAlive == SW_FALSE );
    SW_EXPECT_EQUAL( 0, unit( tough )._hp );
    SW_EXPECT_EQUAL( 107, unit( attacker )._morale ); // 2 + 5
    SW_EXPECT_EQUAL( 1, countEvents( sw::SRPGEvent::Type::Destroyed ) );
    SW_EXPECT_EQUAL( int64( 40 ), unit( attacker )._pilotLevel.getTotalXP() ); // 10 + 30
    SW_EXPECT_FALSE( _field->findUnitAt( sw::int2{ 1, 0 } ).has_value() );
    SW_EXPECT_EQUAL( 0, _field->countAlive( sw::kEnemyTeam ) );

    SW_EXPECT_FALSE( _field->applyDamage( tough, 100, attacker ) ); // 이미 죽었다
    SW_EXPECT_EQUAL( 1, countEvents( sw::SRPGEvent::Type::Destroyed ) );
}

/**
 * @brief [SRPGRulesTest] 경험치는 레벨 차를 반영하고 최소 1 이다. 기력은 범위를 넘지 않는다. 음수 피해는 치료가 아니다
 */
SW_TEST_CASE_F( SRPGRulesTest, XPMoraleAndDamageBounds )
{
    open();
    const int32 attacker = place( "striker", sw::kPlayerTeam, sw::int2{ 0, 0 } ).value();
    const int32 senior   = _field->addUnit( "dummy", "rookie", sw::kEnemyTeam, sw::int2{ 1, 0 }, 3 ).value();
    const int32 junior   = _field->addUnit( "dummy", "rookie", sw::kEnemyTeam, sw::int2{ 2, 0 }, 1 ).value();
    _field->startBattle();

    sw::SRPGCombatResult result;
    SW_REQUIRE_EQUAL( sw::SRPGWeaponStatus::Ok, _field->executeAttack( attacker, 0, senior, result ) );
    SW_EXPECT_EQUAL( int64( 14 ), unit( attacker )._pilotLevel.getTotalXP() ); // 10 + 2 × 2

    sw::SRPGRules stingy      = _settings;
    stingy._xpHit             = 1;
    stingy._xpLevelStep       = 100;
    sw::SRPGBattlefield poor  = makeField( 8, 8, "plain", stingy, 7 );
    const int32         elder = poor.addUnit( "striker", "rookie", sw::kPlayerTeam, sw::int2{ 0, 0 }, 9 ).value();
    const int32         kid   = poor.addUnit( "dummy", "rookie", sw::kEnemyTeam, sw::int2{ 1, 0 }, 1 ).value();
    poor.startBattle();
    const int64 before = poor.findUnit( elder )->_pilotLevel.getTotalXP();
    SW_REQUIRE_EQUAL( sw::SRPGWeaponStatus::Ok, poor.executeAttack( elder, 0, kid, result ) );
    SW_EXPECT_EQUAL( before + 1, poor.findUnit( elder )->_pilotLevel.getTotalXP() ); // 음수가 아니라 1

    _field->addMorale( junior, 1000 );
    SW_EXPECT_EQUAL( _settings._moraleMax, unit( junior )._morale );
    _field->addMorale( junior, -1000 );
    SW_EXPECT_EQUAL( _settings._moraleMin, unit( junior )._morale );

    SW_EXPECT_FALSE( _field->applyDamage( junior, -500, -1 ) );
    SW_EXPECT_EQUAL( 3000, unit( junior )._hp );
    _field->addXP( junior, 0 );
    _field->addXP( junior, -10 );
    SW_EXPECT_EQUAL( int64( 0 ), unit( junior )._pilotLevel.getTotalXP() );
}

/**
 * @brief [SRPGRulesTest] 반격: 사거리 안의 반격 무기 중 기대 피해가 가장 큰 것을 쓰고 탄을 쓴다. 반격 불가 · 사거리 밖이면 없다
 */
SW_TEST_CASE_F( SRPGRulesTest, CounterAttack )
{
    open();
    const int32 attacker = place( "striker", sw::kPlayerTeam, sw::int2{ 0, 0 } ).value();
    const int32 fighter  = place( "weak", sw::kEnemyTeam, sw::int2{ 2, 0 } ).value();
    const int32 distant  = place( "weak", sw::kEnemyTeam, sw::int2{ 5, 0 } ).value();
    const int32 unarmed  = place( "dummy", sw::kEnemyTeam, sw::int2{ 0, 2 } ).value();
    _field->startBattle();
    SW_EXPECT_TRUE( SRPGBattlefieldTestAccess::findCounterWeapon( *_field, fighter, attacker, unit( attacker )._cell ) == 1 ); // pea 보다 sure
    SW_EXPECT_FALSE( SRPGBattlefieldTestAccess::findCounterWeapon( *_field, distant, attacker, unit( attacker )._cell ).has_value() );
    SW_EXPECT_FALSE( SRPGBattlefieldTestAccess::findCounterWeapon( *_field, unarmed, attacker, unit( attacker )._cell ).has_value() );
    SW_EXPECT_FALSE( SRPGBattlefieldTestAccess::findCounterWeapon( *_field, 99, attacker, unit( attacker )._cell ).has_value() );

    sw::SRPGCombatResult result;
    SW_REQUIRE_EQUAL( sw::SRPGWeaponStatus::Ok, _field->executeAttack( attacker, 0, fighter, result ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), result._listStrike.size() );
    SW_EXPECT_EQUAL( sw::SRPGStrikeRole::Counter, result._listStrike[1]._role );
    SW_EXPECT_EQUAL( 1500, unit( attacker )._hp );

    sw::SRPGBattlefield::Forecast forecast;
    (void)SRPGBattlefieldTestAccess::computeForecast( *_field, attacker, 2, distant, forecast ); // long: 사거리 안, 상대의 무기는 닿지 않는다
    SW_EXPECT_FALSE( forecast._counter.isValid() );
}

/**
 * @brief [SRPGRulesTest] 지원 방어: 이웃한 아군이 줄어든 피해로 대신 맞고 그 차례에 한 번만 나선다. 크리티컬에 쓰러질 수 있으면 나서지 않고, HP 많은 쪽이 나선다
 */
SW_TEST_CASE_F( SRPGRulesTest, SupportDefense )
{
    _settings._bSupportDefense = true;
    open();
    const int32 first   = place( "striker", sw::kPlayerTeam, sw::int2{ 0, 0 } ).value();
    const int32 second  = place( "striker", sw::kPlayerTeam, sw::int2{ 0, 2 } ).value();
    const int32 target  = place( "dummy", sw::kEnemyTeam, sw::int2{ 2, 1 } ).value();
    const int32 guard   = place( "dummy", sw::kEnemyTeam, sw::int2{ 3, 1 } ).value();
    const int32 fragile = place( "dummy", sw::kEnemyTeam, sw::int2{ 2, 2 } ).value();
    _field->startBattle();
    unit( fragile )._hp = 1125; // 크리티컬 1125 에 쓰러진다
    unit( guard )._hp   = 2500;

    sw::SRPGBattlefield::Forecast forecast;
    SW_REQUIRE_EQUAL( sw::SRPGWeaponStatus::Ok, SRPGBattlefieldTestAccess::computeForecast( *_field, first, 0, target, forecast ) );
    SW_EXPECT_TRUE( forecast._supportDefender == guard );
    SW_EXPECT_EQUAL( guard, forecast._attack._defender );
    SW_EXPECT_EQUAL( 750, forecast._attack._damage );

    sw::SRPGCombatResult result;
    SW_REQUIRE_EQUAL( sw::SRPGWeaponStatus::Ok, _field->executeAttack( first, 0, target, result ) );
    SW_EXPECT_EQUAL( 3000, unit( target )._hp );
    SW_EXPECT_EQUAL( 1750, unit( guard )._hp );
    SW_EXPECT_TRUE( unit( guard )._bSupportUsed == SW_TRUE );

    SW_REQUIRE_EQUAL( sw::SRPGWeaponStatus::Ok, _field->executeAttack( second, 0, target, result ) );
    SW_EXPECT_EQUAL( 1500, unit( target )._hp ); // 지킬 이가 없다
    SW_EXPECT_EQUAL( 1125, unit( fragile )._hp );
}

/**
 * @brief [SRPGRulesTest] 지원 공격: 이웃한 아군이 함께 치고 무기를 쓴다. 주 공격이 격파하면 나서지 않고 아무것도 쓰지 않는다
 */
SW_TEST_CASE_F( SRPGRulesTest, SupportAttack )
{
    _settings._bSupportAttack = true;
    open();
    const int32 attacker = place( "striker", sw::kPlayerTeam, sw::int2{ 0, 0 } ).value();
    const int32 helper   = place( "gm", sw::kPlayerTeam, sw::int2{ 0, 1 } ).value();
    const int32 tall     = place( "dummy", sw::kEnemyTeam, sw::int2{ 1, 0 } ).value();
    const int32 frail    = place( "dummy", sw::kEnemyTeam, sw::int2{ 1, 1 } ).value();
    _field->startBattle();
    unit( tall )._hp  = 100000;
    unit( frail )._hp = 1;

    sw::SRPGCombatResult result;
    SW_REQUIRE_EQUAL( sw::SRPGWeaponStatus::Ok, _field->executeAttack( attacker, 0, frail, result ) );
    SW_EXPECT_EQUAL( size_t( 1 ), result._listStrike.size() );
    SW_EXPECT_TRUE( unit( helper )._bSupportUsed == SW_FALSE );
    SW_EXPECT_EQUAL( 100, unit( helper )._en );

    unit( attacker )._bAttacked = SW_FALSE; // 같은 판에서 한 번 더 친다
    SW_REQUIRE_EQUAL( sw::SRPGWeaponStatus::Ok, _field->executeAttack( attacker, 0, tall, result ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), result._listStrike.size() );
    SW_EXPECT_EQUAL( sw::SRPGStrikeRole::Support, result._listStrike[1]._role );
    SW_EXPECT_EQUAL( helper, result._listStrike[1]._preview._attacker );
    SW_EXPECT_TRUE( unit( helper )._bSupportUsed == SW_TRUE );
    SW_EXPECT_EQUAL( 90, unit( helper )._en ); // 닿는 무기는 소총뿐이고 그 EN 을 썼다
    SW_EXPECT_EQUAL( 1, unit( helper )._listAmmo[0] );
}

/**
 * @brief [SRPGRulesTest] 동기 공격: 사거리에 둔 아군이 줄어든 피해로 함께 쏘고 무기를 쓰지 않는다. 사거리 밖은 빠지고, 격파되면 남은 타격은 일어나지 않는다
 */
SW_TEST_CASE_F( SRPGRulesTest, SyncAttack )
{
    _settings._bSyncAttack = true;
    open();
    const int32 attacker = place( "striker", sw::kPlayerTeam, sw::int2{ 0, 0 } ).value();
    const int32 partner  = place( "gm", sw::kPlayerTeam, sw::int2{ 0, 2 } ).value();
    const int32 outside  = place( "runner", sw::kPlayerTeam, sw::int2{ 7, 7 } ).value();
    const int32 target   = place( "dummy", sw::kEnemyTeam, sw::int2{ 1, 0 } ).value();
    (void)outside;
    _field->startBattle();
    unit( target )._hp           = 100000;
    unit( partner )._listAmmo[0] = 1;

    sw::SRPGBattlefield::Forecast forecast;
    SW_REQUIRE_EQUAL( sw::SRPGWeaponStatus::Ok, SRPGBattlefieldTestAccess::computeForecast( *_field, attacker, 0, target, forecast ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), forecast._listSync.size() );
    SW_EXPECT_EQUAL( partner, forecast._listSync[0]._attacker );

    sw::SRPGCombatResult result;
    SW_REQUIRE_EQUAL( sw::SRPGWeaponStatus::Ok, _field->executeAttack( attacker, 0, target, result ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), result._listStrike.size() );
    SW_EXPECT_EQUAL( sw::SRPGStrikeRole::Sync, result._listStrike[1]._role );
    SW_EXPECT_EQUAL( forecast._listSync[0]._damage, result._listStrike[1]._preview._damage );
    SW_EXPECT_EQUAL( 100, unit( partner )._en ); // 쓰지 않는다
    SW_EXPECT_EQUAL( 1, unit( partner )._listAmmo[0] );

    sw::SRPGBattlefield second = makeField( 8, 8, "plain", _settings, 7 );
    const int32         killer = second.addUnit( "striker", "rookie", sw::kPlayerTeam, sw::int2{ 0, 0 } ).value();
    (void)second.addUnit( "striker", "rookie", sw::kPlayerTeam, sw::int2{ 0, 2 } );
    const int32 victim = second.addUnit( "dummy", "rookie", sw::kEnemyTeam, sw::int2{ 1, 0 } ).value();
    second.startBattle();
    second.getMutableUnit( victim )->_hp = 1;
    SW_REQUIRE_EQUAL( sw::SRPGWeaponStatus::Ok, second.executeAttack( killer, 0, victim, result ) );
    SW_EXPECT_EQUAL( size_t( 1 ), result._listStrike.size() );
}

/**
 * @brief [SRPGRulesTest] MAP 병기 범위: 쏘는 쪽 기준은 겨눈 방향으로 돌고 격자 밖은 뺀다. 겨눈 셀 기준은 사거리 안이어야 한다
 */
SW_TEST_CASE_F( SRPGRulesTest, MapWeaponCells )
{
    open();
    const int32          gm = place( "gm", sw::kPlayerTeam, sw::int2{ 2, 2 } ).value();
    sw::vector<sw::int2> listCell;

    SW_REQUIRE_TRUE( SRPGBattlefieldTestAccess::collectMapCells( *_field, gm, 3, sw::int2{ 7, 3 }, listCell ) ); // 동쪽이 더 멀다
    SW_REQUIRE_EQUAL( size_t( 2 ), listCell.size() );
    SW_EXPECT_TRUE( listCell[0] == ( sw::int2{ 3, 2 } ) );
    SW_EXPECT_TRUE( listCell[1] == ( sw::int2{ 4, 2 } ) );
    SW_REQUIRE_TRUE( SRPGBattlefieldTestAccess::collectMapCells( *_field, gm, 3, sw::int2{ 0, 2 }, listCell ) );
    SW_EXPECT_TRUE( listCell[1] == ( sw::int2{ 0, 2 } ) );
    SW_REQUIRE_TRUE( SRPGBattlefieldTestAccess::collectMapCells( *_field, gm, 3, sw::int2{ 2, 7 }, listCell ) );
    SW_EXPECT_TRUE( listCell[0] == ( sw::int2{ 2, 3 } ) );
    SW_REQUIRE_TRUE( SRPGBattlefieldTestAccess::collectMapCells( *_field, gm, 3, sw::int2{ 2, 0 }, listCell ) );
    SW_EXPECT_TRUE( listCell[1] == ( sw::int2{ 2, 0 } ) );
    SW_EXPECT_FALSE( SRPGBattlefieldTestAccess::collectMapCells( *_field, gm, 3, sw::int2{ 2, 2 }, listCell ) ); // 자기 자리는 방향이 없다

    SW_REQUIRE_TRUE( SRPGBattlefieldTestAccess::collectMapCells( *_field, gm, 4, sw::int2{ 4, 2 }, listCell ) );
    SW_EXPECT_TRUE( listCell[0] == ( sw::int2{ 4, 2 } ) );
    SW_EXPECT_FALSE( SRPGBattlefieldTestAccess::collectMapCells( *_field, gm, 4, sw::int2{ 3, 2 }, listCell ) ); // 최소 사거리 안
    SW_EXPECT_FALSE( SRPGBattlefieldTestAccess::collectMapCells( *_field, gm, 4, sw::int2{ 7, 2 }, listCell ) ); // 사거리 밖
    SW_EXPECT_FALSE( SRPGBattlefieldTestAccess::collectMapCells( *_field, gm, 0, sw::int2{ 3, 2 }, listCell ) ); // MAP 병기가 아니다
    SW_EXPECT_FALSE( SRPGBattlefieldTestAccess::collectMapCells( *_field, 99, 3, sw::int2{ 3, 2 }, listCell ) );

    const int32 corner = place( "gm", sw::kPlayerTeam, sw::int2{ 0, 0 } ).value();
    SW_REQUIRE_TRUE( SRPGBattlefieldTestAccess::collectMapCells( *_field, corner, 3, sw::int2{ -5, 0 }, listCell ) );
    SW_EXPECT_TRUE( listCell.empty() );
}

/**
 * @brief [SRPGRulesTest] MAP 공격: 범위의 적마다 치고 반격이 없다. 맞을 유닛이 없으면 쏘지 않는다. 아군은 설정이 있어야 맞고 쏜 자신은 맞지 않는다
 */
SW_TEST_CASE_F( SRPGRulesTest, MapAttack )
{
    open();
    const int32 gm       = place( "gm", sw::kPlayerTeam, sw::int2{ 2, 2 } ).value();
    const int32 closeFoe = place( "weak", sw::kEnemyTeam, sw::int2{ 3, 2 } ).value();
    const int32 next     = place( "weak", sw::kEnemyTeam, sw::int2{ 4, 2 } ).value();
    (void)place( "dummy", sw::kPlayerTeam, sw::int2{ 2, 3 } );
    (void)place( "dummy", sw::kSRPGThirdTeam, sw::int2{ 2, 1 } );
    _field->startBattle();

    sw::SRPGCombatResult result;
    SW_EXPECT_EQUAL( sw::SRPGWeaponStatus::CannotAct, _field->executeMapAttack( closeFoe, 0, sw::int2{ 0, 0 }, false, result ) );
    SW_EXPECT_EQUAL( sw::SRPGWeaponStatus::InvalidWeapon, _field->executeMapAttack( gm, 0, sw::int2{ 3, 2 }, false, result ) ); // 일반 무기
    SW_EXPECT_EQUAL( sw::SRPGWeaponStatus::InvalidTarget, _field->executeMapAttack( gm, 3, sw::int2{ 2, 7 }, false, result ) ); // 아군만 있다
    SW_EXPECT_EQUAL( 100, unit( gm )._en );                                                                                     // 쏘지 않았다
    SW_EXPECT_TRUE( unit( gm )._bAttacked == SW_FALSE );

    SW_REQUIRE_EQUAL( sw::SRPGWeaponStatus::Ok, _field->executeMapAttack( gm, 3, sw::int2{ 7, 2 }, false, result ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), result._listStrike.size() );
    SW_EXPECT_EQUAL( sw::SRPGStrikeRole::Map, result._listStrike[0]._role );
    SW_EXPECT_EQUAL( 1500, unit( closeFoe )._hp );
    SW_EXPECT_EQUAL( 1500, unit( next )._hp );
    SW_EXPECT_EQUAL( 80, unit( gm )._en );
    SW_EXPECT_EQUAL( 3000, unit( gm )._hp ); // 반격이 없다
    SW_EXPECT_EQUAL( sw::SRPGWeaponStatus::CannotAct, _field->executeMapAttack( gm, 3, sw::int2{ 7, 2 }, false, result ) );

    sw::SRPGBattlefield friendly = makeField( 8, 8, "plain", _settings, 7 );
    const int32         shooter  = friendly.addUnit( "gm", "rookie", sw::kPlayerTeam, sw::int2{ 2, 2 } ).value();
    const int32         buddy    = friendly.addUnit( "dummy", "rookie", sw::kPlayerTeam, sw::int2{ 2, 3 } ).value();
    friendly.startBattle();
    SW_REQUIRE_EQUAL( sw::SRPGWeaponStatus::Ok, friendly.executeMapAttack( shooter, 3, sw::int2{ 2, 7 }, true, result ) );
    SW_EXPECT_EQUAL( 1500, friendly.findUnit( buddy )->_hp );
    SW_EXPECT_EQUAL( 3000, friendly.findUnit( shooter )->_hp );
}

/** @brief [SRPGRulesTest] 콘텐츠 규칙 friendly_fire 를 선언한 씬은 그 값이, 선언하지 않은 씬은 카탈로그 값이 아군 피해를 정한다 */
SW_TEST_CASE_F( SRPGRulesTest, FriendlyFireRuleOverridesTheCatalog )
{
    sw::GameObjectManager manager;
    _settings._bMapFriendlyFire = true;
    SW_EXPECT_TRUE( SRPGGameModeComponentTestAccess::isMapFriendlyFire( &manager, _settings ) ); // 선언이 없다

    sw::ContentRulesComponent* const pRules = manager.createGameObject( sw::hashed_string( "Rules" ) )->addComponent<sw::ContentRulesComponent>();
    SW_REQUIRE_NOT_NULL( pRules );
    sw::ContentRuleDef rule;
    rule._id = sw::hashed_string( "friendly_fire" );
    sw::test::ReflectedFieldRead::edit<sw::vector<sw::ContentRuleDef>>( *pRules, "_listRule" ).push_back( rule );
    SW_EXPECT_FALSE( SRPGGameModeComponentTestAccess::isMapFriendlyFire( &manager, _settings ) );
}

/**
 * @brief [SRPGRulesTest] 시드가 같으면 같은 판정이 나온다(명중률 70 인 소총 여러 번)
 */
SW_TEST_CASE_F( SRPGRulesTest, CombatIsDeterministic )
{
    open();
    sw::SRPGBattlefield twin = makeField( 8, 8, "plain", _settings, 7 );
    sw::vector<int32>   listAttacker;
    for ( int32 column = 0; column < 6; ++column )
    {
        listAttacker.push_back( place( "gm", sw::kPlayerTeam, sw::int2{ column, 0 } ).value() );
        (void)twin.addUnit( "gm", "rookie", sw::kPlayerTeam, sw::int2{ column, 0 } );
    }
    const int32 target = place( "heavy", sw::kEnemyTeam, sw::int2{ 3, 2 } ).value();
    (void)twin.addUnit( "heavy", "rookie", sw::kEnemyTeam, sw::int2{ 3, 2 } );
    _field->startBattle();
    twin.startBattle();
    for ( const int32 attacker : listAttacker )
    {
        sw::SRPGCombatResult       left;
        sw::SRPGCombatResult       right;
        const sw::SRPGWeaponStatus status = _field->executeAttack( attacker, 0, target, left );
        SW_EXPECT_EQUAL( status, twin.executeAttack( attacker, 0, target, right ) );
        SW_REQUIRE_EQUAL( left._listStrike.size(), right._listStrike.size() );
        for ( size_t index = 0; index < left._listStrike.size(); ++index )
        {
            SW_EXPECT_EQUAL( left._listStrike[index]._bHit, right._listStrike[index]._bHit );
            SW_EXPECT_EQUAL( left._listStrike[index]._bCrit, right._listStrike[index]._bCrit );
        }
    }
    SW_EXPECT_EQUAL( unit( target )._hp, twin.findUnit( target )->_hp );
}

/**
 * @brief [SRPGRulesTest] 유닛 놓기: 모르는 id · 격자 밖 · 겹침 · 못 들어가는 지형을 거절한다. 지형 칠하기는 격자 안만 센다
 */
SW_TEST_CASE_F( SRPGRulesTest, PlacingAndTerrain )
{
    SW_EXPECT_LOG( "SRPGBattlefield.CannotPlaceUnitPilot" );
    open( 4, 4 );
    SW_EXPECT_FALSE( _field->addUnit( "nothing", "rookie", sw::kPlayerTeam, sw::int2{ 0, 0 } ).has_value() );
    SW_EXPECT_FALSE( _field->addUnit( "gm", "nobody", sw::kPlayerTeam, sw::int2{ 0, 0 } ).has_value() );
    SW_EXPECT_FALSE( place( "gm", sw::kPlayerTeam, sw::int2{ 4, 0 } ).has_value() );
    SW_EXPECT_FALSE( place( "gm", sw::kPlayerTeam, sw::int2{ 0, -1 } ).has_value() );

    SW_EXPECT_EQUAL( 4, _field->fillTerrain( sw::int2{ 3, 1 }, sw::int2{ 2, 0 }, "wall" ) ); // 뒤집어 적어도 된다
    SW_EXPECT_EQUAL( 1, _field->fillTerrain( sw::int2{ 3, 2 }, sw::int2{ 4, 2 }, "wall" ) ); // 격자 안만 센다
    SW_EXPECT_EQUAL( 0, _field->fillTerrain( sw::int2{ 0, 0 }, sw::int2{ 1, 1 }, "nothing" ) );
    SW_EXPECT_FALSE( SRPGBattlefieldTestAccess::setTerrain( *_field, sw::int2{ 9, 9 }, "wall" ) );
    SW_EXPECT_FALSE( place( "gm", sw::kPlayerTeam, sw::int2{ 2, 0 } ).has_value() ); // 벽

    SW_REQUIRE_TRUE( SRPGBattlefieldTestAccess::setTerrain( *_field, sw::int2{ 1, 3 }, "void" ) );
    SW_EXPECT_FALSE( place( "gm", sw::kPlayerTeam, sw::int2{ 1, 3 } ).has_value() ); // 우주 적성 없음
    SW_EXPECT_TRUE( place( "dummy", sw::kPlayerTeam, sw::int2{ 1, 3 } ).has_value() );

    const int32 first = place( "gm", sw::kPlayerTeam, sw::int2{ 0, 0 } ).value();
    SW_REQUIRE_TRUE( first >= 0 );
    SW_EXPECT_FALSE( place( "gm", sw::kEnemyTeam, sw::int2{ 0, 0 } ).has_value() ); // 겹침
    unit( first )._bAlive = SW_FALSE;
    SW_EXPECT_TRUE( place( "gm", sw::kEnemyTeam, sw::int2{ 0, 0 } ).has_value() ); // 격파된 유닛의 셀은 비었다

    SW_EXPECT_EQUAL( 0, SRPGBattlefieldTestAccess::computeAptitude( *_field, *_field->findUnit( first ), sw::int2{ 9, 9 } ) ); // 격자 밖은 지형이 없다
}

/**
 * @brief [SRPGRulesTest] 이동: 지형 비용, 벽, 적은 막고 아군은 지나가되 멈추지 못한다. 범위 밖 · 차례 아님 · 두 번째 이동을 거절한다. 제자리는 움직인 것이 아니다
 */
SW_TEST_CASE_F( SRPGRulesTest, MovementRange )
{
    open();
    SW_REQUIRE_TRUE( SRPGBattlefieldTestAccess::setTerrain( *_field, sw::int2{ 1, 0 }, "forest" ) );
    SW_REQUIRE_TRUE( SRPGBattlefieldTestAccess::setTerrain( *_field, sw::int2{ 0, 1 }, "wall" ) );
    const int32 mover = place( "gm", sw::kPlayerTeam, sw::int2{ 0, 0 } ).value();
    const int32 foe   = place( "dummy", sw::kEnemyTeam, sw::int2{ 7, 7 } ).value();

    SW_EXPECT_FALSE( _field->moveUnit( mover, sw::int2{ 1, 0 } ) ); // 전투 전
    _field->startBattle();

    sw::GridReachability reach;
    _field->computeMoveRange( mover, reach );
    SW_EXPECT_EQUAL( 2, reach.getCost( sw::int2{ 1, 0 } ) ); // 숲 2
    SW_EXPECT_EQUAL( 3, reach.getCost( sw::int2{ 2, 0 } ) );
    SW_EXPECT_FALSE( reach.isReachable( sw::int2{ 0, 1 } ) ); // 벽
    SW_EXPECT_FALSE( reach.isReachable( sw::int2{ 3, 0 } ) ); // 4 가 든다

    SW_EXPECT_FALSE( _field->moveUnit( foe, sw::int2{ 7, 6 } ) ); // 적 차례가 아니다
    SW_EXPECT_FALSE( _field->moveUnit( mover, sw::int2{ 3, 0 } ) );
    SW_EXPECT_TRUE( _field->moveUnit( mover, sw::int2{ 0, 0 } ) );
    SW_EXPECT_TRUE( unit( mover )._bMoved == SW_FALSE );
    SW_EXPECT_TRUE( _field->moveUnit( mover, sw::int2{ 2, 0 } ) );
    SW_EXPECT_TRUE( unit( mover )._cell == ( sw::int2{ 2, 0 } ) );
    SW_EXPECT_FALSE( _field->moveUnit( mover, sw::int2{ 3, 0 } ) );
    SW_EXPECT_EQUAL( 1, countEvents( sw::SRPGEvent::Type::Moved ) );

    sw::SRPGBattlefield blocked = makeField( 8, 8, "plain", _settings, 7 );
    const int32         walker  = blocked.addUnit( "gm", "rookie", sw::kPlayerTeam, sw::int2{ 0, 0 } ).value();
    (void)blocked.addUnit( "dummy", "rookie", sw::kPlayerTeam, sw::int2{ 1, 0 } );
    (void)blocked.addUnit( "dummy", "rookie", sw::kEnemyTeam, sw::int2{ 0, 1 } );
    blocked.startBattle();
    sw::GridReachability blockedReach;
    blocked.computeMoveRange( walker, blockedReach );
    SW_EXPECT_TRUE( blockedReach.isReachable( sw::int2{ 2, 0 } ) );  // 아군을 지나간다
    SW_EXPECT_FALSE( blockedReach.isReachable( sw::int2{ 0, 2 } ) ); // 적은 지나가지 못한다(돌아가면 4 가 든다)
    SW_EXPECT_FALSE( blocked.moveUnit( walker, sw::int2{ 1, 0 } ) ); // 아군 위에 멈추지 못한다
    SW_EXPECT_TRUE( blocked.moveUnit( walker, sw::int2{ 2, 0 } ) );

    sw::GridReachability deadReach;
    blocked.getMutableUnit( walker )->_bAlive = SW_FALSE;
    blocked.computeMoveRange( walker, deadReach );
    SW_EXPECT_FALSE( deadReach.isReachable( sw::int2{ 2, 0 } ) );
}

/**
 * @brief [SRPGRulesTest] ZOC: 적과 이웃한 셀에 들어가면 거기서 멈추고, 처음부터 이웃해 있었으면 떠날 수 있다
 */
SW_TEST_CASE_F( SRPGRulesTest, ZoneOfControl )
{
    _settings._bZoneOfControl = true;
    open();
    const int32 mover = place( "gm", sw::kPlayerTeam, sw::int2{ 0, 0 } ).value();
    const int32 foe   = place( "dummy", sw::kEnemyTeam, sw::int2{ 2, 1 } ).value();
    _field->startBattle();

    sw::GridReachability reach;
    _field->computeMoveRange( mover, reach );
    SW_EXPECT_TRUE( reach.isReachable( sw::int2{ 2, 0 } ) );
    SW_EXPECT_FALSE( reach.isReachable( sw::int2{ 3, 0 } ) );

    unit( mover )._cell = sw::int2{ 1, 1 }; // 이미 이웃해 있다
    sw::GridReachability fromZone;
    _field->computeMoveRange( mover, fromZone );
    SW_EXPECT_TRUE( fromZone.isReachable( sw::int2{ 0, 1 } ) );
    SW_EXPECT_TRUE( fromZone.isReachable( sw::int2{ 0, 2 } ) );

    unit( foe )._bAlive = SW_FALSE; // 격파된 적은 막지 않는다
    unit( mover )._cell = sw::int2{ 0, 0 };
    sw::GridReachability afterKill;
    _field->computeMoveRange( mover, afterKill );
    SW_EXPECT_TRUE( afterKill.isReachable( sw::int2{ 3, 0 } ) );
}

/**
 * @brief [SRPGRulesTest] 이동 회피: 걸은 셀만큼 상한까지 쌓이고 자기 차례가 오면 지워진다
 */
SW_TEST_CASE_F( SRPGRulesTest, MoveDodge )
{
    _settings._bMoveDodge = true;
    _settings._dodgeMax   = 12;
    open();
    const int32 first  = place( "gm", sw::kPlayerTeam, sw::int2{ 0, 0 } ).value();
    const int32 second = place( "gm", sw::kPlayerTeam, sw::int2{ 0, 7 } ).value();
    (void)place( "dummy", sw::kEnemyTeam, sw::int2{ 7, 7 } );
    _field->startBattle();
    SW_REQUIRE_TRUE( _field->moveUnit( first, sw::int2{ 2, 0 } ) );
    SW_EXPECT_EQUAL( 10, unit( first )._dodge );
    SW_REQUIRE_TRUE( _field->moveUnit( second, sw::int2{ 3, 7 } ) );
    SW_EXPECT_EQUAL( 12, unit( second )._dodge ); // 15 를 상한으로

    _field->endPhase();
    SW_EXPECT_EQUAL( 10, unit( first )._dodge ); // 적 차례에는 남는다
    _field->endPhase();
    SW_EXPECT_EQUAL( 0, unit( first )._dodge );
    SW_EXPECT_TRUE( unit( first )._bMoved == SW_FALSE );
}

/**
 * @brief [SRPGRulesTest] 위협 범위: 이동 뒤 쓸 수 있는 무기는 갈 수 있는 곳에서, 아니면 지금 자리에서 닿는 곳이다. 이미 움직였으면 지금 자리뿐이다
 */
SW_TEST_CASE_F( SRPGRulesTest, ThreatCells )
{
    open( 12, 1 );
    const int32 runner = place( "runner", sw::kPlayerTeam, sw::int2{ 0, 0 } ).value();
    const auto  covers = [this]( int32 index, int32 column )
    {
        sw::vector<sw::int2> listCell;
        _field->collectThreatCells( index, listCell );
        int32 count = 0;
        for ( const sw::int2& cell : listCell )
        {
            count += cell._x == column ? 1 : 0;
        }
        return count;
    };
    SW_EXPECT_EQUAL( 1, covers( runner, 6 ) ); // 이동 3 + 사거리 3, 셀마다 한 번
    SW_EXPECT_EQUAL( 0, covers( runner, 7 ) );
    unit( runner )._bMoved = SW_TRUE;
    SW_EXPECT_EQUAL( 0, covers( runner, 4 ) );
    SW_EXPECT_EQUAL( 1, covers( runner, 3 ) );

    const int32 fixer = place( "fixer", sw::kPlayerTeam, sw::int2{ 11, 0 } ).value();
    SW_EXPECT_EQUAL( 1, covers( fixer, 9 ) ); // 이동 뒤에 못 쏘는 무기
    SW_EXPECT_EQUAL( 0, covers( fixer, 8 ) );
    unit( fixer )._bAlive = SW_FALSE;
    SW_EXPECT_EQUAL( 0, covers( fixer, 9 ) );
    SW_EXPECT_EQUAL( 0, covers( 99, 9 ) );
}

/**
 * @brief [SRPGRulesTest] 페이즈: 팀의 모두가 끝나면 다음 팀으로, 한 바퀴 돌면 다음 턴으로 간다. 살아 있는 유닛이 없는 팀은 건너뛰고, 승부가 나면(한 팀만 남음) 넘기지 않는다
 */
SW_TEST_CASE_F( SRPGRulesTest, PhaseFlow )
{
    open();
    const int32 first  = place( "dummy", sw::kPlayerTeam, sw::int2{ 0, 0 } ).value();
    const int32 second = place( "dummy", sw::kPlayerTeam, sw::int2{ 1, 0 } ).value();
    const int32 enemy  = place( "dummy", sw::kEnemyTeam, sw::int2{ 2, 0 } ).value();
    const int32 third  = place( "dummy", sw::kSRPGThirdTeam, sw::int2{ 3, 0 } ).value();

    SW_EXPECT_FALSE( _field->canAct( first ) ); // 시작 전
    _field->startBattle();
    SW_EXPECT_EQUAL( 1, _field->getTurn() );
    SW_EXPECT_EQUAL( sw::kPlayerTeam, _field->getPhaseTeam() );
    SW_EXPECT_TRUE( _field->canAct( first ) );
    SW_EXPECT_FALSE( _field->canAct( enemy ) );
    SW_EXPECT_FALSE( _field->canAct( 99 ) );

    _field->endUnitAction( enemy ); // 차례가 아닌 유닛은 아무 일도 없다
    SW_EXPECT_EQUAL( sw::kPlayerTeam, _field->getPhaseTeam() );
    _field->endUnitAction( first );
    SW_EXPECT_FALSE( _field->canAct( first ) );
    SW_EXPECT_EQUAL( sw::kPlayerTeam, _field->getPhaseTeam() );
    _field->endUnitAction( second );
    SW_EXPECT_EQUAL( sw::kEnemyTeam, _field->getPhaseTeam() );
    SW_EXPECT_EQUAL( 1, _field->getTurn() );

    _field->endUnitAction( enemy );
    SW_EXPECT_EQUAL( sw::kSRPGThirdTeam, _field->getPhaseTeam() );
    _field->endPhase();
    SW_EXPECT_EQUAL( sw::kPlayerTeam, _field->getPhaseTeam() );
    SW_EXPECT_EQUAL( 2, _field->getTurn() );
    SW_EXPECT_TRUE( _field->canAct( first ) );

    SW_EXPECT_TRUE( _field->applyDamage( third, 99999, first ) );
    SW_EXPECT_TRUE( _field->applyDamage( enemy, 99999, first ) );
    SW_EXPECT_TRUE( _field->isBattleDecided() );
    _field->endPhase(); // 적과 제3세력이 없다 — 승부가 났으니 페이즈 · 턴이 넘어가지 않는다(전에는 한 바퀴 돌아 턴 3 이 된 뒤에 승리를 판정했다)
    SW_EXPECT_EQUAL( sw::kPlayerTeam, _field->getPhaseTeam() );
    SW_EXPECT_EQUAL( 2, _field->getTurn() );

    sw::SRPGBattlefield onlyEnemy = makeField( 8, 8, "plain", _settings, 7 );
    (void)onlyEnemy.addUnit( "dummy", "rookie", sw::kEnemyTeam, sw::int2{ 0, 0 } );
    onlyEnemy.startBattle();
    SW_EXPECT_EQUAL( sw::kEnemyTeam, onlyEnemy.getPhaseTeam() ); // 아군이 없으면 적부터
}

/**
 * @brief [SRPGRulesTest] 개별 행동 순: 지금 유닛만 행동하고 끝나면 다음 유닛으로, 모두 돌면 다음 턴이다. 격파된 유닛의 차례는 건너뛴다
 */
SW_TEST_CASE_F( SRPGRulesTest, IndividualTurns )
{
    _settings._turnMode = sw::SRPGTurnMode::Individual;
    open();
    const int32 first  = place( "dummy", sw::kPlayerTeam, sw::int2{ 0, 0 } ).value();
    const int32 second = _field->addUnit( "dummy", "ace", sw::kEnemyTeam, sw::int2{ 1, 0 } ).value();
    _field->startBattle();
    const int32 active = _field->getActiveUnit();
    SW_REQUIRE_TRUE( active == first || active == second );
    const int32 other = active == first ? second : first;
    SW_EXPECT_EQUAL( 1, _field->getTurn() );
    SW_EXPECT_TRUE( _field->canAct( active ) );
    SW_EXPECT_FALSE( _field->canAct( other ) );
    SW_EXPECT_EQUAL( unit( active )._team, _field->getPhaseTeam() );

    _field->endUnitAction( other ); // 차례가 아니다
    SW_EXPECT_EQUAL( active, _field->getActiveUnit() );
    _field->endUnitAction( active );
    SW_EXPECT_EQUAL( other, _field->getActiveUnit() );
    SW_EXPECT_EQUAL( 1, _field->getTurn() );
    _field->endPhase();
    SW_EXPECT_EQUAL( 2, _field->getTurn() );

    const int32 survivor = _field->getActiveUnit();
    const int32 victim   = survivor == first ? second : first;
    SW_EXPECT_TRUE( _field->applyDamage( victim, 99999, survivor ) );
    _field->endUnitAction( survivor );
    SW_EXPECT_TRUE( _field->isBattleDecided() );
    SW_EXPECT_EQUAL( survivor, _field->getActiveUnit() ); // 혼자 남았다 — 승부가 나 차례 · 턴이 넘어가지 않는다
    SW_EXPECT_EQUAL( 2, _field->getTurn() );
}

/**
 * @brief [SRPGRulesTest] 개발: 기체 레벨이 차야 고르고, 새 기체는 가득 차고 기체 레벨 1 이다. 결함: 격파된 유닛도 개발되어 HP 가 가득 찬 채 죽어 있었다
 */
SW_TEST_CASE_F( SRPGRulesTest, Development )
{
    open();
    const int32                   gm = place( "gm", sw::kPlayerTeam, sw::int2{ 0, 0 } ).value();
    sw::vector<sw::hashed_string> listChoice;
    _field->collectDevelopChoices( gm, listChoice );
    SW_EXPECT_TRUE( listChoice.empty() ); // 레벨 1
    SW_EXPECT_FALSE( _field->upgradeUnit( gm, "gundam" ) );

    _field->addXP( gm, 10 );
    SW_EXPECT_EQUAL( 2, unit( gm )._unitLevel.getLevel() );
    _field->collectDevelopChoices( gm, listChoice );
    SW_REQUIRE_EQUAL( size_t( 1 ), listChoice.size() );
    SW_EXPECT_FALSE( _field->upgradeUnit( gm, "striker" ) ); // 분기가 아니다

    unit( gm )._bAlive = SW_FALSE;
    _field->collectDevelopChoices( gm, listChoice );
    SW_EXPECT_TRUE( listChoice.empty() );
    SW_EXPECT_FALSE( _field->upgradeUnit( gm, "gundam" ) );
    unit( gm )._bAlive = SW_TRUE;

    unit( gm )._hp = 1;
    SW_REQUIRE_TRUE( _field->upgradeUnit( gm, "gundam" ) );
    SW_EXPECT_EQUAL( sw::hashed_string( "gundam" ), unit( gm )._pDef->_id );
    SW_EXPECT_EQUAL( 5000, unit( gm )._hp );
    SW_EXPECT_EQUAL( 200, unit( gm )._en );
    SW_EXPECT_EQUAL( 1, unit( gm )._unitLevel.getLevel() );
    SW_EXPECT_EQUAL( size_t( 1 ), unit( gm )._listWeapon.size() );
    SW_EXPECT_EQUAL( 1, countEvents( sw::SRPGEvent::Type::Developed ) );
}

/**
 * @brief [SRPGRulesTest] 상태 왕복: 유닛 · 지형 · 차례 · 난수가 이어져 같은 판정이 나온다. 크기가 다르면 거절한다
 */
SW_TEST_CASE_F( SRPGRulesTest, StateRoundTrip )
{
    open();
    SW_REQUIRE_TRUE( SRPGBattlefieldTestAccess::setTerrain( *_field, sw::int2{ 5, 5 }, "forest" ) );
    const int32 attacker = place( "gm", sw::kPlayerTeam, sw::int2{ 0, 0 } ).value();
    const int32 target   = place( "heavy", sw::kEnemyTeam, sw::int2{ 1, 0 } ).value();
    _field->startBattle();
    sw::SRPGCombatResult result;
    (void)_field->executeAttack( attacker, 0, target, result );

    sw::Archive written;
    _field->writeState( written );
    sw::SRPGBattlefield restored = makeField( 8, 8, "plain", _settings, 99 );
    sw::Archive         reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );

    SW_EXPECT_EQUAL( 1, restored.getTurn() );
    SW_EXPECT_EQUAL( sw::hashed_string( "forest" ), SRPGBattlefieldTestAccess::findTerrainAt( restored, sw::int2{ 5, 5 } )->_id );
    SW_REQUIRE_EQUAL( size_t( 2 ), restored.getUnits().size() );
    SW_EXPECT_EQUAL( unit( attacker )._en, restored.findUnit( attacker )->_en );
    SW_EXPECT_EQUAL( unit( attacker )._listAmmo[0], restored.findUnit( attacker )->_listAmmo[0] );
    SW_EXPECT_TRUE( restored.findUnit( attacker )->_bAttacked == SW_TRUE );
    for ( int32 roll = 0; roll < 8; ++roll )
    {
        SW_EXPECT_EQUAL( _field->getRandom().nextInt( 0, 99 ), restored.getRandom().nextInt( 0, 99 ) );
    }

    sw::SRPGBattlefield smaller = makeField( 4, 4, "plain", _settings, 1 );
    sw::Archive         readingAgain( written.getData(), written.getSize() );
    SW_EXPECT_FALSE( smaller.readState( readingAgain ) );
}

/**
 * @brief [SRPGRulesTest] 결정성: 양 편을 AI 가 국면마다 돌리고(난수 명중 · 크리티컬 · 지원 공격), 걸음 번호로 아군 국면을 건너뛰기도 한 전장은 같은 바이트를 내고, 중간에 쓰고 읽은 전장도 같게 이어 돈다
 */
SW_TEST_CASE_F( SRPGRulesTest, BattlefieldDeterminism )
{
    const sw::SRPGRules rules = _catalog.getRules(); // 지원 공격 · 방어가 켜진 카탈로그 규칙 그대로
    const auto          make  = [this, rules]()
    {
        sw::optional<sw::SRPGBattlefield> field;
        field.emplace( makeField( 10, 10, "plain", rules, 7 ) );
        (void)field->fillTerrain( sw::int2{ 4, 0 }, sw::int2{ 5, 9 }, "forest" );
        bool bPlaced = true;
        for ( int32 index = 0; index < 3; ++index )
        {
            bPlaced = bPlaced && field->addUnit( "gm", "rookie", sw::kPlayerTeam, sw::int2{ 0, 2 + index * 2 } ).has_value();
            bPlaced = bPlaced && field->addUnit( sw::hashed_string{ index == 0 ? "striker" : "runner" }, "ace", sw::kEnemyTeam, sw::int2{ 9, 3 + index * 2 } ).has_value();
        }
        field->startBattle();
        if ( bPlaced == false )
            field.reset();
        return field;
    };
    const auto step = []( sw::SRPGBattlefield& field, int32 stepIndex )
    {
        if ( field.getPhaseTeam() == sw::kPlayerTeam && stepIndex % 7 == 3 )
        {
            field.endPhase(); // 아군이 움직이지 않고 국면을 넘긴다
            return;
        }
        sw::SRPGCommanderAI ai;
        ai.setSettings( SRPGCommanderTestUtil::makeSettings() );
        (void)SRPGCommanderTestUtil::runPhase( ai, field, field.getPhaseTeam() );
    };
    SW_EXPECT_TRUE( sw::StateBytesTestUtil::isDeterministicMade<sw::SRPGBattlefield>( make, step, 60 ) );
}

/**
 * @brief [SRPGRulesTest] 결함: 음수 HP · EN · 기력 · 회피와 범위 밖 명단 슬롯을 받았다 — 거절하고 상태를 둔다. 격자 밖 · 깨진 팀도 거절한다
 */
SW_TEST_CASE_F( SRPGRulesTest, ReadStateRefusesBrokenUnit )
{
    open( 1, 1 );
    const sw::int2 cell{ 0, 0 };
    SW_REQUIRE_TRUE( readFixture( 500, 10, 100, 0, -1, 0, cell ) ); // 형식은 맞다
    SW_EXPECT_EQUAL( 500, unit( 0 )._hp );

    SW_EXPECT_FALSE( readFixture( -1, 10, 100, 0, -1, 0, cell ) );
    SW_EXPECT_FALSE( readFixture( 500, -1, 100, 0, -1, 0, cell ) );
    SW_EXPECT_FALSE( readFixture( 500, 10, -1, 0, -1, 0, cell ) );
    SW_EXPECT_FALSE( readFixture( 500, 10, 100, -1, -1, 0, cell ) );
    SW_EXPECT_FALSE( readFixture( 500, 10, 100, 0, -2, 0, cell ) );
    SW_EXPECT_FALSE( readFixture( 500, 10, 100, 0, -1, 3, cell ) );
    SW_EXPECT_FALSE( readFixture( 500, 10, 100, 0, -1, 0, sw::int2{ 1, 0 } ) );
    SW_EXPECT_EQUAL( 500, unit( 0 )._hp );
}

/**
 * @brief [SRPGMissionTest] 승패: 패배가 승리보다 앞서고, 조건마다의 승리와 턴 제한의 경계(같은 턴은 아직 넘지 않았다)
 */
SW_TEST_CASE_F( SRPGRulesTest, MissionOutcomes )
{
    open();
    const int32 commander = place( "dummy", sw::kPlayerTeam, sw::int2{ 0, 0 } ).value();
    const int32 ally      = place( "dummy", sw::kPlayerTeam, sw::int2{ 1, 0 } ).value();
    const int32 boss      = place( "dummy", sw::kEnemyTeam, sw::int2{ 7, 7 } ).value();
    const int32 grunt     = place( "dummy", sw::kEnemyTeam, sw::int2{ 6, 7 } ).value();
    (void)place( "dummy", sw::kSRPGThirdTeam, sw::int2{ 4, 4 } ); // 전멸에 세지 않는다
    _field->setCommander( commander, true );
    _field->setCommander( boss, true );

    sw::SRPGMissionRule rule;
    SW_EXPECT_EQUAL( sw::MatchResult::Ongoing, sw::SRPGMissionRule::evaluate( *_field, rule ) ); // 시작 전
    _field->startBattle();
    SW_EXPECT_EQUAL( sw::MatchResult::Ongoing, sw::SRPGMissionRule::evaluate( *_field, rule ) );

    rule._objective = sw::SRPGObjective::ReachCell;
    SW_EXPECT_EQUAL( sw::MatchResult::Ongoing, sw::SRPGMissionRule::evaluate( *_field, rule ) ); // 목표 없음
    rule._listGoalCell.push_back( sw::int2{ 1, 0 } );
    SW_EXPECT_EQUAL( sw::MatchResult::Win, sw::SRPGMissionRule::evaluate( *_field, rule ) );
    unit( ally )._bAlive = SW_FALSE; // 죽은 유닛은 서 있지 않다
    SW_EXPECT_EQUAL( sw::MatchResult::Ongoing, sw::SRPGMissionRule::evaluate( *_field, rule ) );
    unit( ally )._bAlive = SW_TRUE;

    rule._objective = sw::SRPGObjective::DefeatCommander;
    SW_EXPECT_EQUAL( sw::MatchResult::Ongoing, sw::SRPGMissionRule::evaluate( *_field, rule ) );
    unit( boss )._bAlive = SW_FALSE;
    SW_EXPECT_EQUAL( sw::MatchResult::Win, sw::SRPGMissionRule::evaluate( *_field, rule ) );

    rule._objective = sw::SRPGObjective::DefeatAll;
    SW_EXPECT_EQUAL( sw::MatchResult::Ongoing, sw::SRPGMissionRule::evaluate( *_field, rule ) ); // 졸개가 남았다
    unit( grunt )._bAlive = SW_FALSE;
    SW_EXPECT_EQUAL( sw::MatchResult::Win, sw::SRPGMissionRule::evaluate( *_field, rule ) );

    unit( commander )._bAlive = SW_FALSE; // 같은 순간의 승리보다 앞선다
    SW_EXPECT_EQUAL( sw::MatchResult::Lose, sw::SRPGMissionRule::evaluate( *_field, rule ) );
    rule._bLoseOnCommander = SW_FALSE;
    SW_EXPECT_EQUAL( sw::MatchResult::Win, sw::SRPGMissionRule::evaluate( *_field, rule ) );
    unit( ally )._bAlive = SW_FALSE; // 아군 전멸
    SW_EXPECT_EQUAL( sw::MatchResult::Lose, sw::SRPGMissionRule::evaluate( *_field, rule ) );
}

/**
 * @brief [SRPGRulesTest] 턴 제한: 버티기는 넘기면 승리, 그 밖에는 넘기면 패배이다. 제한 턴 자체는 아직이고 0 은 제한이 없다. 지휘관이 없는 지휘관 격파는 전멸로 본다
 */
SW_TEST_CASE_F( SRPGRulesTest, MissionTurnLimit )
{
    open();
    (void)place( "dummy", sw::kPlayerTeam, sw::int2{ 0, 0 } );
    const int32 foe = place( "dummy", sw::kEnemyTeam, sw::int2{ 7, 7 } ).value();
    _field->startBattle();

    sw::SRPGMissionRule survive;
    survive._objective = sw::SRPGObjective::SurviveTurns;
    survive._turnLimit = 2;
    sw::SRPGMissionRule timed;
    timed._turnLimit = 2;
    sw::SRPGMissionRule endless;
    endless._objective = sw::SRPGObjective::SurviveTurns;

    const auto nextTurn = [this]()
    {
        _field->endPhase();
        _field->endPhase();
    };
    nextTurn();
    SW_REQUIRE_EQUAL( 2, _field->getTurn() );
    SW_EXPECT_EQUAL( sw::MatchResult::Ongoing, sw::SRPGMissionRule::evaluate( *_field, survive ) );
    SW_EXPECT_EQUAL( sw::MatchResult::Ongoing, sw::SRPGMissionRule::evaluate( *_field, timed ) );
    nextTurn();
    SW_EXPECT_EQUAL( sw::MatchResult::Win, sw::SRPGMissionRule::evaluate( *_field, survive ) );
    SW_EXPECT_EQUAL( sw::MatchResult::Lose, sw::SRPGMissionRule::evaluate( *_field, timed ) );
    SW_EXPECT_EQUAL( sw::MatchResult::Ongoing, sw::SRPGMissionRule::evaluate( *_field, endless ) );

    sw::SRPGMissionRule leaderless;
    leaderless._objective = sw::SRPGObjective::DefeatCommander;
    SW_EXPECT_EQUAL( sw::MatchResult::Ongoing, sw::SRPGMissionRule::evaluate( *_field, leaderless ) );
    unit( foe )._bAlive = SW_FALSE;
    SW_EXPECT_EQUAL( sw::MatchResult::Win, sw::SRPGMissionRule::evaluate( *_field, leaderless ) );
}

/**
 * @brief [SRPGRunMapTest] 지도의 모양: 시드 스무 개에서 길이 엇갈리지 않고, 옆 열까지만 이어지며, 어느 길로 가도 보스에 닿는다. 시드가 같으면 같다
 */
SW_TEST_CASE( SRPGRunMapTest, ShapeHoldsForManySeeds )
{
    for ( uint32 seed = 1; seed <= 20; ++seed )
    {
        sw::RunMap map;
        SW_REQUIRE_TRUE( map.generate( SRPGTestUtil::makeMapSettings( 8, 5, 4 ), seed ) );
        const sw::vector<sw::RunNode>& listNode = map.getNodes();
        int32                          boss     = 0;
        for ( const sw::RunNode& node : listNode )
        {
            boss += node._floor == 7 ? 1 : 0;
            SW_EXPECT_TRUE( node._floor == 7 || node._listNext.empty() == false ); // 막힌 길이 없다
            SW_EXPECT_FALSE( node._type.empty() );
            for ( const int32 next : node._listNext )
            {
                const sw::RunNode& target = listNode[static_cast<size_t>( next )];
                SW_EXPECT_EQUAL( node._floor + 1, target._floor );
                SW_EXPECT_TRUE( node._floor == 6 || sw::MathUtil::abs( target._column - node._column ) <= 1 );
            }
        }
        SW_EXPECT_EQUAL( 1, boss );

        // 아래에서 왼쪽에 있는 쪽의 위가 오른쪽을 넘지 않아야 엇갈리지 않는다
        for ( const sw::RunNode& lhs : listNode )
        {
            for ( const sw::RunNode& rhs : listNode )
            {
                const bool bLeftOnSameFloor = lhs._floor == rhs._floor && lhs._column < rhs._column;
                if ( bLeftOnSameFloor == false || lhs._floor >= 6 )
                    continue;
                for ( const int32 lhsNext : lhs._listNext )
                {
                    for ( const int32 rhsNext : rhs._listNext )
                    {
                        SW_EXPECT_TRUE( listNode[static_cast<size_t>( lhsNext )]._column <= listNode[static_cast<size_t>( rhsNext )]._column );
                    }
                }
            }
        }

        sw::vector<int32> listChoice;
        map.collectChoices( listChoice );
        SW_EXPECT_TRUE( listChoice.size() >= 2 ); // 첫 두 길은 다른 열이다
        int32      steps     = 0;
        const auto hasChoice = [&map, &listChoice]()
        { return map.isFinished() == false && listChoice.empty() == false; };
        while ( hasChoice() && steps < 16 )
        {
            SW_REQUIRE_TRUE( map.moveTo( listChoice.back() ) );
            map.collectChoices( listChoice );
            ++steps;
        }
        SW_EXPECT_TRUE( map.isFinished() );
        SW_EXPECT_EQUAL( 8, steps );

        sw::RunMap twin;
        SW_REQUIRE_TRUE( twin.generate( SRPGTestUtil::makeMapSettings( 8, 5, 4 ), seed ) );
        SW_REQUIRE_EQUAL( listNode.size(), twin.getNodes().size() );
        for ( size_t index = 0; index < listNode.size(); ++index )
        {
            SW_EXPECT_EQUAL( listNode[index]._column, twin.getNodes()[index]._column );
            SW_EXPECT_EQUAL( listNode[index]._listNext.size(), twin.getNodes()[index]._listNext.size() );
        }
    }
}

/**
 * @brief [SRPGRunMapTest] 끝값: 2 층 · 1 열 · 1 길도 지도가 되고, 없는 노드로는 가지 못하며 시작 전에는 끝나지 않았다
 */
SW_TEST_CASE( SRPGRunMapTest, SmallestMaps )
{
    sw::RunMap        empty;
    sw::vector<int32> listChoice;
    empty.collectChoices( listChoice );
    SW_EXPECT_TRUE( listChoice.empty() );
    SW_EXPECT_FALSE( empty.isFinished() );
    SW_EXPECT_FALSE( empty.moveTo( 0 ) );
    SW_EXPECT_TRUE( empty.findNode( 0 ) == nullptr );

    sw::RunMap map;
    SW_REQUIRE_TRUE( map.generate( SRPGTestUtil::makeMapSettings( 2, 1, 1 ), 5 ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), map.getNodes().size() );
    map.collectChoices( listChoice );
    SW_REQUIRE_EQUAL( size_t( 1 ), listChoice.size() );
    SW_EXPECT_FALSE( map.isFinished() );
    SW_EXPECT_FALSE( map.moveTo( 99 ) );
    SW_EXPECT_FALSE( map.moveTo( -1 ) );
    SW_EXPECT_EQUAL( sw::RunMap::kStart, map.getCurrent() );
    SW_REQUIRE_TRUE( map.moveTo( listChoice[0] ) );
    map.collectChoices( listChoice );
    SW_REQUIRE_EQUAL( size_t( 1 ), listChoice.size() );
    SW_REQUIRE_TRUE( map.moveTo( listChoice[0] ) );
    SW_EXPECT_TRUE( map.isFinished() );
    map.collectChoices( listChoice );
    SW_EXPECT_TRUE( listChoice.empty() );
}

/**
 * @brief [SRPGRunMapTest] 종류: 고정 층, 층 범위, 연속 금지를 지킨다(길 하나로 앞뒤가 분명한 지도)
 */
SW_TEST_CASE( SRPGRunMapTest, NodeTypes )
{
    sw::RunNodeRule battle;
    battle._type = "Battle";
    sw::RunNodeRule rest;
    rest._type               = "Rest";
    rest._weight             = 100.0f;
    rest._bNoRepeat          = true;
    rest._minFloor           = 2;
    sw::RunMapRules settings = SRPGTestUtil::makeMapSettings( 12, 1, 1 );
    settings._listRule       = { battle, rest };
    settings._listForcedFloor.assign( 12, sw::hashed_string{} );
    settings._listForcedFloor[11] = "Boss";

    sw::RunMap map;
    SW_REQUIRE_TRUE( map.generate( settings, 9 ) );
    SW_REQUIRE_EQUAL( size_t( 12 ), map.getNodes().size() );
    sw::vector<sw::hashed_string> listType( 12 );
    for ( const sw::RunNode& node : map.getNodes() )
    {
        listType[static_cast<size_t>( node._floor )] = node._type;
    }
    SW_EXPECT_EQUAL( sw::hashed_string( "Boss" ), listType[11] );
    SW_EXPECT_EQUAL( sw::hashed_string( "Battle" ), listType[0] ); // 최소 층 전
    SW_EXPECT_EQUAL( sw::hashed_string( "Battle" ), listType[1] );
    int32 restCount = 0;
    for ( size_t floor = 0; floor + 1 < listType.size(); ++floor )
    {
        restCount += listType[floor] == sw::hashed_string( "Rest" ) ? 1 : 0;
        SW_EXPECT_FALSE( listType[floor] == sw::hashed_string( "Rest" ) && listType[floor + 1] == sw::hashed_string( "Rest" ) );
    }
    SW_EXPECT_TRUE( restCount >= 2 ); // 무게가 커서 많이 나온 판이다
}

/**
 * @brief [SRPGRunMapTest] 결함: 층 수가 음수인 설정을 읽으면 표를 터무니없는 크기로 잡아 멈췄다. 깨진 원소가 있으면 출력을 두고 실패한다. 음수 층 번호는 끝에서 센다
 */
SW_TEST_CASE( SRPGRunMapTest, LoadSettingsRefusesBrokenData )
{
    constexpr const utf8* kGoodXML = R"(<RunMap floors="4" columns="3" paths="2"><Node type="Battle" weight="5"/><Floor index="-1" type="Boss"/></RunMap>)";
    sw::RunMapRules       settings;
    SW_REQUIRE_TRUE( sw::RunMap::loadSettings( kGoodXML, "SRPGTest", settings ) );
    SW_EXPECT_EQUAL( 4, settings._floorCount );
    SW_REQUIRE_EQUAL( size_t( 4 ), settings._listForcedFloor.size() );
    SW_EXPECT_EQUAL( sw::hashed_string( "Boss" ), settings._listForcedFloor[3] );

    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" );
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    constexpr const utf8* kNegativeXML = R"(<RunMap floors="-5"><Node type="Battle"/></RunMap>)";
    SW_EXPECT_FALSE( sw::RunMap::loadSettings( kNegativeXML, "SRPGTest", settings ) );
    SW_EXPECT_EQUAL( 4, settings._floorCount );

    SW_EXPECT_LOG( "RunMap.FloorIndexOutsideFloors" );
    constexpr const utf8* kOutsideXML = R"(<RunMap floors="4"><Node type="Battle"/><Floor index="9" type="Boss"/></RunMap>)";
    SW_EXPECT_FALSE( sw::RunMap::loadSettings( kOutsideXML, "SRPGTest", settings ) );

    SW_EXPECT_LOG( "RunMap.RunMapNeedsLeastOne" );
    constexpr const utf8* kNoRuleXML = R"(<RunMap floors="4"/>)";
    SW_EXPECT_FALSE( sw::RunMap::loadSettings( kNoRuleXML, "SRPGTest", settings ) );

    SW_EXPECT_LOG( "Xml.UnknownElement" );
    constexpr const utf8* kUnknownXML = R"(<RunMap floors="4"><Node type="Battle"/><Mystery/></RunMap>)";
    SW_EXPECT_FALSE( sw::RunMap::loadSettings( kUnknownXML, "SRPGTest", settings ) );
}

/**
 * @brief [SRPGRunMapTest] 결함: 나올 종류가 없는 층은 목록 첫 종류를 층 범위와 상관없이 받았다. 덮이지 않은 층은 거절하고, 연속 금지 종류만 있는 층은 금지를 풀어 그 종류를 받는다
 */
SW_TEST_CASE( SRPGRunMapTest, FloorWithoutTypeIsRefused )
{
    sw::RunMapRules uncovered        = SRPGTestUtil::makeMapSettings( 4, 1, 1 );
    uncovered._listRule[0]._maxFloor = 1;
    sw::RunMap map;
    SW_EXPECT_LOG( "RunMap.FloorWithoutType" );
    SW_EXPECT_FALSE( map.generate( uncovered, 3 ) );
    SW_EXPECT_TRUE( map.getNodes().empty() );

    sw::RunMapRules onlyRest         = SRPGTestUtil::makeMapSettings( 4, 1, 1 );
    onlyRest._listRule[0]._type      = "Rest";
    onlyRest._listRule[0]._bNoRepeat = true;
    SW_REQUIRE_TRUE( map.generate( onlyRest, 3 ) );
    for ( const sw::RunNode& node : map.getNodes() )
    {
        SW_EXPECT_EQUAL( sw::hashed_string( "Rest" ), node._type );
    }
}

/**
 * @brief [SRPGRunMapTest] 결함: 시드 0 은 난수의 고정점이라 단언에 걸렸다 — 오류로 거절하고 지도를 둔다. 범위 밖 설정도 같다
 */
SW_TEST_CASE( SRPGRunMapTest, GenerateRefusesBadInput )
{
    SW_EXPECT_LOG( "RunMap.RunMapRefusedSeedZero" );
    SW_EXPECT_LOG( "ConfigRange.SettingsRefused" );
    sw::RunMap map;
    SW_REQUIRE_TRUE( map.generate( SRPGTestUtil::makeMapSettings( 3, 3, 2 ), 5 ) );
    const size_t nodeCount = map.getNodes().size();
    SW_EXPECT_FALSE( map.generate( SRPGTestUtil::makeMapSettings( 8, 3, 2 ), 0 ) );
    SW_EXPECT_FALSE( map.generate( SRPGTestUtil::makeMapSettings( 1, 3, 2 ), 5 ) );
    SW_EXPECT_FALSE( map.generate( SRPGTestUtil::makeMapSettings( 3, 0, 2 ), 5 ) );
    SW_EXPECT_EQUAL( nodeCount, map.getNodes().size() );
}

/**
 * @brief [SRPGRunMapTest] 왕복은 위치와 길을 잇는다. 결함: 칸 표의 노드 번호를 보지 않아, 깨진 칸을 고르면 현재 위치가 노드 밖이 되어 범위 밖을 읽었다. 노드의 층 · 열도 본다
 */
SW_TEST_CASE( SRPGRunMapTest, ReadStateChecksCells )
{
    sw::RunMap map;
    SW_REQUIRE_TRUE( map.generate( SRPGTestUtil::makeMapSettings( 5, 3, 2 ), 5 ) );
    sw::vector<int32> listChoice;
    map.collectChoices( listChoice );
    SW_REQUIRE_TRUE( map.moveTo( listChoice[0] ) );

    sw::Archive written;
    map.writeState( written );
    sw::RunMap  restored;
    sw::Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( map.getCurrent(), restored.getCurrent() );
    SW_EXPECT_EQUAL( map.getFloorCount(), restored.getFloorCount() );
    sw::vector<int32> listRestored;
    restored.collectChoices( listRestored );
    map.collectChoices( listChoice );
    SW_EXPECT_EQUAL( listChoice.size(), listRestored.size() );

    const auto readFixture = [&restored]( int32 floor, int32 column, int32 cell, int32 current )
    {
        // 상태는 전부 리플렉션 칸이라 지도 하나의 칸(노드 하나, 칸 하나, 1층 1열, 현재 위치)을 바꿔 writeState 로 쓴다
        sw::RunNode node;
        node._type   = "Battle";
        node._floor  = floor;
        node._column = column;
        sw::RunMap source;
        sw::test::ReflectedFieldRead::edit<sw::vector<sw::RunNode>>( source, "_listNode" ).push_back( node );
        sw::test::ReflectedFieldRead::edit<sw::vector<int32>>( source, "_listCell" ).push_back( cell );
        sw::test::ReflectedFieldRead::edit<int32>( source, "_floorCount" )  = 1;
        sw::test::ReflectedFieldRead::edit<int32>( source, "_columnCount" ) = 1;
        sw::test::ReflectedFieldRead::edit<int32>( source, "_current" )     = current;
        sw::Archive fixture;
        source.writeState( fixture );
        return sw::StateBytesTestUtil::readFrom( fixture, restored );
    };
    SW_EXPECT_FALSE( readFixture( 0, 0, 5, sw::RunMap::kStart ) );
    SW_EXPECT_FALSE( readFixture( 0, 0, -2, sw::RunMap::kStart ) );
    SW_EXPECT_FALSE( readFixture( 9, 0, 0, sw::RunMap::kStart ) );
    SW_EXPECT_FALSE( readFixture( 0, -1, 0, sw::RunMap::kStart ) );
    SW_EXPECT_FALSE( readFixture( 0, 0, 0, 7 ) );
    SW_EXPECT_EQUAL( map.getFloorCount(), restored.getFloorCount() ); // 거절은 상태를 두었다

    SW_EXPECT_TRUE( readFixture( 0, 0, 0, sw::RunMap::kStart ) ); // 형식은 맞다
    restored.collectChoices( listRestored );
    SW_REQUIRE_EQUAL( size_t( 1 ), listRestored.size() );
    SW_EXPECT_TRUE( restored.moveTo( 0 ) );
}

/**
 * @brief [SRPGCampaignTest] 한 판: 명단을 내보내고 레벨을 되돌리며 격파된 유닛을 잃는다. 작전 중에는 다른 작전을 열지 못하고, 보스를 이기면 끝난다
 */
SW_TEST_CASE_F( SRPGRulesTest, CampaignRun )
{
    sw::RunMapRules settings = SRPGTestUtil::makeMapSettings( 2, 1, 1 );
    settings._listForcedFloor.assign( 2, sw::hashed_string{} );
    settings._listForcedFloor[1] = "Boss";
    sw::SRPGCampaign campaign;
    SW_REQUIRE_TRUE( campaign.initialize( settings, 5 ) );
    SW_EXPECT_FALSE( campaign.addRosterEntry( _catalog, "nothing", "rookie" ).has_value() );
    SW_EXPECT_FALSE( campaign.addRosterEntry( _catalog, "gm", "nobody" ).has_value() );
    SW_EXPECT_TRUE( campaign.addRosterEntry( _catalog, "gm", "rookie", 3 ) == 0 );
    SW_EXPECT_TRUE( campaign.addRosterEntry( _catalog, "dummy", "rookie" ) == 1 );
    SW_EXPECT_TRUE( campaign.getMissionType().empty() ); // 아직 어디에도 없다

    sw::vector<int32> listChoice;
    campaign.collectChoices( listChoice );
    SW_REQUIRE_EQUAL( size_t( 1 ), listChoice.size() );
    SW_EXPECT_FALSE( campaign.startMission( 99 ) );
    SW_EXPECT_FALSE( isInMission( campaign ) );
    SW_REQUIRE_TRUE( campaign.startMission( listChoice[0] ) );
    SW_EXPECT_TRUE( isInMission( campaign ) );
    SW_EXPECT_EQUAL( sw::hashed_string( "Battle" ), campaign.getMissionType() );
    campaign.collectChoices( listChoice );
    SW_EXPECT_FALSE( campaign.startMission( listChoice[0] ) ); // 작전 중

    open();
    SW_EXPECT_EQUAL( 2, campaign.deployRoster( *_field, {
                                                            sw::int2{0, 0},
                                                            sw::int2{1, 0}
    } ) );
    SW_EXPECT_EQUAL( 3, unit( 0 )._pilotLevel.getLevel() );
    SW_EXPECT_EQUAL( 1, unit( 1 )._rosterIndex );
    _field->addXP( 0, 10 ); // 기체 레벨 2
    SW_REQUIRE_TRUE( _field->upgradeUnit( 0, "gundam" ) );
    _field->addXP( 0, 10 );
    unit( 1 )._bAlive = SW_FALSE;

    campaign.finishMission( *_field, sw::MatchResult::Ongoing, sw::SRPGMissionRule{} ); // 끝나지 않았다
    SW_EXPECT_TRUE( isInMission( campaign ) );
    campaign.finishMission( *_field, sw::MatchResult::Win, sw::SRPGMissionRule{} );
    SW_EXPECT_FALSE( isInMission( campaign ) );
    SW_EXPECT_EQUAL( sw::MatchResult::Ongoing, campaign.getResult() );                 // 보스 전이다
    SW_EXPECT_EQUAL( sw::hashed_string( "gundam" ), campaign.getRoster()[0]._unitID ); // 개발이 이어진다
    SW_EXPECT_EQUAL( 2, campaign.getRoster()[0]._unitLevel.getLevel() );
    SW_EXPECT_TRUE( campaign.getRoster()[1]._bLost == SW_TRUE );
    campaign.finishMission( *_field, sw::MatchResult::Lose, sw::SRPGMissionRule{} ); // 작전 밖에서는 아무 일도 없다
    SW_EXPECT_EQUAL( sw::MatchResult::Ongoing, campaign.getResult() );

    campaign.collectChoices( listChoice );
    SW_REQUIRE_TRUE( campaign.startMission( listChoice[0] ) );
    SW_EXPECT_EQUAL( sw::hashed_string( "Boss" ), campaign.getMissionType() );
    open();
    SW_EXPECT_EQUAL( 1, campaign.deployRoster( *_field, {
                                                            sw::int2{0, 0},
                                                            sw::int2{1, 0}
    } ) ); // 잃은 유닛은 나가지 않는다
    SW_EXPECT_EQUAL( 1, static_cast<int32>( _field->getUnits().size() ) );
    campaign.finishMission( *_field, sw::MatchResult::Win, sw::SRPGMissionRule{} );
    SW_EXPECT_EQUAL( sw::MatchResult::Win, campaign.getResult() );
}

/**
 * @brief [SRPGCampaignTest] 패배하거나 명단을 모두 잃으면 판이 끝나고 다음 작전을 열지 못한다. 칸이 모자라면 앞의 명단만 나간다. 범위 밖 지도는 거절한다
 */
SW_TEST_CASE_F( SRPGRulesTest, CampaignFailure )
{
    sw::SRPGCampaign defeated;
    SW_REQUIRE_TRUE( defeated.initialize( SRPGTestUtil::makeMapSettings( 3, 1, 1 ), 5 ) );
    (void)defeated.addRosterEntry( _catalog, "gm", "rookie" );
    (void)defeated.addRosterEntry( _catalog, "gm", "rookie" );
    sw::vector<int32> listChoice;
    defeated.collectChoices( listChoice );
    SW_REQUIRE_TRUE( defeated.startMission( listChoice[0] ) );
    open();
    SW_EXPECT_EQUAL( 1, defeated.deployRoster( *_field, {
                                                            sw::int2{ 0, 0 }
    } ) ); // 칸이 하나다
    SW_EXPECT_EQUAL( 0, defeated.deployRoster( *_field, {} ) );
    defeated.finishMission( *_field, sw::MatchResult::Lose, sw::SRPGMissionRule{} );
    SW_EXPECT_EQUAL( sw::MatchResult::Lose, defeated.getResult() );
    defeated.collectChoices( listChoice );
    SW_EXPECT_FALSE( defeated.startMission( listChoice[0] ) );

    sw::SRPGCampaign wiped;
    SW_REQUIRE_TRUE( wiped.initialize( SRPGTestUtil::makeMapSettings( 3, 1, 1 ), 5 ) );
    (void)wiped.addRosterEntry( _catalog, "gm", "rookie" );
    wiped.collectChoices( listChoice );
    SW_REQUIRE_TRUE( wiped.startMission( listChoice[0] ) );
    open();
    SW_EXPECT_EQUAL( 1, wiped.deployRoster( *_field, {
                                                         sw::int2{ 0, 0 }
    } ) );
    unit( 0 )._bAlive = SW_FALSE;
    wiped.finishMission( *_field, sw::MatchResult::Win, sw::SRPGMissionRule{} ); // 이겼지만 남은 이가 없다
    SW_EXPECT_EQUAL( sw::MatchResult::Lose, wiped.getResult() );

    SW_EXPECT_LOG( "ConfigRange.SettingsRefused" );
    sw::SRPGCampaign refused;
    SW_EXPECT_FALSE( refused.initialize( SRPGTestUtil::makeMapSettings( 1, 1, 1 ), 5 ) );
}

/**
 * @brief [SRPGCampaignTest] 작전 시드는 판 시드와 노드로 정해진다. 왕복은 명단 · 깃발 · 결과를 지키고 깨진 깃발 · 맞지 않는 결과는 거절한다
 */
SW_TEST_CASE_F( SRPGRulesTest, CampaignState )
{
    sw::SRPGCampaign campaign;
    SW_REQUIRE_TRUE( campaign.initialize( SRPGTestUtil::makeMapSettings( 4, 3, 2 ), 5 ) );
    (void)campaign.addRosterEntry( _catalog, "gm", "rookie", 2 );
    sw::SRPGCampaign twin;
    SW_REQUIRE_TRUE( twin.initialize( SRPGTestUtil::makeMapSettings( 4, 3, 2 ), 5 ) );

    sw::vector<int32> listChoice;
    campaign.collectChoices( listChoice );
    SW_REQUIRE_TRUE( campaign.startMission( listChoice[0] ) );
    SW_REQUIRE_TRUE( twin.startMission( listChoice[0] ) );
    SW_EXPECT_EQUAL( campaign.getMissionSeed(), twin.getMissionSeed() );

    sw::Archive written;
    campaign.writeState( written );
    sw::SRPGCampaign restored;
    sw::Archive      reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_TRUE( isInMission( restored ) );
    SW_EXPECT_EQUAL( campaign.getMissionSeed(), restored.getMissionSeed() );
    SW_REQUIRE_EQUAL( size_t( 1 ), restored.getRoster().size() );
    SW_EXPECT_EQUAL( 2, restored.getRoster()[0]._pilotLevel.getLevel() );

    // 깨진 상태는 캠페인 사본의 리플렉션 칸(임무 중 · 결과)을 바꿔 writeState 로 쓴다. 바이트 자리 · 폭(열거는 int64)을 테스트가 세지 않는다
    const auto readFixture = [&]( uint8 bInMission, sw::MatchResult result )
    {
        sw::SRPGCampaign broken                                                  = campaign;
        sw::test::ReflectedFieldRead::edit<uint8>( broken, "_bInMission" )       = bInMission;
        sw::test::ReflectedFieldRead::edit<sw::MatchResult>( broken, "_result" ) = result;
        sw::Archive writtenFixture;
        broken.writeState( writtenFixture );
        return sw::StateBytesTestUtil::readFrom( writtenFixture, restored );
    };
    SW_EXPECT_FALSE( readFixture( 2, sw::MatchResult::Ongoing ) );
    SW_EXPECT_FALSE( readFixture( 1, sw::MatchResult::Lose ) ); // 끝난 판이 임무 중이다
    SW_EXPECT_FALSE( readFixture( 0, sw::MatchResult::Win ) );  // 지도 끝에 닿지 않고 이겼다
    SW_EXPECT_FALSE( readFixture( 0, sw::MatchResult::Draw ) );
    SW_EXPECT_EQUAL( size_t( 1 ), restored.getRoster().size() );
    SW_EXPECT_TRUE( readFixture( 0, sw::MatchResult::Lose ) ); // 형식은 맞다
    SW_EXPECT_EQUAL( sw::MatchResult::Lose, restored.getResult() );
}

/**
 * @brief [SRPGCommanderAITest] 계획: 차례가 아니면 없고, 닿으면 제자리에서 치며(덜 걷는 셀), 격파 · 지휘관 · 반격 위험이 표적을 가른다
 */
SW_TEST_CASE_F( SRPGRulesTest, CommanderPlansTargets )
{
    open();
    const int32 unitIndex = place( "striker", sw::kPlayerTeam, sw::int2{ 3, 3 } ).value();
    const int32 plainFoe  = place( "dummy", sw::kEnemyTeam, sw::int2{ 4, 3 } ).value();
    const int32 killable  = place( "dummy", sw::kEnemyTeam, sw::int2{ 2, 3 } ).value();
    _field->startBattle();
    sw::SRPGCommanderAI ai;
    ai.setSettings( SRPGCommanderTestUtil::makeSettings() );
    sw::SRPGCommanderAIPlan plan;
    SW_EXPECT_FALSE( SRPGCommanderAITestAccess::tryMakePlan( ai, *_field, plainFoe, plan ) ); // 적 차례가 아니다
    SW_EXPECT_FALSE( SRPGCommanderAITestAccess::tryMakePlan( ai, *_field, 99, plan ) );

    SW_REQUIRE_TRUE( SRPGCommanderAITestAccess::tryMakePlan( ai, *_field, unitIndex, plan ) );
    SW_REQUIRE_TRUE( plan._attack.has_value() );
    SW_EXPECT_TRUE( plan._moveCell == ( sw::int2{ 3, 3 } ) );
    SW_EXPECT_EQUAL( plainFoe, plan._attack.value()._target ); // 점수가 같으면 앞 번호
    SW_EXPECT_EQUAL( 1500, plan._score );

    unit( killable )._hp = 1400; // 1400 + 격파 1000 > 1500
    SW_REQUIRE_TRUE( SRPGCommanderAITestAccess::tryMakePlan( ai, *_field, unitIndex, plan ) );
    SW_EXPECT_EQUAL( killable, plan._attack.value()._target );
    SW_EXPECT_EQUAL( 2400, plan._score );

    unit( killable )._hp = 3000;
    _field->setCommander( killable, true ); // 1500 + 500
    SW_REQUIRE_TRUE( SRPGCommanderAITestAccess::tryMakePlan( ai, *_field, unitIndex, plan ) );
    SW_EXPECT_EQUAL( killable, plan._attack.value()._target );
    SW_EXPECT_EQUAL( 2000, plan._score );
    _field->setCommander( killable, false );

    sw::SRPGBattlefield risky  = makeField( 8, 8, "plain", _settings, 7 );
    const int32         hunter = risky.addUnit( "striker", "rookie", sw::kPlayerTeam, sw::int2{ 3, 3 } ).value();
    (void)risky.addUnit( "weak", "rookie", sw::kEnemyTeam, sw::int2{ 4, 3 } ); // 반격한다
    const int32 harmless = risky.addUnit( "dummy", "rookie", sw::kEnemyTeam, sw::int2{ 2, 3 } ).value();
    risky.startBattle();
    SW_REQUIRE_TRUE( SRPGCommanderAITestAccess::tryMakePlan( ai, risky, hunter, plan ) );
    SW_EXPECT_EQUAL( harmless, plan._attack.value()._target );
}

/**
 * @brief [SRPGCommanderAITest] 멀면 닿는 만큼만 걸어 공격하고, 닿지 못하면 가장 가까운 적 쪽으로 간다. 적이 없으면 제자리다. 이미 공격했으면 끝낸다
 */
SW_TEST_CASE_F( SRPGRulesTest, CommanderMovesTowardEnemy )
{
    open();
    const int32 unitIndex = place( "runner", sw::kPlayerTeam, sw::int2{ 0, 0 } ).value();
    const int32 foe       = place( "dummy", sw::kEnemyTeam, sw::int2{ 5, 0 } ).value();
    _field->startBattle();
    sw::SRPGCommanderAI ai;
    ai.setSettings( SRPGCommanderTestUtil::makeSettings() );
    sw::SRPGCommanderAIPlan plan;
    SW_REQUIRE_TRUE( SRPGCommanderAITestAccess::tryMakePlan( ai, *_field, unitIndex, plan ) );
    SW_REQUIRE_TRUE( plan._attack.has_value() );
    SW_EXPECT_TRUE( plan._moveCell == ( sw::int2{ 2, 0 } ) ); // 사거리 3 까지만 걷는다

    sw::SRPGCombatResult result;
    SW_REQUIRE_TRUE( SRPGCommanderAITestAccess::runUnit( ai, *_field, unitIndex, &result ) );
    SW_EXPECT_EQUAL( size_t( 1 ), result._listStrike.size() );
    SW_EXPECT_TRUE( unit( unitIndex )._cell == ( sw::int2{ 2, 0 } ) );
    SW_EXPECT_EQUAL( 1500, unit( foe )._hp );
    SW_EXPECT_FALSE( _field->canAct( unitIndex ) ); // 행동이 끝났다

    sw::SRPGBattlefield distant = makeField( 8, 8, "plain", _settings, 7 );
    const int32         walker  = distant.addUnit( "runner", "rookie", sw::kPlayerTeam, sw::int2{ 0, 0 } ).value();
    (void)distant.addUnit( "dummy", "rookie", sw::kEnemyTeam, sw::int2{ 7, 0 } );
    distant.startBattle();
    SW_REQUIRE_TRUE( SRPGCommanderAITestAccess::tryMakePlan( ai, distant, walker, plan ) );
    SW_EXPECT_FALSE( plan._attack.has_value() );
    SW_EXPECT_TRUE( plan._moveCell == ( sw::int2{ 3, 0 } ) );

    distant.getMutableUnit( walker )->_bAttacked = SW_TRUE;
    SW_REQUIRE_TRUE( SRPGCommanderAITestAccess::tryMakePlan( ai, distant, walker, plan ) );
    SW_EXPECT_FALSE( plan._attack.has_value() );
    SW_EXPECT_TRUE( plan._moveCell == ( sw::int2{ 0, 0 } ) );

    sw::SRPGBattlefield alone  = makeField( 8, 8, "plain", _settings, 7 );
    const int32         lonely = alone.addUnit( "runner", "rookie", sw::kPlayerTeam, sw::int2{ 4, 4 } ).value();
    alone.startBattle();
    SW_REQUIRE_TRUE( SRPGCommanderAITestAccess::tryMakePlan( ai, alone, lonely, plan ) );
    SW_EXPECT_TRUE( plan._moveCell == ( sw::int2{ 4, 4 } ) );
    SW_EXPECT_FALSE( plan._attack.has_value() );
}

/**
 * @brief [SRPGCommanderAITest] 결함: 이미 움직인 유닛은 계획이 제자리인데 `moveUnit` 의 거절을 공격 포기로 읽어, 닿는 적을 두고 그냥 끝냈다
 */
SW_TEST_CASE_F( SRPGRulesTest, CommanderAttacksAfterAlreadyMoving )
{
    open();
    const int32 unitIndex = place( "runner", sw::kPlayerTeam, sw::int2{ 0, 0 } ).value();
    const int32 foe       = place( "dummy", sw::kEnemyTeam, sw::int2{ 4, 0 } ).value();
    _field->startBattle();
    SW_REQUIRE_TRUE( _field->moveUnit( unitIndex, sw::int2{ 2, 0 } ) ); // 사람이 먼저 옮겼다

    sw::SRPGCommanderAI ai;
    ai.setSettings( SRPGCommanderTestUtil::makeSettings() );
    sw::SRPGCombatResult result;
    SW_REQUIRE_TRUE( SRPGCommanderAITestAccess::runUnit( ai, *_field, unitIndex, &result ) );
    SW_EXPECT_EQUAL( size_t( 1 ), result._listStrike.size() );
    SW_EXPECT_EQUAL( 1500, unit( foe )._hp );
    SW_EXPECT_TRUE( unit( unitIndex )._cell == ( sw::int2{ 2, 0 } ) );
}

/**
 * @brief [SRPGCommanderAITest] 페이즈 전체: 그 팀의 차례일 때만 움직이고 모두 움직이면 다음 페이즈로 넘어간다. 개별 행동 순에서는 지금 유닛부터 움직인다
 */
SW_TEST_CASE_F( SRPGRulesTest, CommanderRunsPhase )
{
    open();
    (void)place( "dummy", sw::kPlayerTeam, sw::int2{ 0, 0 } );
    const int32 first  = place( "runner", sw::kEnemyTeam, sw::int2{ 7, 7 } ).value();
    const int32 second = place( "runner", sw::kEnemyTeam, sw::int2{ 6, 7 } ).value();
    _field->startBattle();
    sw::SRPGCommanderAI ai;
    ai.setSettings( SRPGCommanderTestUtil::makeSettings() );
    SW_EXPECT_EQUAL( 0, SRPGCommanderTestUtil::runPhase( ai, *_field, sw::kEnemyTeam ) ); // 아군 차례다
    SW_EXPECT_EQUAL( sw::kPlayerTeam, _field->getPhaseTeam() );

    _field->endPhase();
    SW_REQUIRE_EQUAL( sw::kEnemyTeam, _field->getPhaseTeam() );
    SW_EXPECT_EQUAL( 2, SRPGCommanderTestUtil::runPhase( ai, *_field, sw::kEnemyTeam ) );
    SW_EXPECT_EQUAL( sw::kPlayerTeam, _field->getPhaseTeam() );
    SW_EXPECT_EQUAL( 2, _field->getTurn() );
    SW_EXPECT_TRUE( unit( first )._cell != ( sw::int2{ 7, 7 } ) );
    SW_EXPECT_TRUE( unit( second )._cell != ( sw::int2{ 6, 7 } ) );

    _settings._turnMode            = sw::SRPGTurnMode::Individual;
    sw::SRPGBattlefield individual = makeField( 8, 8, "plain", _settings, 7 );
    const int32         solo       = individual.addUnit( "runner", "rookie", sw::kEnemyTeam, sw::int2{ 0, 0 } ).value();
    (void)individual.addUnit( "dummy", "rookie", sw::kPlayerTeam, sw::int2{ 7, 7 } );
    individual.startBattle();
    while ( individual.getActiveUnit() != solo )
    {
        individual.endUnitAction( individual.getActiveUnit() );
    }
    SW_EXPECT_EQUAL( 1, SRPGCommanderTestUtil::runPhase( ai, individual, sw::kEnemyTeam ) );
    SW_EXPECT_TRUE( individual.findUnit( solo )->_cell != ( sw::int2{ 0, 0 } ) );
}

/**
 * @brief [SRPGRulesTest] 추가 행동: 제 차례의 공격으로 격파하면 이동 · 공격이 다시 열리고, 그 공격을 맺는 행동 끝내기는 차례를 넘기지 않는다. 차례당 상한까지이고 상태 바이트에 실린다.
 *        규칙이 꺼져 있으면(0) 없고, 반격의 격파는 받지 않으며, MAP 병기 한 번은 여럿을 격파해도 한 번만 받는다
 */
SW_TEST_CASE_F( SRPGRulesTest, ExtraActionOnKill )
{
    _settings._extraActionLimit = 1;
    open();
    const int32 attacker = place( "striker", sw::kPlayerTeam, sw::int2{ 0, 0 } ).value();
    const int32 first    = place( "dummy", sw::kEnemyTeam, sw::int2{ 1, 0 } ).value();
    const int32 second   = place( "dummy", sw::kEnemyTeam, sw::int2{ 2, 0 } ).value();
    (void)place( "dummy", sw::kEnemyTeam, sw::int2{ 7, 7 } ); // 승부가 나지 않게 남는 적
    _field->startBattle();
    unit( first )._hp  = 1;
    unit( second )._hp = 1;

    sw::SRPGCombatResult result;
    SW_REQUIRE_EQUAL( sw::SRPGWeaponStatus::Ok, _field->executeAttack( attacker, 0, first, result ) );
    SW_EXPECT_TRUE( unit( attacker )._bAttacked == SW_FALSE ); // 이동 · 공격이 다시 열렸다
    SW_EXPECT_TRUE( unit( attacker )._bMoved == SW_FALSE );
    SW_EXPECT_EQUAL( 1, unit( attacker )._extraActions );
    SW_EXPECT_EQUAL( 1, countEvents( sw::SRPGEvent::Type::ExtraAction ) );

    sw::Archive written;
    _field->writeState( written );
    sw::SRPGBattlefield restored = makeField( 8, 8, "plain", _settings, 99 );
    SW_REQUIRE_TRUE( sw::StateBytesTestUtil::readFrom( written, restored ) );
    SW_EXPECT_EQUAL( 1, restored.findUnit( attacker )->_extraActions );
    SW_EXPECT_TRUE( restored.findUnit( attacker )->_bExtraActionReady == SW_TRUE );

    _field->endUnitAction( attacker ); // 공격을 맺는 호출이다 — 차례가 남는다
    SW_EXPECT_TRUE( _field->canAct( attacker ) );
    SW_EXPECT_EQUAL( sw::kPlayerTeam, _field->getPhaseTeam() );

    SW_REQUIRE_TRUE( _field->moveUnit( attacker, sw::int2{ 0, 1 } ) );
    SW_REQUIRE_EQUAL( sw::SRPGWeaponStatus::Ok, _field->executeAttack( attacker, 0, second, result ) );
    SW_EXPECT_TRUE( unit( second )._bAlive == SW_FALSE );
    SW_EXPECT_TRUE( unit( attacker )._bAttacked == SW_TRUE ); // 상한 1 을 이미 썼다
    SW_EXPECT_EQUAL( 1, unit( attacker )._extraActions );
    _field->endUnitAction( attacker );
    SW_EXPECT_FALSE( _field->canAct( attacker ) );
    SW_EXPECT_EQUAL( sw::kEnemyTeam, _field->getPhaseTeam() );
    _field->endPhase(); // 다음 턴에 상한이 다시 찬다
    SW_EXPECT_EQUAL( 0, unit( attacker )._extraActions );

    sw::SRPGRules off          = _settings;
    off._extraActionLimit      = 0;
    sw::SRPGBattlefield plain  = makeField( 8, 8, "plain", off, 7 );
    const int32         killer = plain.addUnit( "striker", "rookie", sw::kPlayerTeam, sw::int2{ 0, 0 } ).value();
    const int32         victim = plain.addUnit( "dummy", "rookie", sw::kEnemyTeam, sw::int2{ 1, 0 } ).value();
    (void)plain.addUnit( "dummy", "rookie", sw::kEnemyTeam, sw::int2{ 7, 7 } );
    plain.startBattle();
    plain.getMutableUnit( victim )->_hp = 1;
    SW_REQUIRE_EQUAL( sw::SRPGWeaponStatus::Ok, plain.executeAttack( killer, 0, victim, result ) );
    SW_EXPECT_TRUE( plain.findUnit( killer )->_bAttacked == SW_TRUE );
    SW_EXPECT_EQUAL( 0, plain.findUnit( killer )->_extraActions );

    sw::SRPGBattlefield counter = makeField( 8, 8, "plain", _settings, 7 );
    const int32         frail   = counter.addUnit( "striker", "rookie", sw::kPlayerTeam, sw::int2{ 0, 0 } ).value();
    (void)counter.addUnit( "dummy", "rookie", sw::kPlayerTeam, sw::int2{ 7, 7 } );
    const int32 guard = counter.addUnit( "weak", "rookie", sw::kEnemyTeam, sw::int2{ 1, 0 } ).value();
    counter.startBattle();
    counter.getMutableUnit( frail )->_hp = 1;
    SW_REQUIRE_EQUAL( sw::SRPGWeaponStatus::Ok, counter.executeAttack( frail, 0, guard, result ) );
    SW_EXPECT_TRUE( counter.findUnit( frail )->_bAlive == SW_FALSE ); // 반격에 쓰러졌다
    SW_EXPECT_EQUAL( 0, counter.findUnit( guard )->_extraActions );

    sw::SRPGRules twice          = _settings;
    twice._extraActionLimit      = 2;
    sw::SRPGBattlefield sweep    = makeField( 8, 8, "plain", twice, 7 );
    const int32         gunner   = sweep.addUnit( "gm", "rookie", sw::kPlayerTeam, sw::int2{ 2, 2 } ).value();
    const int32         closeFoe = sweep.addUnit( "dummy", "rookie", sw::kEnemyTeam, sw::int2{ 3, 2 } ).value();
    const int32         nextFoe  = sweep.addUnit( "dummy", "rookie", sw::kEnemyTeam, sw::int2{ 4, 2 } ).value();
    (void)sweep.addUnit( "dummy", "rookie", sw::kEnemyTeam, sw::int2{ 7, 7 } );
    sweep.startBattle();
    sweep.getMutableUnit( closeFoe )->_hp = 1;
    sweep.getMutableUnit( nextFoe )->_hp  = 1;
    SW_REQUIRE_EQUAL( sw::SRPGWeaponStatus::Ok, sweep.executeMapAttack( gunner, 3, sw::int2{ 7, 2 }, false, result ) );
    SW_EXPECT_EQUAL( 1, sweep.countAlive( sw::kEnemyTeam ) ); // 둘 다 격파되고 먼 적만 남았다
    SW_EXPECT_EQUAL( 1, sweep.findUnit( gunner )->_extraActions );
}

/**
 * @brief [SRPGCommanderAITest] 자동 진행: 아군 페이즈도 지휘관 AI 가 걸음마다 한 유닛씩 돌리면(자동 전투) 사람 명령 없이 승부가 난다. 격파로 얻은 추가 행동은 같은 유닛이 이어 쓴다
 */
SW_TEST_CASE_F( SRPGRulesTest, CommanderAutoBattleUsesExtraActions )
{
    _settings._extraActionLimit = 2;
    open( 8, 1 );
    const int32 hero = place( "striker", sw::kPlayerTeam, sw::int2{ 0, 0 } ).value();
    for ( int32 column = 2; column <= 6; column += 2 )
    {
        const int32 foe = place( "dummy", sw::kEnemyTeam, sw::int2{ column, 0 } ).value();
        unit( foe )._hp = 1;
    }
    _field->startBattle();
    sw::SRPGCommanderAI ai;
    ai.setSettings( SRPGCommanderTestUtil::makeSettings() );

    // 디렉터의 걸음과 같다: 지금 페이즈 팀의 유닛 하나를 움직이고, 움직일 유닛이 없으면 페이즈를 넘긴다
    int32 stepCount = 0;
    while ( _field->isBattleDecided() == false && stepCount < 16 )
    {
        if ( ai.runNext( *_field, _field->getPhaseTeam() ) == false )
            _field->endPhase();
        ++stepCount;
    }
    SW_EXPECT_TRUE( _field->isBattleDecided() );
    SW_EXPECT_EQUAL( 0, _field->countAlive( sw::kEnemyTeam ) );
    SW_EXPECT_EQUAL( 3, stepCount ); // 격파마다 다시 행동해 첫 아군 페이즈에 셋을 잇달아 격파했다
    SW_EXPECT_EQUAL( 1, _field->getTurn() );
    SW_EXPECT_EQUAL( 2, unit( hero )._extraActions );
}

/**
 * @brief [SRPGRulesTest] 사기 단계: 기력이 단계의 문턱에 닿으면 그 단계의 명중 · 크리티컬 보정을 받고 단계가 바뀔 때마다 알린다. 단계가 없는 규칙(빈 목록)은 보정이 없다. 문턱이 오름차순이 아닌 규칙은 읽기가 거절한다
 */
SW_TEST_CASE_F( SRPGRulesTest, MoraleTiers )
{
    SW_EXPECT_LOG( "SRPGCatalog.MoraleTiersOutOfOrder" );
    sw::SRPGMoraleTier high;
    high._morale    = 110;
    high._hitBonus  = 5;
    high._critBonus = 10;
    sw::SRPGMoraleTier peak;
    peak._morale              = 130;
    peak._hitBonus            = 10;
    peak._critBonus           = 25;
    _settings._listMoraleTier = { high, peak };
    open();
    const int32 attacker = place( "gm", sw::kPlayerTeam, sw::int2{ 0, 0 } ).value();
    const int32 target   = place( "gm", sw::kEnemyTeam, sw::int2{ 1, 0 } ).value();
    const auto  strike   = [this, attacker, target]()
    { return _field->computeStrike( attacker, unit( attacker )._cell, 0, target, unit( target )._cell ); };
    SW_EXPECT_EQUAL( 70, strike()._hit ); // 기력 100: 단계 없음(소총 70 + 10 - 운동성 10)
    SW_EXPECT_EQUAL( 10, strike()._crit );

    _field->addMorale( attacker, 9 );
    SW_EXPECT_EQUAL( 0, _field->getSettings().countMoraleTier( unit( attacker )._morale ) ); // 109 는 아직이다
    _field->addMorale( attacker, 1 );
    SW_EXPECT_EQUAL( 1, _field->getSettings().countMoraleTier( unit( attacker )._morale ) );
    SW_EXPECT_EQUAL( 1, countEvents( sw::SRPGEvent::Type::MoraleTier ) );
    SW_EXPECT_EQUAL( 75, strike()._hit );
    SW_EXPECT_EQUAL( 20, strike()._crit );
    SW_EXPECT_EQUAL( 1700, strike()._damage ); // 기력 110 %: 2200 - 500

    _field->addMorale( attacker, 20 ); // 130: 둘째 단계
    SW_EXPECT_EQUAL( 80, strike()._hit );
    SW_EXPECT_EQUAL( 35, strike()._crit );
    _field->addMorale( attacker, -1000 ); // 하한 50: 단계 없음
    SW_EXPECT_EQUAL( 70, strike()._hit );
    SW_EXPECT_EQUAL( 3, countEvents( sw::SRPGEvent::Type::MoraleTier ) ); // 첫 단계 · 둘째 단계 · 단계 없음

    sw::SRPGRules outOfOrder   = _settings;
    outOfOrder._listMoraleTier = { peak, high };
    sw::SRPGCatalog refused;
    SW_EXPECT_FALSE( refused.loadFromDetachedText( makeCatalogXML( makeRulesXML( outOfOrder ) ).c_str(), "SRPGTest" ) );
}

/**
 * @brief [SRPGRulesTest] 지원 유닛: 제 팀의 페이즈가 시작될 때 이웃한 아군의 HP · EN 을 정의의 상한까지 채운다. 먼 아군 · 적 · 가득 찬 아군은 건드리지 않고, 쓰러진 지원 유닛은 고치지 않는다
 */
SW_TEST_CASE_F( SRPGRulesTest, SupportUnitRepairsNeighbors )
{
    open();
    const int32 helper  = place( "tender", sw::kPlayerTeam, sw::int2{ 1, 1 } ).value();
    const int32 hurt    = place( "gm", sw::kPlayerTeam, sw::int2{ 1, 0 } ).value();
    const int32 distant = place( "gm", sw::kPlayerTeam, sw::int2{ 5, 5 } ).value();
    const int32 foe     = place( "gm", sw::kEnemyTeam, sw::int2{ 2, 1 } ).value();
    unit( hurt )._hp    = 1000;
    unit( hurt )._en    = 50;
    unit( distant )._hp = 1000;
    unit( foe )._hp     = 1000;
    _field->startBattle(); // 아군 페이즈가 시작되며 지원이 돈다
    SW_EXPECT_EQUAL( 1400, unit( hurt )._hp );
    SW_EXPECT_EQUAL( 80, unit( hurt )._en );
    SW_EXPECT_EQUAL( 1000, unit( distant )._hp );
    SW_EXPECT_EQUAL( 1000, unit( foe )._hp ); // 이웃이어도 적은 고치지 않는다
    SW_EXPECT_EQUAL( 1, countEvents( sw::SRPGEvent::Type::Supported ) );

    unit( hurt )._hp = 2900;
    unit( hurt )._en = 100;
    _field->endPhase(); // 적 페이즈에는 아군 지원이 돌지 않는다
    SW_EXPECT_EQUAL( 2900, unit( hurt )._hp );
    _field->endPhase(); // 다음 아군 페이즈: 상한까지만 채운다
    SW_EXPECT_EQUAL( 3000, unit( hurt )._hp );
    SW_EXPECT_EQUAL( 100, unit( hurt )._en );
    SW_EXPECT_EQUAL( 2, countEvents( sw::SRPGEvent::Type::Supported ) );
    _field->endPhase();
    _field->endPhase();
    SW_EXPECT_EQUAL( 2, countEvents( sw::SRPGEvent::Type::Supported ) ); // 가득 찬 아군은 알리지 않는다

    unit( hurt )._hp       = 1000;
    unit( helper )._bAlive = SW_FALSE;
    _field->endPhase();
    _field->endPhase();
    SW_EXPECT_EQUAL( 1000, unit( hurt )._hp );
}

/**
 * @brief [SRPGCampaignTest] 이긴 작전의 도전 조건은 맞은 것만 자금을 주고, 노획 규칙이 켜져 있으면 살아남은 적이 명단에 든다. 뽑기는 자금을 내고 무게가 있는 기체를 명단에 더하며 같은 판은 같은 순서로 나온다.
 *        자금이 모자라거나 파일럿을 모르거나 뽑기 값이 없는 카탈로그면 아무것도 바꾸지 않는다. 진 작전은 보상이 없다
 */
SW_TEST_CASE_F( SRPGRulesTest, CampaignRewardsCaptureAndDraw )
{
    _settings._drawCost = 100;
    open(); // 뽑기 값을 적은 카탈로그(`_listRuleCatalog` 의 마지막)로 전장을 연다
    const sw::SRPGCatalog& catalog = *_listRuleCatalog.back();
    sw::SRPGCampaign       campaign;
    SW_REQUIRE_TRUE( campaign.initialize( SRPGTestUtil::makeMapSettings( 3, 1, 1 ), 5 ) );
    (void)campaign.addRosterEntry( catalog, "gm", "rookie" );
    sw::vector<int32> listChoice;
    campaign.collectChoices( listChoice );
    SW_REQUIRE_TRUE( campaign.startMission( listChoice[0] ) );
    SW_REQUIRE_EQUAL( 1, campaign.deployRoster( *_field, {
                                                             sw::int2{ 0, 0 }
    } ) );
    const int32 boss  = place( "dummy", sw::kEnemyTeam, sw::int2{ 7, 7 } ).value();
    const int32 grunt = place( "runner", sw::kEnemyTeam, sw::int2{ 6, 7 } ).value();
    (void)grunt;
    _field->setCommander( boss, true );
    _field->startBattle();
    unit( boss )._bAlive = SW_FALSE; // 지휘관만 격파했다

    sw::SRPGChallenge fast;
    fast._type   = sw::SRPGChallengeType::WithinTurns;
    fast._value  = 3;
    fast._reward = 150;
    sw::SRPGChallenge clean;
    clean._type   = sw::SRPGChallengeType::NoUnitLost;
    clean._reward = 100;
    sw::SRPGChallenge sweep;
    sweep._type   = sw::SRPGChallengeType::DefeatAll;
    sweep._reward = 500;
    sw::SRPGMissionRule rule;
    rule._objective     = sw::SRPGObjective::DefeatCommander;
    rule._bCaptureOnWin = SW_TRUE;
    rule._listChallenge = { fast, clean, sweep };

    SW_EXPECT_FALSE( campaign.drawUnit( catalog, "rookie" ).has_value() ); // 자금이 없다
    campaign.finishMission( *_field, sw::MatchResult::Win, rule );
    SW_EXPECT_EQUAL( 250, campaign.getFunds() ); // 턴 안 · 무손실은 맞고, 졸개가 남아 전멸은 아니다
    SW_EXPECT_EQUAL( 2, campaign.getChallengeCount() );
    SW_EXPECT_EQUAL( 1, campaign.getCaptureCount() );
    SW_REQUIRE_EQUAL( size_t( 2 ), campaign.getRoster().size() );
    SW_EXPECT_EQUAL( sw::hashed_string( "runner" ), campaign.getRoster()[1]._unitID ); // 남은 졸개가 명단에 들었다
    SW_EXPECT_TRUE( campaign.getRoster()[1]._bCommander == SW_FALSE );

    sw::SRPGCampaign                      twin  = campaign;
    const sw::expected<sw::hashed_string> first = campaign.drawUnit( catalog, "rookie" );
    SW_REQUIRE_TRUE( first.has_value() );
    SW_EXPECT_EQUAL( 150, campaign.getFunds() );
    SW_EXPECT_EQUAL( 1, campaign.getDrawCount() );
    SW_REQUIRE_EQUAL( size_t( 3 ), campaign.getRoster().size() );
    SW_EXPECT_EQUAL( *first, campaign.getRoster()[2]._unitID );
    SW_EXPECT_TRUE( catalog.findUnit( *first )->_drawWeight > 0 ); // 무게가 있는 기체만 나온다
    const sw::expected<sw::hashed_string> twinFirst = twin.drawUnit( catalog, "rookie" );
    SW_REQUIRE_TRUE( twinFirst.has_value() );
    SW_EXPECT_EQUAL( *first, *twinFirst );                              // 같은 판 · 같은 횟수면 같은 기체다
    SW_EXPECT_FALSE( twin.drawUnit( _catalog, "rookie" ).has_value() ); // 뽑기 값이 0 인 카탈로그

    SW_EXPECT_FALSE( campaign.drawUnit( catalog, "nobody" ).has_value() ); // 모르는 파일럿: 자금 그대로
    SW_EXPECT_EQUAL( 150, campaign.getFunds() );
    SW_REQUIRE_TRUE( campaign.drawUnit( catalog, "rookie" ).has_value() );
    SW_EXPECT_EQUAL( 50, campaign.getFunds() );
    SW_EXPECT_FALSE( campaign.drawUnit( catalog, "rookie" ).has_value() ); // 50 < 100
    SW_EXPECT_EQUAL( 2, campaign.getDrawCount() );

    sw::Archive written;
    campaign.writeState( written );
    sw::SRPGCampaign restored;
    sw::Archive      reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( 50, restored.getFunds() );
    SW_EXPECT_EQUAL( 2, restored.getDrawCount() );
    SW_EXPECT_EQUAL( 1, restored.getCaptureCount() );

    campaign.collectChoices( listChoice );
    SW_REQUIRE_TRUE( campaign.startMission( listChoice[0] ) );
    campaign.finishMission( *_field, sw::MatchResult::Lose, rule ); // 진 작전은 보상도 노획도 없다
    SW_EXPECT_EQUAL( 50, campaign.getFunds() );
    SW_EXPECT_EQUAL( 1, campaign.getCaptureCount() );
}

/**
 * @brief [SRPGCatalogTest] 파일럿 능력치: 레벨 성장
 */
SW_TEST_CASE( SRPGCatalogTest, PilotStats )
{
    sw::SRPGPilotDef pilot;
    pilot._stats._shooting  = 20;
    pilot._growth._shooting = 3;
    SW_EXPECT_EQUAL( 20, pilot.computeStat( &sw::SRPGPilotStats::_shooting, 1 ) );
    SW_EXPECT_EQUAL( 29, pilot.computeStat( &sw::SRPGPilotStats::_shooting, 4 ) );
    SW_EXPECT_EQUAL( 20, pilot.computeStat( &sw::SRPGPilotStats::_shooting, -5 ) ); // 레벨이 낮아도 깎이지 않는다
}

/**
 * @brief [SRPGCatalogTest] 깨진 원소가 하나라도 있으면 파일째 거절하고 모두 알린다: 값이 모자란 비용 · 적성, MAP 패턴 없음 · 깨짐, MAP 아닌 무기의 패턴, 깨진 개발 레벨, 모르는 무기 · 개발 대상 · 원소. MAP 병기는 반격하지 않는다
 */
SW_TEST_CASE( SRPGCatalogTest, ReportsBrokenElements )
{
    SW_EXPECT_LOG( "XMLFields.ValueUnreadable" );
    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" );
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_LOG( "SRPGCatalog.MAPWeaponNeedsPattern" );
    SW_EXPECT_LOG( "SRPGCatalog.WeaponPatternButNo" );
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );
    SW_EXPECT_LOG( "Xml.UnknownElement" );
    const sw::string brokenXML = makeCatalogXML( makeRulesXML(), R"(
  <Terrain id="short" name="Short" cost="1 1 1"/>
  <Terrain id="long" name="Long" cost="1 1 1 1 1"/>
  <Terrain id="fine" name="Fine" cost="1 -1 2 0"/>
  <Weapon id="nopattern" name="A" map="Self"/>
  <Weapon id="badpattern" name="B" map="Target" pattern="x"/>
  <Weapon id="stray" name="C" pattern="1,0"/>
  <Weapon id="good" name="D" map="Self" pattern="1,0" counter="true"/>
  <Unit id="badaptitude" name="E" aptitude="A B"/>
  <Unit id="baddevelop" name="F"><Develop unitID="badaptitude" requiredLevel="0"/></Unit>
  <Mystery/>
</SRPGCatalog>)" );
    const sw::string cleanXML  = makeCatalogXML( makeRulesXML(), R"(
  <Terrain id="fine" name="Fine" cost="1 -1 2 0"/>
  <Weapon id="good" name="D" map="Self" pattern="1,0" counter="true"/>
</SRPGCatalog>)" );
    sw::SRPGCatalog  catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( cleanXML.c_str(), "SRPGTest" ) );
    SW_REQUIRE_TRUE( catalog.findTerrain( "fine" ) != nullptr );
    SW_EXPECT_EQUAL( -1, catalog.findTerrain( "fine" )->_arrMoveCost[1] );
    SW_EXPECT_EQUAL( 0, catalog.findTerrain( "fine" )->_arrMoveCost[3] );
    SW_REQUIRE_TRUE( catalog.findWeapon( "good" ) != nullptr );
    SW_EXPECT_FALSE( catalog.findWeapon( "good" )->_bCounter ); // 적어도 MAP 병기는 반격하지 않는다

    // 틀린 원소가 하나라도 있으면 파일째 로드 실패다. 카탈로그는 앞 내용 그대로이고 깨진 파일의 원소는 하나도 들어오지 않는다
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( brokenXML.c_str(), "SRPGTest" ) );
    SW_EXPECT_TRUE( catalog.findTerrain( "fine" ) != nullptr );
    SW_EXPECT_TRUE( catalog.findTerrain( "short" ) == nullptr );
    SW_EXPECT_TRUE( catalog.findWeapon( "nopattern" ) == nullptr );
    SW_EXPECT_TRUE( catalog.findUnit( "badaptitude" ) == nullptr );
    SW_EXPECT_TRUE( catalog.findUnit( "baddevelop" ) == nullptr );

    // 깨진 참조(ghost · phantom)는 로드 실패다. 카탈로그는 부르기 전 값 그대로다(새 카탈로그에 읽어 옮긴다).
    const sw::string brokenReferenceXML = makeCatalogXML( makeRulesXML(), R"(
  <Unit id="dangling" name="G" weapons="ghost"><Develop unitID="phantom" requiredLevel="2"/></Unit>
</SRPGCatalog>)" );
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( brokenReferenceXML.c_str(), "SRPGTest" ) );
    SW_EXPECT_TRUE( catalog.findUnit( "dangling" ) == nullptr );
    SW_EXPECT_TRUE( catalog.findWeapon( "good" ) != nullptr );
}

/** @brief [SRPGCatalogTest] 규칙(`<Rules>`) 없는 카탈로그 · 칸이 빠진 규칙 · 기력 순서가 틀린 규칙은 로드가 실패한다 — 전장이 C++ 기본값으로 열리지 않는다(감사 K-4) */
SW_TEST_CASE( SRPGCatalogTest, CatalogWithoutRulesIsRefused )
{
    SW_EXPECT_LOG( "Xml.RequiredElementMissing" );
    SW_EXPECT_LOG( "XMLFields.RequiredFieldMissing" );
    SW_EXPECT_LOG( "SRPGCatalog.RulesMoraleOutOfOrder" );
    sw::SRPGCatalog bare;
    SW_EXPECT_FALSE( bare.loadFromDetachedText( R"(<SRPGCatalog><Terrain id="plain" name="Plain"/></SRPGCatalog>)", "SRPGTest" ) );
    sw::SRPGCatalog partial;
    SW_EXPECT_FALSE( partial.loadFromDetachedText( R"(<SRPGCatalog><Rules baseHit="70"/><Terrain id="plain" name="Plain"/></SRPGCatalog>)", "SRPGTest" ) );
    // 기력 하한(120)이 시작 값(100)보다 크다. 나머지 칸은 맞는 규칙 그대로다.
    sw::SRPGCatalog valid;
    SW_REQUIRE_TRUE( valid.loadFromDetachedText( makeCatalogXML( makeRulesXML() ).c_str(), "SRPGTest" ) );
    sw::SRPGRules outOfOrder = valid.getRules();
    outOfOrder._moraleMin    = 120;
    sw::SRPGCatalog invalidOrder;
    SW_EXPECT_FALSE( invalidOrder.loadFromDetachedText( makeCatalogXML( makeRulesXML( outOfOrder ) ).c_str(), "SRPGTest" ) );
}

/** @brief [SRPGSurfaceTest] 밀치기는 차례당 한 번이고 갈 칸이 막히면 아무것도 쓰지 않는다. 높은 칸에서 밀면 낙하 피해를 받고, 불은 턴이 넘어갈 때 피해를 주며 상태 바이트에 실린다 */
SW_TEST_CASE( SRPGSurfaceTest, ShoveFallAndBurning )
{
    const sw::test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( domain.makeDiskPath( "rules.elements.xml" ), R"(<ElementRules stepTime="0.25">
  <Flag id="Flammable"/>
  <Status id="Burning" mode="Age"/>
  <Material id="Empty"/>
  <Material id="Grass" flags="Flammable" burnSteps="4"/>
  <Stimulus id="Fire"><On flag="Flammable" without="Burning" addStatus="Burning"/></Stimulus>
</ElementRules>)" )
                         .has_value() );
    // 유닛이 편마다 하나라 지원 규칙(켜진 채다)은 끼어들지 않는다.
    sw::string elementTable = "elementTable=\"";
    elementTable.append( sw::string_view{ sw::test::ScopedScratchDomain::makeID( "rules.elements.xml" ).str() } );
    elementTable.append( sw::string_view{ "\"" } );
    const sw::string xml = makeCatalogXML( makeRulesXML( sw::string_view{ elementTable } ), R"(
  <PilotCurve base="100" exponent="0" maxLevel="30"/><UnitCurve base="10" exponent="0" maxLevel="10"/>
  <Terrain id="plain" name="Plain"/><Terrain id="ledge" name="Ledge" height="1"/><Terrain id="tower" name="Tower" height="3"/><Terrain id="grass" name="Grass" surface="Grass"/>
  <Weapon id="torch" name="Torch" maxRange="1" power="100" hit="999" crit="-999" element="Fire"/>
  <Unit id="man" name="Man" hp="500" en="0" move="3" armor="0" weapons="torch"/>
  <Pilot id="rookie" name="Rookie" shooting="0" melee="0" reaction="0" awaken="0" defense="0"/>
</SRPGCatalog>)" );
    sw::SRPGCatalog  catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( xml.c_str(), "SRPGSurface" ) );
    sw::SRPGBattlefield field{ catalog, 4, 1, *catalog.findTerrain( "plain" ), 7 };
    SW_REQUIRE_TRUE( SRPGBattlefieldTestAccess::setTerrain( field, sw::int2{ 1, 0 }, "ledge" ) );
    SW_REQUIRE_TRUE( SRPGBattlefieldTestAccess::setTerrain( field, sw::int2{ 2, 0 }, "grass" ) );
    const sw::expected<int32> hero = field.addUnit( "man", "rookie", sw::kPlayerTeam, sw::int2{ 0, 0 } );
    const sw::expected<int32> foe  = field.addUnit( "man", "rookie", sw::kEnemyTeam, sw::int2{ 1, 0 } );
    SW_REQUIRE_TRUE( hero.has_value() && foe.has_value() );
    field.startBattle();

    SW_EXPECT_EQUAL( 1, field.computeHeight( sw::int2{ 1, 0 } ) );
    SW_EXPECT_TRUE( field.shoveUnit( *hero, *foe ) ); // 언덕(1) → 풀밭(0): 낙하 300
    SW_EXPECT_EQUAL( 2, field.findUnit( *foe )->_cell._x );
    SW_EXPECT_EQUAL( 200, field.findUnit( *foe )->_hp );

    // 겨눈 칸의 풀에 불이 붙고, 턴이 넘어가면 그 피해로 쓰러져 승부가 난다
    SW_REQUIRE_TRUE( field.moveUnit( *hero, sw::int2{ 1, 0 } ) );
    SW_EXPECT_FALSE( field.shoveUnit( *hero, *foe ) ); // 다시 이웃이고 뒤 칸이 비었어도 차례당 한 번
    sw::SRPGCombatResult result;
    SW_EXPECT_TRUE( field.executeAttack( *hero, 0, *foe, result ) == sw::SRPGWeaponStatus::Ok );
    SW_EXPECT_EQUAL( 1, field.countBurningCells() );
    SW_EXPECT_EQUAL( 100, field.findUnit( *foe )->_hp );

    sw::Archive written;
    field.writeState( written );
    sw::SRPGBattlefield restored{ catalog, 4, 1, *catalog.findTerrain( "plain" ), 1 };
    SW_REQUIRE_TRUE( sw::StateBytesTestUtil::readFrom( written, restored ) );
    SW_EXPECT_EQUAL( 1, restored.countBurningCells() );

    field.endPhase(); // 아군 페이즈 끝 → 적 페이즈
    field.endPhase(); // 적 페이즈 끝 → 턴이 오르며 불 피해
    SW_EXPECT_TRUE( field.findUnit( *foe )->_bAlive == SW_FALSE );
    SW_EXPECT_TRUE( field.isBattleDecided() );

    // 막힌 곳(격자 끝 · 더 높은 칸)으로는 밀리지 않고 보조 행동도 남는다
    sw::SRPGBattlefield wall{ catalog, 3, 1, *catalog.findTerrain( "plain" ), 7 };
    SW_REQUIRE_TRUE( SRPGBattlefieldTestAccess::setTerrain( wall, sw::int2{ 2, 0 }, "tower" ) );
    const sw::expected<int32> pusher = wall.addUnit( "man", "rookie", sw::kPlayerTeam, sw::int2{ 0, 0 } );
    const sw::expected<int32> target = wall.addUnit( "man", "rookie", sw::kEnemyTeam, sw::int2{ 1, 0 } );
    SW_REQUIRE_TRUE( pusher.has_value() && target.has_value() );
    wall.startBattle();
    SW_EXPECT_FALSE( wall.shoveUnit( *pusher, *target ) );
    SW_EXPECT_TRUE( wall.findUnit( *pusher )->_bShoveUsed == SW_FALSE );
}

SW_TEST_FILE_END()
