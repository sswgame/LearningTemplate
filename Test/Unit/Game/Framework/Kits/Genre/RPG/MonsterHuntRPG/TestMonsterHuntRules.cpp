#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/RPG/MonsterHuntRPG/MonsterHuntAlchemy.h"
#include "Game/Framework/Kits/Genre/RPG/MonsterHuntRPG/MonsterHuntBestiary.h"
#include "Game/Framework/Kits/Genre/RPG/MonsterHuntRPG/MonsterHuntCatalog.h"
#include "Game/Framework/Kits/Genre/RPG/MonsterHuntRPG/MonsterHuntCombat.h"
#include "Game/Framework/Kits/Genre/RPG/MonsterHuntRPG/MonsterHuntInvestigation.h"
#include "Game/Framework/Kits/Genre/RPG/MonsterHuntRPG/MonsterHuntMutagens.h"
#include "Game/Framework/Runtime/Base/GameData/StatBlock.h"
#include "Game/Framework/Runtime/Character/Combat/Damage/ElementChart.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/SkillTreeCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLog.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Kits/Genre/RPG/MonsterHuntRPG/MonsterHuntMutagensTestAccess.h"
#include "Unit/Game/Framework/Runtime/Character/Combat/Damage/ElementChartTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestMonsterHuntRules )
using namespace sw;

namespace
{
    /** @struct MonsterHuntCombatTestAccess @brief `MonsterHuntCombat` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MonsterHuntCombatTestAccess
    {
        static constexpr const utf8* kGetActionCost = "getActionCost";

        static float32 getActionCost( const MonsterHuntCombat& self, MonsterHuntAction action ) { return test::ReflectedMethod<float32( MonsterHuntAction )>::call( self, kGetActionCost, action ); }
    };

    /** @struct MonsterHuntAlchemyTestAccess @brief `MonsterHuntAlchemy` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MonsterHuntAlchemyTestAccess
    {
        static constexpr const utf8* kGetCharges = "getCharges";
        static constexpr const utf8* kGetOilElement = "getOilElement";

        static int32         getCharges( const MonsterHuntAlchemy& self, const hashed_string& itemID ) { return test::ReflectedMethod<int32( const hashed_string& )>::call( self, kGetCharges, itemID ); }
        static hashed_string getOilElement( const MonsterHuntAlchemy& self ) { return test::ReflectedMethod<hashed_string()>::call( self, kGetOilElement ); }
    };
} // namespace

// 위쳐 키트의 규칙: 연금술(독성 상한 · 묶인 독성 · 오일 · 명상), 도감(지식 단계), 전투(스태미나 · 표식 · 아드레날린), 계약 조사(순서 · 단서 없는 단계), 흥정(분노 · 한도 · 큰 요구),
// 변이 슬롯, 스킬 트리(층 되짚기), 카탈로그 오류, 상태 바이트의 범위 검사. 상태 바이트는 객체의 리플렉션 칸 하나만 범위 밖 값으로 바꿔 `writeState` 로 쓴다(정상 값이 읽히는 것을 함께 본다). 키트 Game_MonsterHuntRPG(nogpu).

namespace
{
    // getter 가 없는 칸은 반사로 읽는다. 칸 이름은 여기 한 곳에만 적는다(이름이 바뀌면 치명 오류로 멈춘다).
    constexpr const utf8* kEffectListField = "_listEffect";
    constexpr const utf8* kStepIndexField  = "_stepIndex";

    /** @brief 지금 돌고 있는 효과 목록입니다(`_listEffect`). */
    const sw::vector<sw::MonsterHuntActiveEffect>& getActiveEffects( const sw::MonsterHuntAlchemy& alchemy )
    {
        return sw::test::ReflectedFieldRead::readReference<sw::vector<sw::MonsterHuntActiveEffect>>( alchemy, kEffectListField );
    }

    int32 getStepIndex( const sw::MonsterHuntInvestigation& investigation )
    {
        return sw::test::ReflectedFieldRead::read<int32>( investigation, kStepIndexField );
    }

    constexpr const utf8* kMonsterHuntXML =R"(<MonsterHuntCatalog>
  <Alchemy maxToxicity="100" toxicityDecay="2" alcohol="spirit,gull"/>
  <Combat stamina="100" regen="10" delay="1" fast="0" strong="10" dodge="5" roll="10" adrenalineMax="3" adrenalinePerHit="0.1" adrenalineLoss="1" adrenalineBonus="0.1" intensityStat="signIntensity"/>
  <Monster id="ghoul" category="Necrophage" maxKnowledge="3" readLevel="3" killsPerLevel="2" killCap="2" investigateLevel="1">
    <Weakness type="Oil" id="necro_oil" knowledge="1"/>
    <Weakness type="Sign" id="igni" knowledge="2"/>
    <Weakness type="Bomb" id="grapeshot" knowledge="3"/>
  </Monster>
  <Sign id="igni" element="Fire" cost="30" altCost="80" power="20" altPowerScale="1.5" altSkill="firestream"/>
  <Sign id="quen" cost="0" altCost="0" power="5"/>
  <Status id="burning" duration="4" tick="2" damage="3" speed="0.8"/>
  <SkillColor skill="red_a" color="Red"/>
  <SkillColor skill="red_b" color="Red"/>
  <SkillColor skill="blue_a" color="Blue"/>
  <Mutagen id="red_m" color="Red" stat="attackPower" value="5" matchValue="2"/>
  <SlotGroup level="1" slots="2"/>
  <SlotGroup level="5" slots="1"/>
  <Contract id="griffin" reward="100" limit="1.5" angerMax="1" angerScale="1" angerPerRound="0.1">
    <Step id="tracks">
      <Clue id="blood" position="0,0,0" radius="2" order="0"/>
      <Clue id="feather" position="10,0,0" radius="2" order="1"/>
    </Step>
    <Step id="nest"><Clue id="eggs" position="20,0,0" radius="1" order="0"/></Step>
  </Contract>
  <Contract id="interview" reward="100">
    <Step id="talk"/>
    <Step id="search"><Clue id="note" position="0,0,0" radius="1"/></Step>
    <Step id="report"/>
  </Contract>
  <Contract id="no_steps" reward="100"/>
  <Contract id="calm" reward="100" limit="1.5" angerMax="1" angerScale="0" angerPerRound="0"/>
  <Contract id="rounds" reward="100" limit="1" angerMax="1" angerScale="0" angerPerRound="0.25"/>
  <Contract id="free" reward="0" limit="1" angerMax="1" angerScale="1" angerPerRound="0.1"/>
</MonsterHuntCatalog>)";

    constexpr const utf8* kMonsterHuntItemXML = R"(<ItemCatalog>
  <Item id="herb" maxStack="50"/>
  <Item id="spirit" maxStack="50"/>
  <Item id="gull" maxStack="50"/>
  <Item id="swallow" maxStack="10"><MonsterHuntAlchemy type="Potion" toxicity="20" duration="10" charges="2"/></Item>
  <Item id="thunder" maxStack="10"><MonsterHuntAlchemy type="Potion" toxicity="80" duration="10" charges="1"/></Item>
  <Item id="decoct" maxStack="10"><MonsterHuntAlchemy type="Decoction" toxicity="70" duration="30" charges="2"/></Item>
  <Item id="necro_oil" maxStack="10"><MonsterHuntAlchemy type="Oil" element="Silver" hits="2" charges="1"/></Item>
  <Item id="beast_oil" maxStack="10"><MonsterHuntAlchemy type="Oil" element="Beast" hits="3" charges="1"/></Item>
  <Item id="grapeshot" maxStack="10"><MonsterHuntAlchemy type="Bomb" element="Fire" charges="2"/></Item>
</ItemCatalog>)";

    constexpr const utf8* kMonsterHuntRecipeXML = R"(<RecipeCatalog>
  <Recipe id="make_swallow"><In item="herb"/><Out item="swallow"/></Recipe>
  <Recipe id="make_thunder"><In item="herb"/><Out item="thunder"/></Recipe>
  <Recipe id="make_decoct"><In item="herb"/><Out item="decoct"/></Recipe>
  <Recipe id="make_necro_oil"><In item="herb"/><Out item="necro_oil"/></Recipe>
  <Recipe id="make_beast_oil"><In item="herb"/><Out item="beast_oil"/></Recipe>
  <Recipe id="make_grapeshot"><In item="herb"/><Out item="grapeshot"/></Recipe>
</RecipeCatalog>)";

    constexpr const utf8* kSkillTreeXML = R"(<SkillTreeCatalog><Tree id="combat">
  <Skill id="base" maxRank="2" cost="1"><Stats attack="5"/></Skill>
  <Skill id="power" cost="2" level="3" ability="PowerStrike"><Require skillID="base" rank="2"/></Skill>
  <Skill id="stance_a" cost="1" spent="2" group="stance"/>
  <Skill id="stance_b" cost="1" spent="2" group="stance"/>
</Tree><Tree id="tiers">
  <Skill id="floor" cost="1"/>
  <Skill id="upper_a" cost="1" spent="1"/>
  <Skill id="upper_b" cost="1" spent="1"/>
</Tree></SkillTreeCatalog>)";

    constexpr float32 kMonsterHuntTolerance = sw::MathUtil::kCoarseEpsilon;

    // MonsterHuntCombat · MonsterHuntInvestigation 의 PROPERTY( RuntimeState ) 칸 이름
    constexpr const utf8* kAdrenalineField = "_adrenaline";
    constexpr const utf8* kAngerField      = "_anger";

    float32 readAdrenaline( const sw::MonsterHuntCombat& combat ) { return sw::test::ReflectedFieldRead::read<float32>( combat, kAdrenalineField ); }
    template<typename T>
    float32 readAnger( const T& owner ) { return sw::test::ReflectedFieldRead::read<float32>( owner, kAngerField ); }

    /** @brief 카탈로그 · 인벤토리 · 연금술을 갖춘 판입니다. 재료는 넉넉합니다. */
    struct MonsterHuntAlchemyTest
    {
        sw::MonsterHuntCatalog _catalog{};
        sw::ItemCatalog        _itemCatalog{};
        sw::RecipeCatalog      _recipeCatalog{};
        sw::Inventory          _inventory{ _itemCatalog, 16 }; ///< 카탈로그는 빌리기만 한다 — 아래 생성자 본문이 읽는다
        sw::MonsterHuntAlchemy _alchemy{ _catalog, _recipeCatalog, _itemCatalog };

        MonsterHuntAlchemyTest()
        {
            SW_REQUIRE_TRUE( _catalog.loadFromDetachedText( kMonsterHuntXML, "MonsterHuntTest" ) );
            SW_REQUIRE_TRUE( _itemCatalog.loadFromDetachedText( kMonsterHuntItemXML, "MonsterHuntTest" ) );
            SW_REQUIRE_TRUE( _recipeCatalog.loadFromDetachedText( kMonsterHuntRecipeXML, "MonsterHuntTest" ) );
            SW_EXPECT_EQUAL( 40, _inventory.addItem( "herb", 40 ) );
        }

        void brew( const sw::hashed_string& recipeID ) { SW_EXPECT_EQUAL( sw::CraftResult::Ok, _alchemy.brew( recipeID, _inventory, sw::hashed_string{}, 1 ) ); }

        /** @brief 묶음 하나씩(충전 · 효과)을 쓴 상태를 읽습니다. 형식이 맞으면 결과는 값의 범위만 가른다. */
        bool readFixture( int32 charges, float32 lockedToxicity, const sw::hashed_string& oilID, int32 oilHits )
        {
            // 상태는 전부 리플렉션 칸(빈 제작기, 충전, 도는 효과, 오일, 묶이지 않은 독성, 오일 적중)이라 연금술 하나의 칸을 바꿔 리플렉션 코덱으로 쓴다. 머리 · 칸 순서를 베끼지 않는다
            sw::MonsterHuntAlchemy::ChargeEntry entry;
            entry._itemID  = "swallow";
            entry._charges = charges;
            sw::MonsterHuntActiveEffect effect;
            effect._itemID         = "decoct";
            effect._remaining      = sw::Countdown( sw::Duration::fromSeconds( 5 ) );
            effect._lockedToxicity = lockedToxicity;
            sw::MonsterHuntAlchemy    reflected{ _catalog, _recipeCatalog, _itemCatalog };
            sw::test::ReflectedFieldRead::edit<sw::vector<sw::MonsterHuntAlchemy::ChargeEntry>>( reflected, "_listCharge" ).push_back( entry );
            sw::test::ReflectedFieldRead::edit<sw::vector<sw::MonsterHuntActiveEffect>>( reflected, "_listEffect" ).push_back( effect );
            sw::test::ReflectedFieldRead::edit<sw::hashed_string>( reflected, "_oilID" ) = oilID;
            sw::test::ReflectedFieldRead::edit<int32>( reflected, "_oilHits" )           = oilHits;
            sw::Archive written;
            sw::StateIO io( written );
            io.reflected( reflected );
            return sw::StateBytesTestUtil::readFrom( written, _alchemy );
        }
    };

    /** @brief 전투 하나와 표식에 쓰는 상성 테이블 · 능력치입니다. */
    struct MonsterHuntCombatTest
    {
        sw::MonsterHuntCatalog              _catalog{};
        sw::ElementChart                    _chart{};
        sw::StatBlock                       _stats{};
        sw::optional<sw::MonsterHuntCombat> _combat{}; ///< 카탈로그를 읽은 뒤 만든다(기본 생성자가 없다)

        MonsterHuntCombatTest()
        {
            SW_REQUIRE_TRUE( _catalog.loadFromDetachedText( kMonsterHuntXML, "MonsterHuntTest" ) );
            sw::ElementChartTestAccess::addElement( _chart, "Fire" );
            sw::ElementStatusChance burn;
            burn._element = "Fire";
            burn._status  = "Burn";
            burn._chance  = 0.5f;
            sw::ElementChartTestAccess::addStatusChance( _chart, burn );
            _combat = sw::MonsterHuntCombat::make( _catalog, 7 );
            SW_REQUIRE_TRUE( _combat.has_value() );
        }

        bool readFixture( float32 adrenaline )
        {
            sw::optional<sw::MonsterHuntCombat> made = sw::MonsterHuntCombat::make( _catalog, 7 );
            if ( made.has_value() == false )
                return false;
            sw::MonsterHuntCombat&    reflected                                           = *made;
            sw::test::ReflectedFieldRead::edit<float32>( reflected, "_adrenaline" ) = adrenaline;
            sw::test::ReflectedFieldRead::edit<sw::DeterministicRandom32>( reflected, "_random" ).setSeed( 7 );
            sw::test::ReflectedFieldRead::edit<sw::RegenGauge>( reflected, "_stamina" ) = _combat->getStamina();
            sw::Archive written;
            sw::StateIO io( written );
            io.reflected( reflected );
            return sw::StateBytesTestUtil::readFrom( written, *_combat );
        }
    };

    /** @brief 계약 조사의 판입니다. */
    struct MonsterHuntContractTest
    {
        sw::QuestLog           _questLog{ sw::QuestCatalog::getEmpty() }; ///< 진행 중인 퀘스트가 없는 일지
        sw::MonsterHuntCatalog _catalog{};

        MonsterHuntContractTest() { SW_REQUIRE_TRUE( _catalog.loadFromDetachedText( kMonsterHuntXML, "MonsterHuntTest" ) ); }

        static sw::vector<sw::MonsterHuntInvestigationEvent> pollAll( sw::MonsterHuntInvestigation& investigation )
        {
            sw::vector<sw::MonsterHuntInvestigationEvent> listEvent;
            investigation.pollEvents( listEvent );
            return listEvent;
        }

        bool readFixtureInvestigation( sw::MonsterHuntInvestigation& investigation, const sw::hashed_string& contractID, int32 stepIndex, const sw::vector<sw::hashed_string>& listFound )
        {
            sw::optional<sw::MonsterHuntInvestigation> made = sw::MonsterHuntInvestigation::make( _catalog, "griffin", _questLog ); // 칸은 아래에서 덮는다
            if ( made.has_value() == false )
                return false;
            sw::MonsterHuntInvestigation& reflected = *made;
            sw::ClueBoard&                board     = sw::test::ReflectedFieldRead::edit<sw::ClueBoard>( reflected, "_clueBoard" );
            board.clear();
            for ( const sw::hashed_string& clueID : listFound )
            {
                (void)board.addClue( clueID ); // 겹친 단서를 넣는 사례는 없다
            }
            sw::test::ReflectedFieldRead::edit<int32>( reflected, "_stepIndex" ) = stepIndex;
            sw::Archive written;
            sw::StateIO io( written );
            io.reflected( reflected );
            sw::StateIO::writeName( written, contractID ); // 계약 id 는 private 이고 리플렉션 밖이라 손 본문으로 남긴다
            return sw::StateBytesTestUtil::readFrom( written, investigation );
        }

        bool readFixtureHaggle( sw::MonsterHuntHaggle& haggle, const sw::hashed_string& contractID, float32 anger, int32 offer, int32 finalReward, uint8 bClosed )
        {
            sw::optional<sw::MonsterHuntHaggle> made = sw::MonsterHuntHaggle::make( _catalog, "griffin" ); // 칸은 아래에서 덮는다
            if ( made.has_value() == false )
                return false;
            sw::MonsterHuntHaggle&    reflected                                          = *made;
            sw::test::ReflectedFieldRead::edit<float32>( reflected, "_anger" )     = anger;
            sw::test::ReflectedFieldRead::edit<int32>( reflected, "_offer" )       = offer;
            sw::test::ReflectedFieldRead::edit<int32>( reflected, "_finalReward" ) = finalReward;
            sw::test::ReflectedFieldRead::edit<uint8>( reflected, "_bClosed" )     = bClosed;
            sw::Archive written;
            sw::StateIO io( written );
            io.reflected( reflected );
            sw::StateIO::writeName( written, contractID ); // 계약 id 는 private 이고 리플렉션 밖이라 손 본문으로 남긴다
            return sw::StateBytesTestUtil::readFrom( written, haggle );
        }
    };

    /** @brief 변이 슬롯의 판입니다(1 그룹은 레벨 1 · 슬롯 둘, 2 그룹은 레벨 5 · 슬롯 하나). */
    struct MonsterHuntMutagensTest
    {
        sw::MonsterHuntCatalog                _catalog{};
        sw::optional<sw::MonsterHuntMutagens> _mutagens{}; ///< 카탈로그를 읽은 뒤 만든다(슬롯 그룹이 카탈로그에서 나온다)

        MonsterHuntMutagensTest()
        {
            SW_REQUIRE_TRUE( _catalog.loadFromDetachedText( kMonsterHuntXML, "MonsterHuntTest" ) );
            _mutagens.emplace( _catalog, 3 );
        }

        bool readFixture( int32 level, const sw::hashed_string& slot00, const sw::hashed_string& slot01, const sw::hashed_string& slot10, const sw::hashed_string& mutagen0 )
        {
            // 상태는 전부 리플렉션 칸(그룹 · 캐릭터 레벨)이라 변이 슬롯 하나의 칸을 바꿔 writeState 로 쓴다
            sw::MonsterHuntMutagens::Group group0;
            group0._listSkill.push_back( slot00 );
            group0._listSkill.push_back( slot01 );
            group0._mutagenID = mutagen0;
            sw::MonsterHuntMutagens::Group group1;
            group1._listSkill.push_back( slot10 );
            sw::MonsterHuntMutagens                     source{ _catalog, 3 };
            sw::vector<sw::MonsterHuntMutagens::Group>& listGroup = sw::test::ReflectedFieldRead::edit<sw::vector<sw::MonsterHuntMutagens::Group>>( source, "_listGroup" );
            listGroup.clear(); // 카탈로그가 깐 빈 그룹을 비우고 고른 칸으로 채운다
            listGroup.push_back( group0 );
            listGroup.push_back( group1 );
            sw::test::ReflectedFieldRead::edit<int32>( source, "_characterLevel" ) = level;
            sw::Archive written;
            source.writeState( written );
            return sw::StateBytesTestUtil::readFrom( written, *_mutagens );
        }
    };

    /** @brief 스킬 트리 카탈로그를 읽어 둔 판입니다. */
    struct SkillTreeStateTest
    {
        sw::SkillTreeCatalog _catalog{};
        sw::SkillTreeState   _state{};

        SkillTreeStateTest() { SW_REQUIRE_TRUE( _catalog.loadFromDetachedText( kSkillTreeXML, "MonsterHuntTest" ) ); }
    };

    /** @brief 결정성 도우미가 기본 생성하는 묶음입니다. 전투 자원은 기본 생성자가 없어 setup 에서 채웁니다. */
    struct MonsterHuntCombatRun
    {
        sw::optional<sw::MonsterHuntCombat> _combat{};

        SW_DECLARE_STATE_IO( StateReadMode::InPlace )
        {
            io.value( *_combat );
        }
    };
} // namespace

/**
 * @brief [MonsterHuntAlchemyTest] 독성은 상한과 정확히 같아질 때까지 마실 수 있고, 넘으면 거절하며 충전을 쓰지 않는다
 */
SW_TEST_CASE_F( MonsterHuntAlchemyTest, ToxicityCapIsInclusiveAndRefusalSpendsNothing )
{
    brew( "make_swallow" );
    brew( "make_thunder" );
    SW_EXPECT_EQUAL( 2, MonsterHuntAlchemyTestAccess::getCharges( _alchemy, "swallow" ) );

    SW_EXPECT_EQUAL( sw::MonsterHuntUseResult::Ok, _alchemy.drink( "thunder", _inventory ) );
    SW_EXPECT_EQUAL( sw::MonsterHuntUseResult::Ok, _alchemy.drink( "swallow", _inventory ) );
    SW_EXPECT_NEAR( 100.0f, _alchemy.getToxicity(), kMonsterHuntTolerance );

    SW_EXPECT_EQUAL( sw::MonsterHuntUseResult::TooToxic, _alchemy.drink( "swallow", _inventory ) );
    SW_EXPECT_EQUAL( 1, MonsterHuntAlchemyTestAccess::getCharges( _alchemy, "swallow" ) );
    SW_EXPECT_NEAR( 100.0f, _alchemy.getToxicity(), kMonsterHuntTolerance );
}

/**
 * @brief [MonsterHuntAlchemyTest] 변이 혼합물의 독성은 줄지 않다가 효과가 끝날 때 풀리고, 돌고 있는 동안은 다시 마시지 못한다. 묶이지 않은 독성만 줄어든다
 */
SW_TEST_CASE_F( MonsterHuntAlchemyTest, DecoctionLocksToxicityUntilItEnds )
{
    brew( "make_decoct" );
    brew( "make_swallow" );
    SW_EXPECT_EQUAL( sw::MonsterHuntUseResult::Ok, _alchemy.drink( "decoct", _inventory ) );
    SW_EXPECT_EQUAL( sw::MonsterHuntUseResult::AlreadyActive, _alchemy.drink( "decoct", _inventory ) );
    SW_EXPECT_EQUAL( 1, MonsterHuntAlchemyTestAccess::getCharges( _alchemy, "decoct" ) );
    SW_EXPECT_EQUAL( sw::MonsterHuntUseResult::Ok, _alchemy.drink( "swallow", _inventory ) );
    SW_EXPECT_NEAR( 90.0f, _alchemy.getToxicity(), kMonsterHuntTolerance );

    _alchemy.update( sw::GameSeconds{ 5.0f } ); // 묶이지 않은 20 이 10 으로 준다
    SW_EXPECT_NEAR( 80.0f, _alchemy.getToxicity(), kMonsterHuntTolerance );

    _alchemy.update( sw::GameSeconds{ -100.0f } ); // 되돌리지 않는다
    _alchemy.update( sw::GameSeconds{ 0.0f } );
    SW_EXPECT_NEAR( 80.0f, _alchemy.getToxicity(), kMonsterHuntTolerance );
    SW_EXPECT_TRUE( _alchemy.isEffectActive( "decoct" ) );

    _alchemy.update( sw::GameSeconds{ 25.0f } );
    SW_EXPECT_NEAR( 0.0f, _alchemy.getToxicity(), kMonsterHuntTolerance ); // 바닥 아래로 내려가지 않는다
    SW_EXPECT_TRUE( getActiveEffects( _alchemy ).empty() );
    SW_EXPECT_EQUAL( sw::MonsterHuntUseResult::Ok, _alchemy.drink( "decoct", _inventory ) );
}

/**
 * @brief [MonsterHuntAlchemyTest] 같은 물약을 다시 마시면 효과는 겹치지 않고 시간만 새로 시작하며 독성은 다시 오른다
 */
SW_TEST_CASE_F( MonsterHuntAlchemyTest, RedrinkingPotionRestartsItsEffect )
{
    brew( "make_swallow" );
    SW_EXPECT_EQUAL( sw::MonsterHuntUseResult::Ok, _alchemy.drink( "swallow", _inventory ) );
    _alchemy.update( sw::GameSeconds{ 4.0f } );
    SW_EXPECT_EQUAL( sw::MonsterHuntUseResult::Ok, _alchemy.drink( "swallow", _inventory ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), getActiveEffects( _alchemy ).size() );
    SW_EXPECT_NEAR( 10.0f, getActiveEffects( _alchemy )[0]._remaining.getRemaining(), kMonsterHuntTolerance );
    SW_EXPECT_NEAR( 32.0f, _alchemy.getToxicity(), kMonsterHuntTolerance );
    SW_EXPECT_EQUAL( sw::MonsterHuntUseResult::NoCharges, _alchemy.drink( "swallow", _inventory ) );
}

/**
 * @brief [MonsterHuntAlchemyTest] 쓰는 길마다 종류를 가리고, 모르는 것 · 만들지 않은 것을 거절한다. 실패한 폭탄은 속성을 남기지 않는다
 */
SW_TEST_CASE_F( MonsterHuntAlchemyTest, UsePathsRefuseWrongTypesAndMissingItems )
{
    sw::hashed_string element( "stale" );
    SW_EXPECT_EQUAL( sw::MonsterHuntUseResult::UnknownItem, _alchemy.drink( "nothing", _inventory ) );
    SW_EXPECT_EQUAL( sw::MonsterHuntUseResult::UnknownItem, _alchemy.applyOil( "nothing", _inventory ) );
    SW_EXPECT_EQUAL( sw::MonsterHuntUseResult::UnknownItem, _alchemy.throwBomb( "nothing", _inventory, element ) );
    SW_EXPECT_TRUE( element.empty() );

    SW_EXPECT_EQUAL( sw::MonsterHuntUseResult::NotInInventory, _alchemy.drink( "swallow", _inventory ) );
    SW_EXPECT_EQUAL( sw::MonsterHuntUseResult::WrongType, _alchemy.drink( "necro_oil", _inventory ) );
    SW_EXPECT_EQUAL( sw::MonsterHuntUseResult::WrongType, _alchemy.applyOil( "swallow", _inventory ) );
    SW_EXPECT_EQUAL( sw::MonsterHuntUseResult::WrongType, _alchemy.throwBomb( "swallow", _inventory, element ) );

    brew( "make_grapeshot" );
    SW_EXPECT_EQUAL( sw::MonsterHuntUseResult::Ok, _alchemy.throwBomb( "grapeshot", _inventory, element ) );
    SW_EXPECT_EQUAL( sw::hashed_string( "Fire" ), element );
    SW_EXPECT_EQUAL( 1, MonsterHuntAlchemyTestAccess::getCharges( _alchemy, "grapeshot" ) );
}

/**
 * @brief [MonsterHuntAlchemyTest] 오일은 적중 횟수만큼 속성을 돌려주고 다하면 지워진다. 새 오일은 앞의 것을 지운다
 */
SW_TEST_CASE_F( MonsterHuntAlchemyTest, OilRunsOutAfterItsHits )
{
    brew( "make_necro_oil" );
    brew( "make_beast_oil" );
    SW_EXPECT_TRUE( _alchemy.consumeOilHit().empty() ); // 바르기 전

    SW_EXPECT_EQUAL( sw::MonsterHuntUseResult::Ok, _alchemy.applyOil( "necro_oil", _inventory ) );
    SW_EXPECT_EQUAL( sw::hashed_string( "Silver" ), _alchemy.consumeOilHit() );
    SW_EXPECT_EQUAL( sw::hashed_string( "Silver" ), _alchemy.consumeOilHit() );
    SW_EXPECT_TRUE( _alchemy.consumeOilHit().empty() );
    SW_EXPECT_EQUAL( 0, _alchemy.getOilHits() );
    SW_EXPECT_TRUE( MonsterHuntAlchemyTestAccess::getOilElement( _alchemy ).empty() );
    SW_EXPECT_EQUAL( sw::MonsterHuntUseResult::NoCharges, _alchemy.applyOil( "necro_oil", _inventory ) );

    SW_EXPECT_TRUE( _alchemy.meditate( _inventory ) == false ); // 술이 없다
    SW_EXPECT_EQUAL( 3, _inventory.addItem( "gull", 3 ) );
    SW_REQUIRE_TRUE( _alchemy.meditate( _inventory ) );
    SW_EXPECT_EQUAL( sw::MonsterHuntUseResult::Ok, _alchemy.applyOil( "necro_oil", _inventory ) );
    SW_EXPECT_EQUAL( sw::hashed_string( "Silver" ), _alchemy.consumeOilHit() );
    SW_EXPECT_EQUAL( sw::MonsterHuntUseResult::Ok, _alchemy.applyOil( "beast_oil", _inventory ) );
    SW_EXPECT_EQUAL( 3, _alchemy.getOilHits() );
    SW_EXPECT_EQUAL( sw::hashed_string( "Beast" ), MonsterHuntAlchemyTestAccess::getOilElement( _alchemy ) );
}

/**
 * @brief [MonsterHuntAlchemyTest] 명상은 앞에 적힌 술부터 하나만 쓰고, 인벤토리에 있는 물건만 채운다
 */
SW_TEST_CASE_F( MonsterHuntAlchemyTest, MeditationSpendsFirstAlcoholAndRefillsOwnedItems )
{
    brew( "make_swallow" );
    SW_EXPECT_EQUAL( sw::MonsterHuntUseResult::Ok, _alchemy.drink( "swallow", _inventory ) );
    SW_EXPECT_EQUAL( sw::MonsterHuntUseResult::Ok, _alchemy.drink( "swallow", _inventory ) );
    SW_EXPECT_EQUAL( 0, MonsterHuntAlchemyTestAccess::getCharges( _alchemy, "swallow" ) );
    SW_EXPECT_FALSE( _alchemy.meditate( _inventory ) );

    SW_EXPECT_EQUAL( 1, _inventory.addItem( "spirit", 1 ) );
    SW_EXPECT_EQUAL( 1, _inventory.addItem( "gull", 1 ) );
    SW_REQUIRE_TRUE( _alchemy.meditate( _inventory ) );
    SW_EXPECT_EQUAL( 0, _inventory.getItemCount( "spirit" ) );
    SW_EXPECT_EQUAL( 1, _inventory.getItemCount( "gull" ) );
    SW_EXPECT_EQUAL( 2, MonsterHuntAlchemyTestAccess::getCharges( _alchemy, "swallow" ) );
    SW_EXPECT_EQUAL( 0, MonsterHuntAlchemyTestAccess::getCharges( _alchemy, "thunder" ) ); // 만든 적이 없다
}

/**
 * @brief [MonsterHuntAlchemyTest] 상태를 쓰고 읽으면 충전 · 효과 · 오일 · 독성이 같다
 */
SW_TEST_CASE_F( MonsterHuntAlchemyTest, StateRoundTrips )
{
    brew( "make_swallow" );
    brew( "make_decoct" );
    brew( "make_necro_oil" );
    SW_EXPECT_EQUAL( sw::MonsterHuntUseResult::Ok, _alchemy.drink( "decoct", _inventory ) );
    SW_EXPECT_EQUAL( sw::MonsterHuntUseResult::Ok, _alchemy.drink( "swallow", _inventory ) );
    SW_EXPECT_EQUAL( sw::MonsterHuntUseResult::Ok, _alchemy.applyOil( "necro_oil", _inventory ) );
    _alchemy.update( sw::GameSeconds{ 1.0f } );

    sw::Archive written;
    _alchemy.writeState( written );
    sw::MonsterHuntAlchemy restored{ _catalog, _recipeCatalog, _itemCatalog };
    sw::Archive            reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );

    SW_EXPECT_NEAR( _alchemy.getToxicity(), restored.getToxicity(), kMonsterHuntTolerance );
    SW_EXPECT_EQUAL( MonsterHuntAlchemyTestAccess::getCharges( _alchemy, "swallow" ), MonsterHuntAlchemyTestAccess::getCharges( restored, "swallow" ) );
    SW_EXPECT_EQUAL( _alchemy.getOilHits(), restored.getOilHits() );
    SW_EXPECT_EQUAL( MonsterHuntAlchemyTestAccess::getOilElement( _alchemy ), MonsterHuntAlchemyTestAccess::getOilElement( restored ) );
    SW_EXPECT_EQUAL( getActiveEffects( _alchemy ).size(), getActiveEffects( restored ).size() );
}

/**
 * @brief [MonsterHuntAlchemyTest] 결함: 음수 · NaN 인 묶인 독성과 음수 충전, 이름과 어긋난 오일 횟수를 그대로 받았다. 음수 독성은 상한 검사를 뚫는다 — 거절하고 상태를 두다
 */
SW_TEST_CASE_F( MonsterHuntAlchemyTest, ReadStateRefusesOutOfRangeValues )
{
    SW_REQUIRE_TRUE( readFixture( 1, 5.0f, "necro_oil", 2 ) ); // 형식은 맞다
    SW_EXPECT_NEAR( 5.0f, _alchemy.getToxicity(), kMonsterHuntTolerance );

    SW_EXPECT_FALSE( readFixture( -1, 7.0f, "necro_oil", 2 ) );
    SW_EXPECT_FALSE( readFixture( 1, -50.0f, "necro_oil", 2 ) );
    SW_EXPECT_FALSE( readFixture( 1, std::numeric_limits<float32>::quiet_NaN(), "necro_oil", 2 ) );
    SW_EXPECT_FALSE( readFixture( 1, 7.0f, sw::hashed_string{}, 2 ) );
    SW_EXPECT_FALSE( readFixture( 1, 7.0f, "necro_oil", 0 ) );
    SW_EXPECT_FALSE( readFixture( 1, 7.0f, "ghost_oil", 2 ) );

    SW_EXPECT_NEAR( 5.0f, _alchemy.getToxicity(), kMonsterHuntTolerance );
    SW_EXPECT_EQUAL( 2, _alchemy.getOilHits() );
}

/**
 * @brief [MonsterHuntBestiaryTest] 처치는 정한 수마다 한 단계씩 상한까지만 올리고 그때 약점을 알린다. 책은 그 위로 올리고, 지식은 내려가지 않는다
 */
SW_TEST_CASE( MonsterHuntCatalogTest, StatusRowReadsItsDurationTickAndSpeed )
{
    sw::MonsterHuntCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kMonsterHuntXML, "MonsterHuntTest" ) );
    const sw::MonsterHuntStatusDef* const pStatus = catalog.findStatus( "burning" );
    SW_REQUIRE_NOT_NULL( pStatus );
    SW_EXPECT_EQUAL( 3, pStatus->_tickDamage );
    SW_EXPECT_NEAR( 0.8f, pStatus->_speedScale, 0.0001f );
    SW_EXPECT_NEAR( 4.0f, pStatus->_duration.toSecondsFloat32(), 0.0001f );
    SW_EXPECT_NEAR( 2.0f, pStatus->_tickInterval.toSecondsFloat32(), 0.0001f );
    SW_EXPECT_TRUE( catalog.findStatus( "missing" ) == nullptr );
}

SW_TEST_CASE( MonsterHuntBestiaryTest, KnowledgeRisesByKillsBookAndNeverFalls )
{
    sw::MonsterHuntCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kMonsterHuntXML, "MonsterHuntTest" ) );
    const sw::ElementChart  chart{}; // 상성이 없는 판
    sw::MonsterHuntBestiary bestiary{ catalog, chart };

    SW_EXPECT_FALSE( bestiary.recordKill( "ghoul" ) );
    SW_EXPECT_EQUAL( 0, bestiary.getKnowledge( "ghoul" ) );
    SW_EXPECT_TRUE( bestiary.recordKill( "ghoul" ) );
    SW_EXPECT_EQUAL( 1, bestiary.getKnowledge( "ghoul" ) );

    sw::vector<sw::MonsterHuntBestiaryEvent> listEvent;
    bestiary.pollEvents( listEvent );
    SW_REQUIRE_EQUAL( size_t( 2 ), listEvent.size() );
    SW_EXPECT_EQUAL( sw::MonsterHuntBestiaryEvent::Type::KnowledgeRaised, listEvent[0]._type );
    SW_EXPECT_EQUAL( 1, listEvent[0]._value );
    SW_EXPECT_EQUAL( sw::MonsterHuntBestiaryEvent::Type::WeaknessRevealed, listEvent[1]._type );
    SW_EXPECT_EQUAL( sw::hashed_string( "necro_oil" ), listEvent[1]._weaknessID );

    for ( int32 kill = 0; kill < 8; ++kill )
    {
        (void)bestiary.recordKill( "ghoul" );
    }
    SW_EXPECT_EQUAL( 10, bestiary.getKillCount( "ghoul" ) );
    SW_EXPECT_EQUAL( 2, bestiary.getKnowledge( "ghoul" ) ); // 처치 상한

    SW_EXPECT_TRUE( bestiary.readBook( "ghoul" ) );
    SW_EXPECT_EQUAL( 3, bestiary.getKnowledge( "ghoul" ) );
    SW_EXPECT_FALSE( bestiary.readBook( "ghoul" ) );
    SW_EXPECT_FALSE( bestiary.investigate( "ghoul" ) ); // 조사 단계(1)는 더 낮다
    SW_EXPECT_EQUAL( 3, bestiary.getKnowledge( "ghoul" ) );

    sw::vector<const sw::MonsterHuntWeakness*> listWeakness;
    bestiary.collectKnownWeaknesses( "ghoul", listWeakness );
    SW_EXPECT_EQUAL( size_t( 3 ), listWeakness.size() );

    SW_EXPECT_FALSE( bestiary.recordKill( "nobody" ) );
    SW_EXPECT_FALSE( bestiary.readBook( "nobody" ) );
    SW_EXPECT_EQUAL( 0, bestiary.getKillCount( "nobody" ) );
}

/**
 * @brief [MonsterHuntBestiaryTest] 한 번에 여러 단계를 건너뛰면 사이의 약점을 모두 알리고, 조사는 조사 단계까지만 보여 준다
 */
SW_TEST_CASE( MonsterHuntBestiaryTest, JumpRevealsEveryWeaknessInBetween )
{
    sw::MonsterHuntCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kMonsterHuntXML, "MonsterHuntTest" ) );
    const sw::ElementChart  chart{}; // 상성이 없는 판
    sw::MonsterHuntBestiary bestiary{ catalog, chart };

    sw::vector<const sw::MonsterHuntWeakness*> listWeakness;
    bestiary.collectKnownWeaknesses( "ghoul", listWeakness );
    SW_EXPECT_TRUE( listWeakness.empty() );

    SW_EXPECT_TRUE( bestiary.investigate( "ghoul" ) );
    bestiary.collectKnownWeaknesses( "ghoul", listWeakness );
    SW_REQUIRE_EQUAL( size_t( 1 ), listWeakness.size() );
    SW_EXPECT_EQUAL( sw::hashed_string( "necro_oil" ), listWeakness[0]->_id );

    sw::vector<sw::MonsterHuntBestiaryEvent> listEvent;
    bestiary.pollEvents( listEvent );
    listEvent.clear();
    SW_EXPECT_TRUE( bestiary.readBook( "ghoul" ) );
    bestiary.pollEvents( listEvent );
    SW_REQUIRE_EQUAL( size_t( 3 ), listEvent.size() ); // 단계 하나 + 새 약점 둘(앞서 본 것은 다시 알리지 않는다)
    SW_EXPECT_EQUAL( sw::hashed_string( "igni" ), listEvent[1]._weaknessID );
    SW_EXPECT_EQUAL( sw::hashed_string( "grapeshot" ), listEvent[2]._weaknessID );
}

/**
 * @brief [MonsterHuntBestiaryTest] 배율은 지식과 상관없이 적용되며, 방어 속성을 적지 않으면 분류를 쓴다. 모르는 괴물 · 빈 속성 · 줄이 없는 표는 1 이다
 */
SW_TEST_CASE( MonsterHuntBestiaryTest, MultiplierIgnoresKnowledge )
{
    sw::MonsterHuntCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kMonsterHuntXML, "MonsterHuntTest" ) );
    sw::ElementChart chart;
    sw::ElementChartTestAccess::addElement( chart, "Silver" );
    sw::ElementChartTestAccess::addElement( chart, "Necrophage" );
    SW_REQUIRE_TRUE( sw::ElementChartTestAccess::setMultiplier( chart, "Silver", "Necrophage", 2.0f ) );
    sw::MonsterHuntBestiary bestiary{ catalog, chart };

    SW_EXPECT_EQUAL( 0, bestiary.getKnowledge( "ghoul" ) );
    SW_EXPECT_NEAR( 2.0f, bestiary.computeMultiplier( "ghoul", "Silver" ), kMonsterHuntTolerance );
    SW_EXPECT_NEAR( 1.0f, bestiary.computeMultiplier( "ghoul", sw::hashed_string{} ), kMonsterHuntTolerance );
    SW_EXPECT_NEAR( 1.0f, bestiary.computeMultiplier( "nobody", "Silver" ), kMonsterHuntTolerance );

    const sw::ElementChart  emptyChart{};
    sw::MonsterHuntBestiary noChart{ catalog, emptyChart };
    SW_EXPECT_NEAR( 1.0f, noChart.computeMultiplier( "ghoul", "Silver" ), kMonsterHuntTolerance );
}

/**
 * @brief [MonsterHuntBestiaryTest] 상태 왕복이 지식과 처치 수를 지키고, 모르는 괴물 · 음수 값은 거절하며 상태를 둔다
 */
SW_TEST_CASE( MonsterHuntBestiaryTest, StateRoundTripsAndRefusesBadEntries )
{
    sw::MonsterHuntCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kMonsterHuntXML, "MonsterHuntTest" ) );
    const sw::ElementChart  chart{}; // 상성이 없는 판
    sw::MonsterHuntBestiary bestiary{ catalog, chart };
    SW_EXPECT_TRUE( bestiary.investigate( "ghoul" ) );
    (void)bestiary.recordKill( "ghoul" );

    sw::Archive written;
    bestiary.writeState( written );
    sw::MonsterHuntBestiary restored{ catalog, chart };
    sw::Archive             reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( 1, restored.getKnowledge( "ghoul" ) );
    SW_EXPECT_EQUAL( 1, restored.getKillCount( "ghoul" ) );

    const auto readFixture = [&restored, &catalog, &chart]( const sw::hashed_string& monsterID, int32 knowledge, int32 kills )
    {
        sw::MonsterHuntBestiary::Entry entry;
        entry._monsterID = monsterID;
        entry._knowledge = knowledge;
        entry._killCount = kills;
        sw::MonsterHuntBestiary source{ catalog, chart };
        sw::test::ReflectedFieldRead::edit<sw::vector<sw::MonsterHuntBestiary::Entry>>( source, "_listEntry" ).push_back( entry );
        sw::Archive fixture;
        source.writeState( fixture );
        return sw::StateBytesTestUtil::readFrom( fixture, restored );
    };
    SW_EXPECT_FALSE( readFixture( "nobody", 1, 1 ) );
    SW_EXPECT_FALSE( readFixture( "ghoul", -1, 1 ) );
    SW_EXPECT_FALSE( readFixture( "ghoul", 1, -1 ) );
    SW_EXPECT_EQUAL( 1, restored.getKnowledge( "ghoul" ) );
    SW_EXPECT_TRUE( readFixture( "ghoul", 1, 2 ) ); // 같은 꾸밈의 맞는 값은 읽힌다 — 위 거절이 바이트 모양 탓이 아니다
    SW_EXPECT_EQUAL( 2, restored.getKillCount( "ghoul" ) );
}

/**
 * @brief [MonsterHuntCombatTest] 공짜 동작은 스태미나가 바닥이어도 되고, 값이 있는 동작은 모자라면 값을 깎지 않는다
 */
SW_TEST_CASE_F( MonsterHuntCombatTest, ActionsSpendStaminaOnlyWhenAffordable )
{
    SW_EXPECT_NEAR( 0.0f, MonsterHuntCombatTestAccess::getActionCost( *_combat, sw::MonsterHuntAction::FastAttack ), kMonsterHuntTolerance );
    for ( int32 roll = 0; roll < 9; ++roll )
    {
        SW_EXPECT_EQUAL( sw::MonsterHuntCombatResult::Ok, _combat->spendActionCost( sw::MonsterHuntAction::Roll ) );
    }
    SW_EXPECT_NEAR( 10.0f, _combat->getStamina().getValue(), kMonsterHuntTolerance );
    SW_EXPECT_EQUAL( sw::MonsterHuntCombatResult::Ok, _combat->spendActionCost( sw::MonsterHuntAction::Dodge ) );
    SW_EXPECT_EQUAL( sw::MonsterHuntCombatResult::NotEnoughStamina, _combat->spendActionCost( sw::MonsterHuntAction::StrongAttack ) );
    SW_EXPECT_NEAR( 5.0f, _combat->getStamina().getValue(), kMonsterHuntTolerance );
    SW_EXPECT_EQUAL( sw::MonsterHuntCombatResult::Ok, _combat->spendActionCost( sw::MonsterHuntAction::FastAttack ) );
}

/**
 * @brief [MonsterHuntCombatTest] 표식 위력은 능력치로 오르고 음수 능력치에도 0 아래로 가지 않는다. 대체 시전은 스킬이 있어야 하고 거절은 기력을 쓰지 않는다
 */
SW_TEST_CASE_F( MonsterHuntCombatTest, SignPowerAndAlternateCast )
{
    SW_EXPECT_EQUAL( sw::MonsterHuntCombatResult::UnknownSign, _combat->castSign( "nothing", false, nullptr, _stats, nullptr )._result );

    _stats.setValue( "signIntensity", 50.0f );
    const sw::MonsterHuntCombat::SignCast plain = _combat->castSign( "igni", false, nullptr, _stats, nullptr );
    SW_EXPECT_EQUAL( sw::MonsterHuntCombatResult::Ok, plain._result );
    SW_EXPECT_NEAR( 30.0f, plain._power, kMonsterHuntTolerance );
    SW_EXPECT_EQUAL( sw::hashed_string( "Fire" ), plain._element );
    SW_EXPECT_TRUE( plain._status.empty() ); // 테이블이 없으면 굴리지 않는다
    SW_EXPECT_NEAR( 70.0f, _combat->getStamina().getValue(), kMonsterHuntTolerance );

    sw::SkillTreeDef tree;
    sw::SkillDef     firestream;
    firestream._id = "firestream";
    tree._listSkill.push_back( firestream );
    sw::SkillTreeState skills;
    skills.initialize( &tree );
    skills.addPoints( 1 );

    SW_EXPECT_EQUAL( sw::MonsterHuntCombatResult::AlternateLocked, _combat->castSign( "igni", true, nullptr, _stats, nullptr )._result );
    SW_EXPECT_EQUAL( sw::MonsterHuntCombatResult::AlternateLocked, _combat->castSign( "igni", true, &skills, _stats, nullptr )._result ); // 랭크 0
    SW_EXPECT_EQUAL( sw::MonsterHuntCombatResult::AlternateLocked, _combat->castSign( "quen", true, &skills, _stats, nullptr )._result ); // 대체 시전이 없는 표식
    SW_EXPECT_NEAR( 70.0f, _combat->getStamina().getValue(), kMonsterHuntTolerance );

    SW_EXPECT_EQUAL( sw::SkillResult::Ok, skills.rankUp( "firestream", 1 ) );
    SW_EXPECT_EQUAL( sw::MonsterHuntCombatResult::NotEnoughStamina, _combat->castSign( "igni", true, &skills, _stats, nullptr )._result );
    _combat->getStamina().refill();
    const sw::MonsterHuntCombat::SignCast alternate = _combat->castSign( "igni", true, &skills, _stats, nullptr );
    SW_EXPECT_EQUAL( sw::MonsterHuntCombatResult::Ok, alternate._result );
    SW_EXPECT_NEAR( 45.0f, alternate._power, kMonsterHuntTolerance );
    SW_EXPECT_NEAR( 20.0f, _combat->getStamina().getValue(), kMonsterHuntTolerance );

    _stats.setValue( "signIntensity", -500.0f );
    SW_EXPECT_NEAR( 0.0f, _combat->castSign( "quen", false, nullptr, _stats, nullptr )._power, kMonsterHuntTolerance );
}

/**
 * @brief [MonsterHuntCombatTest] 0.1 씩 열 번이면 포인트 하나다(부동소수 오차로 놓치지 않는다). 상한에 멈추고, 쓰면 소수 부분이 남고, 피격은 0 아래로 가지 않는다
 */
SW_TEST_CASE_F( MonsterHuntCombatTest, AdrenalinePointsAccumulateAndClamp )
{
    for ( int32 hit = 0; hit < 10; ++hit )
    {
        _combat->recordHitLanded();
    }
    SW_EXPECT_EQUAL( 1, _combat->getAdrenalinePoints() );
    SW_EXPECT_NEAR( 1.1f, _combat->computeDamageScale(), kMonsterHuntTolerance );

    for ( int32 hit = 0; hit < 5; ++hit )
    {
        _combat->recordHitLanded();
    }
    SW_EXPECT_EQUAL( 1, _combat->consumeAdrenalinePoints() );
    SW_EXPECT_NEAR( 0.5f, readAdrenaline( *_combat ), kMonsterHuntTolerance );
    SW_EXPECT_EQUAL( 0, _combat->consumeAdrenalinePoints() );

    _combat->recordHitTaken();
    SW_EXPECT_NEAR( 0.0f, readAdrenaline( *_combat ), kMonsterHuntTolerance );

    for ( int32 hit = 0; hit < 50; ++hit )
    {
        _combat->recordHitLanded();
    }
    SW_EXPECT_NEAR( 3.0f, readAdrenaline( *_combat ), kMonsterHuntTolerance );
    SW_EXPECT_EQUAL( 3, _combat->getAdrenalinePoints() );
}

/**
 * @brief [MonsterHuntCombatTest] 시드가 같으면 같은 상태이상이 걸리고, 상태를 쓰고 읽은 쪽도 같은 수열을 잇는다
 */
SW_TEST_CASE_F( MonsterHuntCombatTest, StatusRollsAreDeterministicAcrossState )
{
    sw::optional<sw::MonsterHuntCombat> twin = sw::MonsterHuntCombat::make( _catalog, 7 );
    SW_REQUIRE_TRUE( twin.has_value() );
    const auto rollStatus = [this]( sw::MonsterHuntCombat& combat )
    {
        combat.getStamina().refill();
        return combat.castSign( "igni", false, nullptr, _stats, &_chart )._status;
    };
    for ( int32 cast = 0; cast < 5; ++cast )
    {
        SW_EXPECT_EQUAL( rollStatus( *_combat ), rollStatus( *twin ) );
    }

    sw::Archive written;
    _combat->writeState( written );
    sw::optional<sw::MonsterHuntCombat> restored = sw::MonsterHuntCombat::make( _catalog, 99 );
    SW_REQUIRE_TRUE( restored.has_value() );
    sw::Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored->readState( reading ) );
    for ( int32 cast = 0; cast < 16; ++cast )
    {
        SW_EXPECT_EQUAL( rollStatus( *_combat ), rollStatus( *restored ) );
    }
}

/**
 * @brief [MonsterHuntCombatTest] 결함: NaN 아드레날린은 `< 0` 검사를 지나 포인트 변환을 깨뜨렸고, 상한 위 값도 그대로 받아 피해 배율이 끝없이 올랐다 — 거절하고 상태를 둔다
 */
SW_TEST_CASE_F( MonsterHuntCombatTest, ReadStateRefusesOutOfRangeAdrenaline )
{
    SW_REQUIRE_TRUE( readFixture( 2.0f ) ); // 형식은 맞다
    SW_EXPECT_EQUAL( 2, _combat->getAdrenalinePoints() );

    SW_EXPECT_FALSE( readFixture( std::numeric_limits<float32>::quiet_NaN() ) );
    SW_EXPECT_FALSE( readFixture( -1.0f ) );
    SW_EXPECT_FALSE( readFixture( 3.5f ) );
    SW_EXPECT_FALSE( readFixture( std::numeric_limits<float32>::infinity() ) );
    SW_EXPECT_EQUAL( 2, _combat->getAdrenalinePoints() );
}

/**
 * @brief [MonsterHuntContractTest] 조사 한 판: 순서 · 거리(경계 포함) · 다른 단계 단서를 가리고, 단계 끝과 조사 끝을 차례로 알린다
 */
SW_TEST_CASE_F( MonsterHuntContractTest, InvestigationWalksOrderDistanceAndSteps )
{
    sw::optional<sw::MonsterHuntInvestigation> made = sw::MonsterHuntInvestigation::make( _catalog, "griffin", _questLog );
    SW_REQUIRE_TRUE( made.has_value() );
    sw::MonsterHuntInvestigation& investigation = *made;
    SW_EXPECT_EQUAL( sw::hashed_string( "tracks" ), investigation.getStepID() );

    const sw::float3 atOrigin{ 0.0f, 0.0f, 0.0f };
    const sw::float3 atFeather{ 10.0f, 0.0f, 0.0f };
    const sw::float3 atEggs{ 20.0f, 0.0f, 0.0f };

    SW_EXPECT_EQUAL( sw::MonsterHuntClueResult::UnknownClue, investigation.investigate( "eggs", atEggs ) ); // 다음 단계의 단서
    SW_EXPECT_EQUAL( sw::MonsterHuntClueResult::UnknownClue, investigation.investigate( "nothing", atOrigin ) );
    SW_EXPECT_EQUAL( sw::MonsterHuntClueResult::OutOfOrder, investigation.investigate( "feather", atFeather ) );
    SW_EXPECT_EQUAL( sw::MonsterHuntClueResult::TooFar, investigation.investigate( "blood", sw::float3{ 2.5f, 0.0f, 0.0f } ) );
    SW_EXPECT_EQUAL( sw::MonsterHuntClueResult::Found, investigation.investigate( "blood", sw::float3{ 2.0f, 0.0f, 0.0f } ) ); // 반지름과 같은 거리
    SW_EXPECT_EQUAL( sw::MonsterHuntClueResult::AlreadyFound, investigation.investigate( "blood", atOrigin ) );
    SW_EXPECT_TRUE( investigation.isClueFound( "blood" ) );
    SW_EXPECT_FALSE( investigation.isClueFound( "feather" ) );
    SW_EXPECT_EQUAL( size_t( 1 ), pollAll( investigation ).size() );

    SW_EXPECT_EQUAL( sw::MonsterHuntClueResult::Found, investigation.investigate( "feather", atFeather ) );
    {
        const sw::vector<sw::MonsterHuntInvestigationEvent> listEvent = pollAll( investigation );
        SW_REQUIRE_EQUAL( size_t( 2 ), listEvent.size() );
        SW_EXPECT_EQUAL( sw::MonsterHuntInvestigationEvent::Type::ClueFound, listEvent[0]._type );
        SW_EXPECT_EQUAL( sw::MonsterHuntInvestigationEvent::Type::StepCompleted, listEvent[1]._type );
        SW_EXPECT_EQUAL( sw::hashed_string( "tracks" ), listEvent[1]._stepID );
    }
    SW_EXPECT_EQUAL( 1, getStepIndex( investigation ) );
    SW_EXPECT_TRUE( investigation.isClueFound( "blood" ) ); // 지난 단계의 단서는 찾은 것이다
    SW_EXPECT_FALSE( investigation.isSolved() );

    SW_EXPECT_EQUAL( sw::MonsterHuntClueResult::Found, investigation.investigate( "eggs", atEggs ) );
    {
        const sw::vector<sw::MonsterHuntInvestigationEvent> listEvent = pollAll( investigation );
        SW_REQUIRE_EQUAL( size_t( 3 ), listEvent.size() );
        SW_EXPECT_EQUAL( sw::MonsterHuntInvestigationEvent::Type::Solved, listEvent[2]._type );
    }
    SW_EXPECT_TRUE( investigation.isSolved() );
    SW_EXPECT_TRUE( investigation.getStepID().empty() );
    SW_EXPECT_EQUAL( sw::MonsterHuntClueResult::Solved, investigation.investigate( "eggs", atEggs ) );
}

/**
 * @brief [MonsterHuntContractTest] 결함: 첫 단계에 단서가 없으면 찾을 것이 없어 조사가 영영 끝나지 않았다(가운데의 빈 단계만 넘겼다) — 시작할 때 넘긴다. 단계가 없는 계약은 바로 끝난다
 */
SW_TEST_CASE_F( MonsterHuntContractTest, EmptyLeadingStepsAreSkipped )
{
    sw::optional<sw::MonsterHuntInvestigation> made = sw::MonsterHuntInvestigation::make( _catalog, "interview", _questLog );
    SW_REQUIRE_TRUE( made.has_value() );
    sw::MonsterHuntInvestigation& investigation = *made;
    SW_EXPECT_EQUAL( sw::hashed_string( "search" ), investigation.getStepID() );
    {
        const sw::vector<sw::MonsterHuntInvestigationEvent> listEvent = pollAll( investigation );
        SW_REQUIRE_EQUAL( size_t( 1 ), listEvent.size() );
        SW_EXPECT_EQUAL( sw::hashed_string( "talk" ), listEvent[0]._stepID );
    }

    SW_EXPECT_EQUAL( sw::MonsterHuntClueResult::Found, investigation.investigate( "note", sw::float3{ 0.0f, 0.0f, 0.0f } ) );
    SW_EXPECT_TRUE( investigation.isSolved() ); // 뒤의 빈 단계도 넘긴다
    {
        const sw::vector<sw::MonsterHuntInvestigationEvent> listEvent = pollAll( investigation );
        SW_REQUIRE_EQUAL( size_t( 4 ), listEvent.size() ); // 단서, search, report, 끝
        SW_EXPECT_EQUAL( sw::hashed_string( "report" ), listEvent[2]._stepID );
        SW_EXPECT_EQUAL( sw::MonsterHuntInvestigationEvent::Type::Solved, listEvent[3]._type );
    }

    sw::optional<sw::MonsterHuntInvestigation> madeNoSteps = sw::MonsterHuntInvestigation::make( _catalog, "no_steps", _questLog );
    SW_REQUIRE_TRUE( madeNoSteps.has_value() );
    SW_EXPECT_TRUE( madeNoSteps->isSolved() );
    {
        const sw::vector<sw::MonsterHuntInvestigationEvent> listEvent = pollAll( *madeNoSteps );
        SW_REQUIRE_EQUAL( size_t( 1 ), listEvent.size() );
        SW_EXPECT_EQUAL( sw::MonsterHuntInvestigationEvent::Type::Solved, listEvent[0]._type );
    }

    SW_EXPECT_FALSE( sw::MonsterHuntInvestigation::make( _catalog, "nothing", _questLog ).has_value() ); // 없는 계약은 열리지 않는다
}

/**
 * @brief [MonsterHuntContractTest] 위쳐 감각은 열린 순서 · 못 찾은 단서만 고른다. 결함: 음수 반지름이 제곱되어 그 거리까지 보였다
 */
SW_TEST_CASE_F( MonsterHuntContractTest, SenseOnlyOpenCluesWithinRadius )
{
    sw::optional<sw::MonsterHuntInvestigation> made = sw::MonsterHuntInvestigation::make( _catalog, "griffin", _questLog );
    SW_REQUIRE_TRUE( made.has_value() );
    sw::MonsterHuntInvestigation& investigation = *made;

    sw::vector<const sw::MonsterHuntClueDef*> listClue;
    investigation.senseClues( sw::float3{}, 100.0f, listClue );
    SW_REQUIRE_EQUAL( size_t( 1 ), listClue.size() );
    SW_EXPECT_EQUAL( sw::hashed_string( "blood" ), listClue[0]->_id );

    investigation.senseClues( sw::float3{}, 0.0f, listClue ); // 그 자리에서는 반지름 0 으로도 보인다
    SW_EXPECT_EQUAL( size_t( 1 ), listClue.size() );
    investigation.senseClues( sw::float3{}, -100.0f, listClue );
    SW_EXPECT_TRUE( listClue.empty() );

    SW_EXPECT_EQUAL( sw::MonsterHuntClueResult::Found, investigation.investigate( "blood", sw::float3{} ) );
    investigation.senseClues( sw::float3{}, 100.0f, listClue );
    SW_REQUIRE_EQUAL( size_t( 1 ), listClue.size() );
    SW_EXPECT_EQUAL( sw::hashed_string( "feather" ), listClue[0]->_id );
    investigation.senseClues( sw::float3{}, 5.0f, listClue );
    SW_EXPECT_TRUE( listClue.empty() );
}

/**
 * @brief [MonsterHuntContractTest] 단서와 단계 끝을 일지에 알려 계약 퀘스트가 진행된다
 */
SW_TEST_CASE_F( MonsterHuntContractTest, InvestigationDrivesQuestLog )
{
    sw::QuestCatalog      questCatalog;
    constexpr const utf8* kQuestXML = R"(<QuestCatalog><Quest id="griffin_quest">
  <Stage id="find" next="track"><Objective type="Clue" target="blood"/></Stage>
  <Stage id="track" next="done"><Objective type="Investigate" target="tracks"/></Stage>
  <Stage id="done" complete="true"/>
</Quest></QuestCatalog>)";
    SW_REQUIRE_TRUE( questCatalog.loadFromDetachedText( kQuestXML, "MonsterHuntTest" ) );
    sw::QuestLog questLog{ questCatalog };
    SW_REQUIRE_EQUAL( sw::QuestStartResult::Ok, questLog.start( "griffin_quest", 1 ) );

    sw::optional<sw::MonsterHuntInvestigation> made = sw::MonsterHuntInvestigation::make( _catalog, "griffin", questLog );
    SW_REQUIRE_TRUE( made.has_value() );
    sw::MonsterHuntInvestigation& investigation = *made;
    SW_EXPECT_EQUAL( sw::MonsterHuntClueResult::Found, investigation.investigate( "blood", sw::float3{} ) );
    SW_EXPECT_EQUAL( sw::QuestStatus::Active, questLog.getStatus( "griffin_quest" ) );
    SW_EXPECT_EQUAL( sw::MonsterHuntClueResult::Found, investigation.investigate( "feather", sw::float3{ 10.0f, 0.0f, 0.0f } ) );
    SW_EXPECT_EQUAL( sw::QuestStatus::Completed, questLog.getStatus( "griffin_quest" ) );
}

/**
 * @brief [MonsterHuntContractTest] 결함: 찾은 단서를 지금 단계와 맞춰 보지 않아, 단계의 단서를 다 찾은 채 멈춘 상태를 받으면 넘어갈 길이 없어 조사가 영영 끝나지 않았다
 */
SW_TEST_CASE_F( MonsterHuntContractTest, InvestigationReadStateChecksFoundClues )
{
    sw::optional<sw::MonsterHuntInvestigation> made = sw::MonsterHuntInvestigation::make( _catalog, "griffin", _questLog );
    SW_REQUIRE_TRUE( made.has_value() );
    sw::MonsterHuntInvestigation& investigation = *made;
    SW_REQUIRE_TRUE( readFixtureInvestigation( investigation, "griffin", 0, { "blood" } ) ); // 형식은 맞다
    SW_EXPECT_TRUE( investigation.isClueFound( "blood" ) );

    SW_EXPECT_FALSE( readFixtureInvestigation( investigation, "griffin", 0, { "blood", "feather" } ) ); // 단계를 다 찾았다
    SW_EXPECT_FALSE( readFixtureInvestigation( investigation, "griffin", 0, { "eggs" } ) );             // 다른 단계의 단서
    SW_EXPECT_FALSE( readFixtureInvestigation( investigation, "griffin", 2, { "eggs" } ) );             // 끝난 조사에 남은 단서
    SW_EXPECT_FALSE( readFixtureInvestigation( investigation, "griffin", 3, {} ) );                     // 단계 밖
    SW_EXPECT_FALSE( readFixtureInvestigation( investigation, "griffin", -1, {} ) );
    SW_EXPECT_FALSE( readFixtureInvestigation( investigation, "nothing", 0, {} ) );
    SW_EXPECT_EQUAL( 0, getStepIndex( investigation ) );
    SW_EXPECT_TRUE( investigation.isClueFound( "blood" ) ); // 거절은 상태를 바꾸지 않는다

    SW_REQUIRE_TRUE( readFixtureInvestigation( investigation, "griffin", 2, {} ) );
    SW_EXPECT_TRUE( investigation.isSolved() );
}

/**
 * @brief [MonsterHuntContractTest] 한도 이하의 요구는 받아들이고, 넘으면 분노가 오르며 제안이 반만큼 다가온다. 끝나면 더 받지 않는다
 */
SW_TEST_CASE_F( MonsterHuntContractTest, HaggleCountersUpToLimit )
{
    sw::optional<sw::MonsterHuntHaggle> made = sw::MonsterHuntHaggle::make( _catalog, "griffin" );
    SW_REQUIRE_TRUE( made.has_value() );
    sw::MonsterHuntHaggle& haggle = *made;
    SW_EXPECT_EQUAL( 100, haggle.getOffer() );

    SW_EXPECT_EQUAL( sw::MonsterHuntHaggleResult::Countered, haggle.propose( 151 ) ); // 한도(150)를 1 넘는다
    SW_EXPECT_EQUAL( 125, haggle.getOffer() );
    SW_EXPECT_NEAR( 0.11f, readAnger( haggle ), kMonsterHuntTolerance );
    SW_EXPECT_EQUAL( 0, haggle.getFinalReward() );
    SW_EXPECT_FALSE( haggle.isClosed() );

    SW_EXPECT_EQUAL( sw::MonsterHuntHaggleResult::Accepted, haggle.propose( 150 ) ); // 한도와 같은 요구
    SW_EXPECT_EQUAL( 150, haggle.getFinalReward() );
    SW_EXPECT_TRUE( haggle.isClosed() );
    SW_EXPECT_EQUAL( sw::MonsterHuntHaggleResult::Closed, haggle.propose( 120 ) );
    SW_EXPECT_EQUAL( 150, haggle.acceptOffer() );
}

/**
 * @brief [MonsterHuntContractTest] 분노가 최대에 닿으면(같아도) 결렬되어 처음 보상만 준다. 지금 제안을 받으면 그 제안으로 끝난다
 */
SW_TEST_CASE_F( MonsterHuntContractTest, HaggleBreaksOffAtMaxAnger )
{
    sw::optional<sw::MonsterHuntHaggle> madeRounds = sw::MonsterHuntHaggle::make( _catalog, "rounds" );
    SW_REQUIRE_TRUE( madeRounds.has_value() );
    sw::MonsterHuntHaggle& rounds = *madeRounds;
    for ( int32 round = 0; round < 3; ++round )
    {
        SW_EXPECT_EQUAL( sw::MonsterHuntHaggleResult::Countered, rounds.propose( 200 ) );
    }
    SW_EXPECT_EQUAL( sw::MonsterHuntHaggleResult::BrokenOff, rounds.propose( 200 ) ); // 0.25 × 4 = 1
    SW_EXPECT_EQUAL( 100, rounds.getFinalReward() );

    sw::optional<sw::MonsterHuntHaggle> madeGreedy = sw::MonsterHuntHaggle::make( _catalog, "griffin" );
    SW_REQUIRE_TRUE( madeGreedy.has_value() );
    SW_EXPECT_EQUAL( sw::MonsterHuntHaggleResult::BrokenOff, madeGreedy->propose( 100000 ) );
    SW_EXPECT_EQUAL( 100, madeGreedy->getFinalReward() );

    sw::optional<sw::MonsterHuntHaggle> madeSettled = sw::MonsterHuntHaggle::make( _catalog, "griffin" );
    SW_REQUIRE_TRUE( madeSettled.has_value() );
    SW_EXPECT_EQUAL( sw::MonsterHuntHaggleResult::Countered, madeSettled->propose( 160 ) );
    const int32 offer = madeSettled->getOffer();
    SW_EXPECT_EQUAL( offer, madeSettled->acceptOffer() );
    SW_EXPECT_EQUAL( offer, madeSettled->getFinalReward() );
}

/**
 * @brief [MonsterHuntContractTest] 결함: `( 제안 + 요구 ) / 2` 가 큰 요구에서 넘쳐 제안이 오르지 않았다. 제안은 한도까지 오른다. 음수 요구 · 0 보상에도 보상은 음수가 되지 않는다
 */
SW_TEST_CASE_F( MonsterHuntContractTest, HaggleSurvivesExtremeAsks )
{
    sw::optional<sw::MonsterHuntHaggle> calm = sw::MonsterHuntHaggle::make( _catalog, "calm" );
    SW_REQUIRE_TRUE( calm.has_value() );
    SW_EXPECT_EQUAL( sw::MonsterHuntHaggleResult::Countered, calm->propose( std::numeric_limits<int32>::max() ) );
    SW_EXPECT_EQUAL( 150, calm->getOffer() );
    SW_EXPECT_EQUAL( sw::MonsterHuntHaggleResult::Countered, calm->propose( std::numeric_limits<int32>::max() ) );
    SW_EXPECT_EQUAL( 150, calm->getOffer() );

    sw::optional<sw::MonsterHuntHaggle> negative = sw::MonsterHuntHaggle::make( _catalog, "griffin" );
    SW_REQUIRE_TRUE( negative.has_value() );
    SW_EXPECT_EQUAL( sw::MonsterHuntHaggleResult::Accepted, negative->propose( -50 ) );
    SW_EXPECT_EQUAL( 0, negative->getFinalReward() );

    sw::optional<sw::MonsterHuntHaggle> unpaid = sw::MonsterHuntHaggle::make( _catalog, "free" );
    SW_REQUIRE_TRUE( unpaid.has_value() );
    SW_EXPECT_EQUAL( sw::MonsterHuntHaggleResult::BrokenOff, unpaid->propose( 1 ) ); // 처음 보상이 0 이어도 0 으로 나누지 않는다
    SW_EXPECT_EQUAL( 0, unpaid->getFinalReward() );
}

/**
 * @brief [MonsterHuntContractTest] 결함: 기본 생성한 흥정이 빈 계약을 읽었다 — 계약 없는 흥정은 형식으로 없다(없는 계약은 열리지 않는다)
 */
SW_TEST_CASE_F( MonsterHuntContractTest, HaggleWithoutContractDoesNotOpen )
{
    SW_EXPECT_FALSE( sw::MonsterHuntHaggle::make( _catalog, "nothing" ).has_value() );
}

/**
 * @brief [MonsterHuntContractTest] 결함: 음수 제안 · 보상을 그대로 받았다 — 거절하고 상태를 둔다. 왕복은 값을 지킨다
 */
SW_TEST_CASE_F( MonsterHuntContractTest, HaggleReadStateChecksRange )
{
    sw::optional<sw::MonsterHuntHaggle> made = sw::MonsterHuntHaggle::make( _catalog, "griffin" );
    SW_REQUIRE_TRUE( made.has_value() );
    sw::MonsterHuntHaggle& haggle = *made;
    SW_EXPECT_EQUAL( sw::MonsterHuntHaggleResult::Countered, haggle.propose( 151 ) );

    sw::Archive written;
    haggle.writeState( written );
    sw::optional<sw::MonsterHuntHaggle> madeRestored = sw::MonsterHuntHaggle::make( _catalog, "rounds" );
    SW_REQUIRE_TRUE( madeRestored.has_value() );
    sw::MonsterHuntHaggle& restored = *madeRestored;
    sw::Archive            reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( 125, restored.getOffer() );
    SW_EXPECT_NEAR( readAnger( haggle ), readAnger( restored ), kMonsterHuntTolerance );

    SW_EXPECT_FALSE( readFixtureHaggle( restored, "griffin", 0.0f, -1, 0, 0 ) );
    SW_EXPECT_FALSE( readFixtureHaggle( restored, "griffin", 0.0f, 100, -1, 1 ) );
    SW_EXPECT_FALSE( readFixtureHaggle( restored, "griffin", -1.0f, 100, 0, 0 ) );
    SW_EXPECT_FALSE( readFixtureHaggle( restored, "griffin", std::numeric_limits<float32>::quiet_NaN(), 100, 0, 0 ) );
    SW_EXPECT_FALSE( readFixtureHaggle( restored, "griffin", 0.0f, 100, 0, 2 ) );
    SW_EXPECT_FALSE( readFixtureHaggle( restored, "nothing", 0.0f, 100, 0, 0 ) );
    SW_EXPECT_EQUAL( 125, restored.getOffer() );
    SW_EXPECT_TRUE( readFixtureHaggle( restored, "griffin", 0.0f, 110, 0, 0 ) ); // 같은 꾸밈의 맞는 값은 읽힌다 — 위 거절이 바이트 모양 탓이 아니다
    SW_EXPECT_EQUAL( 110, restored.getOffer() );
}

/**
 * @brief [MonsterHuntMutagensTest] 슬롯 번호 · 잠긴 그룹 · 겹치는 스킬 · 모르는 변이원을 가린다. 같은 칸에 다시 끼우거나 빈 이름을 여럿 두는 것은 된다
 */
SW_TEST_CASE_F( MonsterHuntMutagensTest, EquipChecksSlotLockDuplicateAndMutagen )
{
    SW_EXPECT_EQUAL( sw::MonsterHuntSlotResult::InvalidSlot, _mutagens->equipSkill( -1, 0, "red_a" ) );
    SW_EXPECT_EQUAL( sw::MonsterHuntSlotResult::InvalidSlot, _mutagens->equipSkill( 2, 0, "red_a" ) );
    SW_EXPECT_EQUAL( sw::MonsterHuntSlotResult::InvalidSlot, _mutagens->equipSkill( 0, 2, "red_a" ) );
    SW_EXPECT_EQUAL( sw::MonsterHuntSlotResult::InvalidSlot, _mutagens->equipSkill( 0, -1, "red_a" ) );
    SW_EXPECT_EQUAL( sw::MonsterHuntSlotResult::Locked, _mutagens->equipSkill( 1, 0, "red_a" ) );
    SW_EXPECT_EQUAL( sw::MonsterHuntSlotResult::Locked, _mutagens->equipMutagen( 1, "red_m" ) );
    SW_EXPECT_EQUAL( sw::MonsterHuntSlotResult::InvalidSlot, _mutagens->equipMutagen( 2, "red_m" ) );
    SW_EXPECT_EQUAL( sw::MonsterHuntSlotResult::UnknownMutagen, _mutagens->equipMutagen( 0, "nothing" ) );

    SW_EXPECT_EQUAL( sw::MonsterHuntSlotResult::Ok, _mutagens->equipSkill( 0, 0, "red_a" ) );
    SW_EXPECT_EQUAL( sw::MonsterHuntSlotResult::AlreadyEquipped, _mutagens->equipSkill( 0, 1, "red_a" ) );
    SW_EXPECT_EQUAL( sw::MonsterHuntSlotResult::Ok, _mutagens->equipSkill( 0, 0, "red_a" ) );

    _mutagens->setCharacterLevel( 5 );
    SW_EXPECT_EQUAL( sw::MonsterHuntSlotResult::AlreadyEquipped, _mutagens->equipSkill( 1, 0, "red_a" ) ); // 다른 그룹에 있어도 겹친다

    SW_EXPECT_EQUAL( sw::MonsterHuntSlotResult::Ok, _mutagens->equipSkill( 0, 0, sw::hashed_string{} ) );
    SW_EXPECT_EQUAL( sw::MonsterHuntSlotResult::Ok, _mutagens->equipSkill( 0, 1, sw::hashed_string{} ) );
    _mutagens->clearSlot( 9, 9 ); // 범위 밖은 아무 일도 없다
    SW_EXPECT_TRUE( _mutagens->getSkill( 9, 9 ).empty() );
    SW_EXPECT_TRUE( _mutagens->getMutagen( -1 ).empty() );
}

/**
 * @brief [MonsterHuntMutagensTest] 능력치는 기본 값 + 맞는 색 수 × 맞춤 값이다. 레벨이 내려 닫힌 그룹은 끼운 채 남지만 능력치 · 능동 목록에 들지 않는다
 */
SW_TEST_CASE_F( MonsterHuntMutagensTest, StatsCountMatchingColorsInOpenGroups )
{
    SW_EXPECT_EQUAL( sw::MonsterHuntSlotResult::Ok, _mutagens->equipMutagen( 0, "red_m" ) );
    SW_EXPECT_EQUAL( 0, _mutagens->countMatches( 0 ) );
    SW_EXPECT_EQUAL( sw::MonsterHuntSlotResult::Ok, _mutagens->equipSkill( 0, 0, "red_a" ) );
    SW_EXPECT_EQUAL( sw::MonsterHuntSlotResult::Ok, _mutagens->equipSkill( 0, 1, "blue_a" ) );
    SW_EXPECT_EQUAL( 1, _mutagens->countMatches( 0 ) );
    SW_EXPECT_EQUAL( sw::MonsterHuntSlotResult::Ok, _mutagens->equipSkill( 0, 1, "red_b" ) );
    SW_EXPECT_EQUAL( 2, _mutagens->countMatches( 0 ) );
    SW_EXPECT_EQUAL( 0, _mutagens->countMatches( -1 ) );
    SW_EXPECT_EQUAL( 0, _mutagens->countMatches( 2 ) );

    sw::StatBlock stats;
    _mutagens->addStats( stats );
    SW_EXPECT_NEAR( 9.0f, stats.getValue( "attackPower" ), kMonsterHuntTolerance );

    _mutagens->clearSlot( 0, 1 );
    stats.clear();
    _mutagens->addStats( stats );
    SW_EXPECT_NEAR( 7.0f, stats.getValue( "attackPower" ), kMonsterHuntTolerance );

    _mutagens->setCharacterLevel( 0 );
    stats.clear();
    _mutagens->addStats( stats );
    SW_EXPECT_NEAR( 0.0f, stats.getValue( "attackPower" ), kMonsterHuntTolerance );
    sw::vector<sw::hashed_string> listSkill;
    _mutagens->collectEquippedSkills( listSkill );
    SW_EXPECT_TRUE( listSkill.empty() );
    SW_EXPECT_EQUAL( sw::hashed_string( "red_a" ), _mutagens->getSkill( 0, 0 ) );
}

/**
 * @brief [MonsterHuntMutagensTest] 결함: 상태 바이트는 같은 스킬이 두 슬롯에 있어도 받아 색 맞춤을 두 번 셌다 — `equipSkill` 과 같은 약속으로 거절한다. 빈 슬롯은 겹침이 아니다
 */
SW_TEST_CASE_F( MonsterHuntMutagensTest, ReadStateRefusesDuplicateSkills )
{
    const sw::hashed_string kNone{};
    SW_REQUIRE_TRUE( readFixture( 5, "red_a", kNone, "blue_a", "red_m" ) ); // 형식은 맞다
    SW_EXPECT_EQUAL( 1, _mutagens->countMatches( 0 ) );
    SW_EXPECT_TRUE( sw::MonsterHuntMutagensTestAccess::isGroupOpen( *_mutagens, 1 ) );

    SW_EXPECT_FALSE( readFixture( 5, "red_a", "red_a", kNone, "red_m" ) );
    SW_EXPECT_FALSE( readFixture( 5, "red_a", kNone, "red_a", "red_m" ) );
    SW_EXPECT_FALSE( readFixture( 5, "red_a", kNone, kNone, "nothing" ) );
    SW_EXPECT_EQUAL( sw::hashed_string( "blue_a" ), _mutagens->getSkill( 1, 0 ) );

    SW_EXPECT_TRUE( readFixture( 5, kNone, kNone, kNone, kNone ) );
}

/**
 * @brief [SkillTreeStateTest] 랭크 올리기의 조건: 모르는 스킬 · 레벨 · 선행 랭크 · 층 · 배타 그룹 · 최대 랭크 · 점수. 거절은 점수를 쓰지 않는다
 */
SW_TEST_CASE_F( SkillTreeStateTest, RankUpChecksEveryCondition )
{
    _state.initialize( _catalog.find( "combat" ) );
    SW_REQUIRE_TRUE( _state.getTree() != nullptr );

    SW_EXPECT_EQUAL( sw::SkillResult::UnknownSkill, _state.rankUp( "nothing", 99 ) );
    SW_EXPECT_EQUAL( sw::SkillResult::NotEnoughPoints, _state.rankUp( "base", 1 ) );
    _state.addPoints( 10 );

    SW_EXPECT_EQUAL( sw::SkillResult::LevelTooLow, _state.rankUp( "power", 2 ) );
    SW_EXPECT_EQUAL( sw::SkillResult::RequirementMissing, _state.rankUp( "power", 3 ) );
    SW_EXPECT_EQUAL( sw::SkillResult::TierLocked, _state.rankUp( "stance_a", 1 ) );
    SW_EXPECT_EQUAL( 10, _state.getPoints() );

    SW_EXPECT_EQUAL( sw::SkillResult::Ok, _state.rankUp( "base", 1 ) );
    SW_EXPECT_EQUAL( sw::SkillResult::RequirementMissing, _state.rankUp( "power", 3 ) ); // 랭크 2 를 요구한다
    SW_EXPECT_EQUAL( sw::SkillResult::Ok, _state.rankUp( "base", 1 ) );
    SW_EXPECT_EQUAL( sw::SkillResult::MaxRank, _state.rankUp( "base", 1 ) );
    SW_EXPECT_EQUAL( sw::SkillResult::Ok, _state.rankUp( "power", 3 ) );
    SW_EXPECT_EQUAL( sw::SkillResult::Ok, _state.rankUp( "stance_a", 1 ) );
    SW_EXPECT_EQUAL( sw::SkillResult::GroupTaken, _state.rankUp( "stance_b", 1 ) );

    SW_EXPECT_EQUAL( 5, _state.getSpentPoints() );
    SW_EXPECT_EQUAL( 5, _state.getPoints() );

    sw::StatBlock stats;
    stats.setValue( "stale", 1.0f ); // 비우고 다시 센다
    _state.computeStats( stats );
    SW_EXPECT_NEAR( 10.0f, stats.getValue( "attack" ), kMonsterHuntTolerance );
    SW_EXPECT_FALSE( stats.hasValue( "stale" ) );

    sw::vector<sw::SkillRank> listAbility;
    _state.collectAbilities( listAbility );
    SW_REQUIRE_EQUAL( size_t( 1 ), listAbility.size() );
    SW_EXPECT_EQUAL( sw::hashed_string( "PowerStrike" ), listAbility[0]._id );

    SW_EXPECT_EQUAL( 5, _state.refundAll() );
    SW_EXPECT_EQUAL( 10, _state.getPoints() );
    SW_EXPECT_EQUAL( 0, _state.getSpentPoints() );
    SW_EXPECT_EQUAL( sw::SkillResult::Ok, _state.rankUp( "base", 1 ) );
}

/**
 * @brief [SkillTreeStateTest] 내리기는 선행 랭크 · 층을 깨면 거절하고, 깨지 않으면 점수를 돌려준다. 안 배운 스킬은 내릴 수 없다
 */
SW_TEST_CASE_F( SkillTreeStateTest, RankDownGuardsRequirementsAndTiers )
{
    _state.initialize( _catalog.find( "combat" ) );
    _state.addPoints( 10 );
    SW_EXPECT_EQUAL( sw::SkillResult::UnknownSkill, _state.rankDown( "base" ) );
    SW_EXPECT_EQUAL( sw::SkillResult::UnknownSkill, _state.rankDown( "nothing" ) );

    SW_EXPECT_EQUAL( sw::SkillResult::Ok, _state.rankUp( "base", 3 ) );
    SW_EXPECT_EQUAL( sw::SkillResult::Ok, _state.rankUp( "base", 3 ) );
    SW_EXPECT_EQUAL( sw::SkillResult::Ok, _state.rankUp( "stance_a", 3 ) ); // 층 2 를 base 두 랭크로 연다

    SW_EXPECT_EQUAL( sw::SkillResult::RequiredByOther, _state.rankDown( "base" ) );
    SW_EXPECT_EQUAL( 2, _state.getRank( "base" ) );
    SW_EXPECT_EQUAL( 7, _state.getPoints() );

    SW_EXPECT_EQUAL( sw::SkillResult::Ok, _state.rankDown( "stance_a" ) );
    SW_EXPECT_EQUAL( 8, _state.getPoints() );
    SW_EXPECT_EQUAL( sw::SkillResult::Ok, _state.rankUp( "power", 3 ) );
    SW_EXPECT_EQUAL( sw::SkillResult::RequiredByOther, _state.rankDown( "base" ) ); // 선행 랭크 2
    SW_EXPECT_EQUAL( sw::SkillResult::Ok, _state.rankDown( "power" ) );
    SW_EXPECT_EQUAL( sw::SkillResult::Ok, _state.rankDown( "base" ) );
    SW_EXPECT_EQUAL( 1, _state.getRank( "base" ) );
    SW_EXPECT_EQUAL( 9, _state.getPoints() );
}

/**
 * @brief [SkillTreeStateTest] 결함: 위층 둘이 서로의 점수로 열린 것으로 쳐서 아래층을 환불할 수 있었다(닿을 수 없는 배치). 배우는 순서를 되짚어 거절한다
 */
SW_TEST_CASE_F( SkillTreeStateTest, RankDownCannotDropTheFloorUnderTwoUpperSkills )
{
    _state.initialize( _catalog.find( "tiers" ) );
    _state.addPoints( 3 );
    SW_EXPECT_EQUAL( sw::SkillResult::Ok, _state.rankUp( "floor", 1 ) );
    SW_EXPECT_EQUAL( sw::SkillResult::Ok, _state.rankUp( "upper_a", 1 ) );
    SW_EXPECT_EQUAL( sw::SkillResult::Ok, _state.rankUp( "upper_b", 1 ) );

    SW_EXPECT_EQUAL( sw::SkillResult::RequiredByOther, _state.rankDown( "floor" ) );
    SW_EXPECT_EQUAL( 1, _state.getRank( "floor" ) );
    SW_EXPECT_EQUAL( 0, _state.getPoints() );

    SW_EXPECT_EQUAL( sw::SkillResult::Ok, _state.rankDown( "upper_a" ) ); // 위층은 순서 없이 내릴 수 있다
    SW_EXPECT_EQUAL( sw::SkillResult::RequiredByOther, _state.rankDown( "floor" ) );
    SW_EXPECT_EQUAL( sw::SkillResult::Ok, _state.rankDown( "upper_b" ) );
    SW_EXPECT_EQUAL( sw::SkillResult::Ok, _state.rankDown( "floor" ) );
    SW_EXPECT_EQUAL( 3, _state.getPoints() );
}

/**
 * @brief [SkillTreeStateTest] 결함: 다시 시작해도 남은 점수가 그대로라 앞 판의 점수를 들고 갔다. 트리가 없어도 조회는 멀쩡하다
 */
SW_TEST_CASE_F( SkillTreeStateTest, InitializeStartsOver )
{
    _state.initialize( _catalog.find( "combat" ) );
    _state.addPoints( 4 );
    SW_EXPECT_EQUAL( sw::SkillResult::Ok, _state.rankUp( "base", 1 ) );

    _state.initialize( _catalog.find( "tiers" ) );
    SW_EXPECT_EQUAL( 0, _state.getPoints() );
    SW_EXPECT_EQUAL( 0, _state.getSpentPoints() );

    _state.initialize( nullptr );
    SW_EXPECT_EQUAL( 0, _state.getRank( "base" ) );
    SW_EXPECT_EQUAL( sw::SkillResult::UnknownSkill, _state.evaluateRankUp( "base", 1 ) );
    SW_EXPECT_EQUAL( 0, _state.refundAll() );
}

/**
 * @brief [SkillTreeCatalogTest] 깨진 선행 랭크와 같은 id 의 스킬은 알리고 파일째 거절한다(카탈로그는 전부 아니면 없음). 없는 선행 스킬도 로드 실패이고 카탈로그는 앞 값 그대로다. `requires` 의 랭크 생략은 1 이다
 */
SW_TEST_CASE( SkillTreeCatalogTest, ReportsBrokenSkills )
{
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" );
    SW_EXPECT_LOG( "SkillTree.SkillInvalidFieldsSkipped" );
    SW_EXPECT_LOG( "SkillTree.SkillDuplicateSkipped" );
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );
    SW_EXPECT_LOG( "SkillTree.SkillNeverLearnable" );

    sw::SkillTreeCatalog  catalog;
    constexpr const utf8* kBrokenXML = R"(<SkillTreeCatalog><Tree id="t">
  <Skill id="base" maxRank="3"/>
  <Skill id="plain"><Require skillID="base"/></Skill>
  <Skill id="zero"><Require skillID="base" rank="0"/></Skill>
  <Skill id="base" maxRank="9"/>
</Tree></SkillTreeCatalog>)";
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( kBrokenXML, "MonsterHuntTest" ) );
    SW_EXPECT_TRUE( catalog.isEmpty() );

    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<SkillTreeCatalog><Tree id="t"><Skill id="base" maxRank="3"/><Skill id="plain"><Require skillID="base"/></Skill></Tree></SkillTreeCatalog>)", "MonsterHuntTest" ) );
    const sw::SkillTreeDef* pTree = catalog.find( "t" );
    SW_REQUIRE_TRUE( pTree != nullptr );
    const sw::SkillDef* pPlain = pTree->findSkill( "plain" );
    SW_REQUIRE_TRUE( pPlain != nullptr );
    SW_REQUIRE_EQUAL( size_t( 1 ), pPlain->_listRequirement.size() );
    SW_EXPECT_EQUAL( 1, pPlain->_listRequirement[0]._rank );

    // 없는 선행 스킬(missing)은 로드 실패다. 카탈로그는 부르기 전 값 그대로다(새 카탈로그에 읽어 옮긴다).
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<SkillTreeCatalog><Tree id="lost"><Skill id="orphan"><Require skillID="missing" rank="1"/></Skill></Tree></SkillTreeCatalog>)", "MonsterHuntTest" ) );
    SW_EXPECT_TRUE( catalog.find( "lost" ) == nullptr );
    SW_EXPECT_TRUE( catalog.find( "t" ) != nullptr );
}

/**
 * @brief [SkillTreeCatalogTest] 순환 · 자기 참조 · 도달 못 할 랭크 · 그것에 기대는 스킬은 영원히 못 배우는 것으로 찾아 알린다. 멀쩡한 사슬은 순서와 상관없이 지난다
 */
SW_TEST_CASE( SkillTreeCatalogTest, FindsUnlearnableSkills )
{
    SW_EXPECT_LOG( "SkillTree.SkillNeverLearnable" );
    sw::SkillTreeCatalog  catalog;
    constexpr const utf8* kXML = R"(<SkillTreeCatalog><Tree id="t">
  <Skill id="late"><Require skillID="early" rank="2"/></Skill>
  <Skill id="early" maxRank="2"/>
  <Skill id="ringA"><Require skillID="ringB"/></Skill>
  <Skill id="ringB"><Require skillID="ringA"/></Skill>
  <Skill id="self"><Require skillID="self"/></Skill>
  <Skill id="tooHigh"><Require skillID="early" rank="3"/></Skill>
  <Skill id="afterRing"><Require skillID="ringA"/><Require skillID="early"/></Skill>
</Tree></SkillTreeCatalog>)";
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( kXML, "MonsterHuntTest" ) ); // 못 배우는 스킬은 문맥 오류라 파일째 거절한다(전부 아니면 없음)
    SW_EXPECT_TRUE( catalog.find( "t" ) == nullptr );

    // 판정 자체는 같은 트리를 코드로 지어 본다
    sw::SkillTreeDef tree;
    const auto       addSkill = [&tree]( const utf8* pID, int32 maxRank, std::initializer_list<sw::SkillRequirement> listRequirement )
    {
        sw::SkillDef skill;
        skill._id              = sw::hashed_string( pID );
        skill._maxRank         = maxRank;
        skill._listRequirement = listRequirement;
        tree._listSkill.push_back( skill );
    };
    addSkill( "late", 1, {
                             { sw::hashed_string( "early" ), 2 }
    } );
    addSkill( "early", 2, {} );
    addSkill( "ringA", 1, {
                              { sw::hashed_string( "ringB" ), 1 }
    } );
    addSkill( "ringB", 1, {
                              { sw::hashed_string( "ringA" ), 1 }
    } );
    addSkill( "self", 1, {
                             { sw::hashed_string( "self" ), 1 }
    } );
    addSkill( "tooHigh", 1, {
                                { sw::hashed_string( "early" ), 3 }
    } );
    addSkill( "afterRing", 1, {
                                  {sw::hashed_string( "ringA" ), 1},
                                  {sw::hashed_string( "early" ), 1}
    } );
    const sw::vector<sw::hashed_string> listUnlearnable = tree.collectUnlearnableSkills();
    SW_EXPECT_EQUAL( size_t( 5 ), listUnlearnable.size() );
    for ( const utf8* pLearnable : { "late", "early" } )
    {
        SW_EXPECT_FALSE( sw::VectorUtil::contains( listUnlearnable, sw::hashed_string( pLearnable ) ) );
    }
}

/**
 * @brief [MonsterHuntCatalogTest] 표식 약점은 다 읽은 뒤에 맞춰 보므로 뒤에 적은 표식을 가리켜도 된다. 오일 · 폭탄 약점은 아이템 카탈로그의 연금술 조각으로 판을 열 때 본다
 */
SW_TEST_CASE( MonsterHuntCatalogTest, WeaknessMayNameLaterItem )
{
    SW_EXPECT_LOG( "MonsterHuntCatalog.MonsterNamesUnknownWeakness" );

    sw::MonsterHuntCatalog catalog;
    constexpr const utf8*  kLaterXML = R"(<MonsterHuntCatalog>
  <Monster id="early" readLevel="1"><Weakness type="Oil" id="later_oil"/><Weakness type="Sign" id="later_sign"/></Monster>
  <Sign id="later_sign"/>
</MonsterHuntCatalog>)";
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kLaterXML, "MonsterHuntTest" ) );
    SW_REQUIRE_TRUE( catalog.findMonster( "early" ) != nullptr );
    SW_EXPECT_EQUAL( size_t( 2 ), catalog.findMonster( "early" )->_listWeakness.size() );

    sw::ItemCatalog withOil;
    SW_REQUIRE_TRUE( withOil.loadFromDetachedText( R"(<ItemCatalog><Item id="later_oil"><MonsterHuntAlchemy type="Oil" hits="1"/></Item></ItemCatalog>)", "MonsterHuntTest" ) );
    SW_EXPECT_TRUE( catalog.validateItems( withOil ) );
    // 조각이 없는 같은 id 의 아이템은 연금술 물건이 아니다
    sw::ItemCatalog plainOil;
    SW_REQUIRE_TRUE( plainOil.loadFromDetachedText( R"(<ItemCatalog><Item id="later_oil"/></ItemCatalog>)", "MonsterHuntTest" ) );
    SW_EXPECT_FALSE( catalog.validateItems( plainOil ) );
}

/**
 * @brief [MonsterHuntCatalogTest] 깨진 원소는 원소마다 알리고 파일째 거절한다(카탈로그는 전부 아니면 없음): 상한 위 약점, 범위 밖 값, 깨진 단서가 든 계약, 모르는 원소. 없는 표식 약점도 로드 실패이고 카탈로그는 앞 값 그대로다
 */
SW_TEST_CASE( MonsterHuntCatalogTest, ReportsBrokenElements )
{
    SW_EXPECT_LOG( "MonsterHuntCatalog.MonsterWeaknessNeedsKnowledge" );
    SW_EXPECT_LOG( "MonsterHuntCatalog.MonsterNamesUnknownWeakness" );
    SW_EXPECT_LOG( "Xml.UnknownElement" );
    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" );
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );

    sw::MonsterHuntCatalog catalog;
    constexpr const utf8*  kBrokenXML = R"(<MonsterHuntCatalog>
  <Monster id="too_deep" readLevel="1" maxKnowledge="2"><Weakness id="good_bomb" type="Bomb" knowledge="3"/></Monster>
  <Monster id="no_kills" readLevel="1" killsPerLevel="0"/>
  <Monster id="kept" readLevel="1"/>
  <Contract id="broken"><Step id="s"><Clue id="c" radius="-1"/></Step></Contract>
  <Mystery/>
</MonsterHuntCatalog>)";
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( kBrokenXML, "MonsterHuntTest" ) );
    SW_EXPECT_TRUE( catalog.findMonster( "kept" ) == nullptr );
    SW_EXPECT_TRUE( catalog.findContract( "broken" ) == nullptr );

    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<MonsterHuntCatalog><Monster id="kept" readLevel="1"/></MonsterHuntCatalog>)", "MonsterHuntTest" ) );

    // 없는 표식 약점(ghost_sign)은 로드 실패다. 카탈로그는 부르기 전 값 그대로다(새 카탈로그에 읽어 옮긴다).
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<MonsterHuntCatalog><Monster id="lost" readLevel="1"><Weakness type="Sign" id="ghost_sign"/></Monster></MonsterHuntCatalog>)", "MonsterHuntTest" ) );
    SW_EXPECT_TRUE( catalog.findMonster( "lost" ) == nullptr );
    SW_EXPECT_TRUE( catalog.findMonster( "kept" ) != nullptr );
}

/**
 * @brief [MonsterHuntCatalogTest] 연금술 조각은 아이템 카탈로그가 읽는다. 적중 횟수 없는 오일이 있으면 아이템 카탈로그를 파일째 거절한다(카탈로그는 전부 아니면 없음)
 */
SW_TEST_CASE( MonsterHuntCatalogTest, OilFragmentNeedsHits )
{
    SW_EXPECT_LOG( "MonsterHuntCatalog.OilNeedsHitsMore" );
    SW_EXPECT_LOG( "ItemCatalog.ItemInvalidFieldsSkipped" );

    sw::ItemCatalog items;
    SW_EXPECT_FALSE( items.loadFromDetachedText(
        R"(<ItemCatalog><Item id="dry_oil"><MonsterHuntAlchemy type="Oil"/></Item><Item id="good_bomb"><MonsterHuntAlchemy type="Bomb" element="Fire"/></Item></ItemCatalog>)", "MonsterHuntTest" ) );
    SW_EXPECT_TRUE( items.isEmpty() );

    SW_REQUIRE_TRUE( items.loadFromDetachedText( R"(<ItemCatalog><Item id="good_bomb"><MonsterHuntAlchemy type="Bomb" element="Fire"/></Item></ItemCatalog>)", "MonsterHuntTest" ) );
    const sw::MonsterHuntAlchemyFragment* pBomb = items.findFragment<sw::MonsterHuntAlchemyFragment>( "good_bomb" );
    SW_REQUIRE_TRUE( pBomb != nullptr );
    SW_EXPECT_EQUAL( sw::MonsterHuntAlchemyType::Bomb, pBomb->_type );
}

/**
 * @brief [MonsterHuntCombatTest] 결정성: 같은 입력이면 스태미나 · 몸 동작 · 표식 상태이상(시드 난수) · 아드레날린이 같은 바이트를 내고, 중간 저장에서 이어도 같다
 */
SW_TEST_CASE_F( MonsterHuntCombatTest, CombatDeterminism )
{
    _stats.setValue( "signIntensity", 20.0f );
    const auto setup = [this]( MonsterHuntCombatRun& run ) -> bool
    {
        run._combat = sw::MonsterHuntCombat::make( _catalog, 7 );
        return run._combat.has_value();
    };
    const auto step = [this]( MonsterHuntCombatRun& run, int32 stepIndex )
    {
        sw::MonsterHuntCombat&      combat      = *run._combat;
        const sw::MonsterHuntAction arrAction[] = { sw::MonsterHuntAction::FastAttack, sw::MonsterHuntAction::StrongAttack, sw::MonsterHuntAction::Dodge, sw::MonsterHuntAction::Roll };
        if ( stepIndex % 6 == 0 )
            (void)combat.spendActionCost( arrAction[( stepIndex / 6 ) % 4] );
        if ( stepIndex % 10 == 3 )
            (void)combat.castSign( "igni", stepIndex % 20 == 3, nullptr, _stats, &_chart ); // 대체 시전은 스킬이 없어 거절된다
        if ( stepIndex % 13 == 7 )
            (void)combat.castSign( "quen", false, nullptr, _stats, &_chart );
        if ( stepIndex % 8 == 5 )
            combat.recordHitLanded();
        if ( stepIndex % 23 == 11 )
            combat.recordHitTaken();
        if ( stepIndex % 40 == 39 )
            (void)combat.consumeAdrenalinePoints();
        combat.update( sw::GameSeconds{ 1.0f / 30.0f } );
    };
    SW_EXPECT_TRUE( sw::StateBytesTestUtil::isDeterministic<MonsterHuntCombatRun>( setup, step, 240 ) );
}

SW_TEST_FILE_END()
