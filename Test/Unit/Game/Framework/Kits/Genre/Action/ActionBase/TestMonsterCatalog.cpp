#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Action/ActionBase/MonsterCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/CombatAttributeSet.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestMonsterCatalog )

// MonsterCatalogTest — 카탈로그: 사격 · 보상 · 패턴 읽기, 공격 간격 0 인 사격 종(결함), 이번 읽기에 하나도 없으면 실패(결함). 키트 Game_ActionBase(nogpu).

namespace
{
    constexpr float32 kTolerance = sw::MathUtil::kCoarseEpsilon;

    /** @brief 패턴으로 도는 종 하나입니다. 패턴 종은 사격 간격(<AI coolTime>)이 0 이어도 된다. */
    constexpr const utf8* kPatternMonsterXML = R"(<MonsterCatalog>
  <Monster id="charger" name="Charger" pattern="lunge"><Stats hp="100" maxHP="100" atk="5" def="0" speed="6" radius="0.5" invincibility="0"/><AI coolTime="0"/><Shot projectile="bolt"/></Monster>
  <Pattern id="lunge" start="wait">
    <State id="wait" frames="4" next="rush" onHit="reel"/>
    <State id="rush" frames="4" next="spit" moveX="1" attack="true"/>
    <State id="spit" frames="4" next="wait" fire="true"/>
    <State id="reel" frames="4" next="wait" moveX="-1"/>
    <State id="rage" frames="2" next="rush"/>
    <Phase below="0.5" start="rage"/>
  </Pattern>
</MonsterCatalog>)";

    const sw::hashed_string kCharger{ "charger" };
} // namespace

/**
 * @brief [MonsterCatalogTest] 스탯 · AI · 사격 줄 · 보상을 읽는다. 적지 않은 보상은 0 이다
 */
SW_TEST_CASE( MonsterCatalogTest, ReadsAllSections )
{
    sw::MonsterCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<MonsterCatalog>
  <Monster id="boss" name="Boss" archetype="RangedShooter" prefab="prefabs/boss.prefab.xml"><Drop rewardID="exp" amount="10"/><Drop rewardID="souls" amount="3"/>
    <Stats hp="220" maxHP="300" atk="12" def="16" speed="0.9" radius="0.7"/>
    <AI coolTime="1.5" firstDelay="1.25"/>
    <Shot angle="0" projectile="orb"/>
    <Shot angle="85.94367" projectile="orb_slow"/>
  </Monster>
</MonsterCatalog>)",
                                                   "reads" ) );
    const sw::MonsterDef* pBoss = catalog.find( sw::hashed_string( "boss" ) );
    SW_REQUIRE_NOT_NULL( pBoss );
    SW_EXPECT_TRUE( pBoss->_archetype == sw::MonsterArchetype::RangedShooter );
    SW_EXPECT_EQUAL( 220, pBoss->_stats._hp );
    SW_EXPECT_EQUAL( 300, pBoss->_stats._maxHP );
    sw::GameObjectManager       manager;
    sw::AbilitySystemComponent* pUnit = manager.createGameObject( sw::hashed_string( "Boss" ) )->addComponent<sw::AbilitySystemComponent>();
    SW_REQUIRE_NOT_NULL( pUnit );
    // 세트는 마나 · 방어만 적는다 — 체력 · 공격력 · 이동 속도는 몬스터 행이 정한다(세트에 또 적으면 거절한다).
    sw::AbilityCatalog abilityCatalog;
    SW_REQUIRE_TRUE( abilityCatalog.loadFromDetachedText( R"(<AbilityCatalog>
  <AbilitySet id="BossSet"><AttributeSet class="Combat"><Attribute name="Mana" base="0"/><Attribute name="MaxMana" base="0"/><Attribute name="Armor" base="3"/></AttributeSet></AbilitySet>
</AbilityCatalog>)",
                                                          "reads" ) );
    sw::AbilityClassRegistry abilityClasses;
    pUnit->setCatalog( &abilityCatalog );
    pUnit->setClassRegistry( &abilityClasses );
    SW_REQUIRE_TRUE( pBoss->_stats.applyTo( *pUnit, sw::hashed_string( "BossSet" ) ) ); // 카탈로그의 스탯이 전투 세트에 그대로 옮는다
    SW_EXPECT_NEAR( 220.0f, pUnit->getAttributeValue( sw::CombatAttributes::health() ).value_or( 0.0f ), kTolerance );
    SW_EXPECT_NEAR( 300.0f, pUnit->getAttributeValue( sw::CombatAttributes::maxHealth() ).value_or( 0.0f ), kTolerance );
    SW_EXPECT_NEAR( 12.0f, pUnit->getAttributeValue( sw::CombatAttributes::attackPower() ).value_or( 0.0f ), kTolerance );
    SW_EXPECT_NEAR( 3.0f, pUnit->getAttributeValue( sw::CombatAttributes::armor() ).value_or( 0.0f ), kTolerance ); // 세트의 값은 그대로다
    SW_EXPECT_TRUE( pBoss->_ai._firstAttackDelay == sw::Duration::fromMilliseconds( 1250 ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), pBoss->_listShot.size() );
    SW_EXPECT_NEAR( 1.5f, pBoss->_listShot[1]._angle.radians(), kTolerance );
    SW_EXPECT_TRUE( pBoss->_listShot[1]._projectileID.key() == sw::hashed_string( "orb_slow" ) );
    SW_EXPECT_FALSE( pBoss->_prefab.empty() ); // 프리팹 칸을 읽었다(경로는 색인이 풀므로 글 그대로를 견주지 않는다)
    // 미리 읽기가 모습 프리팹을 따라간다 — 빠지면 그 종이 처음 나온 프레임이 프리팹을 동기로 읽었다. 뷰가 없는 서버는 읽지 않는다.
    sw::vector<sw::string> listPath;
    catalog.collectReferencedAssetPaths( listPath );
    const sw::vector<sw::string> listExpected = sw::build::kWithClientCode ? sw::vector<sw::string>{ pBoss->_prefab.path() } : sw::vector<sw::string>{};
    SW_EXPECT_TRUE( listPath == listExpected );
    SW_EXPECT_EQUAL( 3, pBoss->getDrop( sw::hashed_string( "souls" ) ) );
    SW_EXPECT_EQUAL( 0, pBoss->getDrop( sw::hashed_string( "gold" ) ) );
    SW_EXPECT_TRUE( catalog.find( sw::hashed_string( "ghost" ) ) == nullptr );

    catalog.clear();
    SW_EXPECT_TRUE( catalog.isEmpty() );
}

/**
 * @brief [MonsterCatalogTest] 결함: 표가 해시 맵이라 전체 순회가 버킷 순서였다(STL 컨테이너 구성에서 실행마다 갈린다). 순회는 문서 순서이고 겹친 id 는 앞 정의를 덮지 않는다
 */
SW_TEST_CASE( MonsterCatalogTest, IteratesInDocumentOrder )
{
    SW_EXPECT_LOG( "GameDataXML.DuplicateID" );

    sw::MonsterCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<MonsterCatalog>
  <Monster id="zombie" name="Z"/>
  <Monster id="bat" name="B"/>
  <Monster id="mimic" name="M"/>
</MonsterCatalog>)",
                                                   "order" ) );
    const sw::vector<sw::MonsterDef>& listMonster = catalog.getAll();
    SW_REQUIRE_EQUAL( size_t( 3 ), listMonster.size() );
    SW_EXPECT_TRUE( listMonster[0]._id == sw::hashed_string( "zombie" ) );
    SW_EXPECT_TRUE( listMonster[1]._id == sw::hashed_string( "bat" ) );
    SW_EXPECT_TRUE( listMonster[2]._id == sw::hashed_string( "mimic" ) );

    // 겹친 id 는 오류이고 파일째 거절한다. 실패한 읽기는 앞 내용을 그대로 둔다.
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<MonsterCatalog><Monster id="bat" name="B1"/><Monster id="bat" name="B2"/></MonsterCatalog>)", "dup" ) );
    SW_REQUIRE_EQUAL( size_t( 3 ), catalog.getCount() );
    SW_EXPECT_EQUAL( sw::string( "B" ), catalog.getAt( 1 )._name );
}

/**
 * @brief [MonsterCatalogTest] 결함: 공격 간격 0 인 사격 종을 받아 프레임마다 쐈다. 모르는 자식 · 음수 보상과 함께 몬스터마다 오류를 남기고 파일째 거절한다(카탈로그는 전부 아니면 없음)
 */
SW_TEST_CASE( MonsterCatalogTest, BrokenMonstersAreSkipped )
{
    SW_EXPECT_LOG( "MonsterCatalog.ShooterNeedsCoolTime" );
    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" );
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_LOG( "Xml.UnknownElement" );

    sw::MonsterCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<MonsterCatalog>
  <Monster id="rapid" name="r"><AI coolTime="0"/><Shot projectile="bolt"/></Monster>
  <Monster id="odd" name="o"><Mystery/></Monster>
  <Monster id="debt" name="d"><Drop rewardID="gold" amount="-1"/></Monster>
  <Beast/>
  <Monster id="still" name="s"><AI coolTime="0"/></Monster>
</MonsterCatalog>)",
                                                   "broken" ) );
    SW_EXPECT_TRUE( catalog.isEmpty() );

    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<MonsterCatalog><Monster id="still" name="s"><AI coolTime="0"/></Monster></MonsterCatalog>)", "still" ) );
    SW_EXPECT_TRUE( catalog.find( sw::hashed_string( "still" ) ) != nullptr ); // 쏘지 않는 종은 간격 0 이어도 된다
}

/**
 * @brief [MonsterCatalogTest] 결함: 앞서 읽은 몬스터가 있으면 이번 글에 하나도 없어도 성공이라 했다. 이번 읽기에 하나도 없으면 실패다(`<Monstr>` 오타 — 원소 이름은 대소문자를 가리지 않아 `<monster>` 는 읽힌다)
 */
SW_TEST_CASE( MonsterCatalogTest, ReadingNothingFails )
{
    SW_EXPECT_LOG( "Xml.UnknownElement" );
    SW_EXPECT_LOG( "XMLCatalog.NoEntries" );

    sw::MonsterCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<MonsterCatalog><Monstr id="typo" name="t"/></MonsterCatalog>)", "typo" ) );
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<MonsterCatalog><Monster id="one" name="o"/></MonsterCatalog>)", "one" ) );
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<MonsterCatalog/>)", "empty" ) );
    SW_EXPECT_TRUE( catalog.find( sw::hashed_string( "one" ) ) != nullptr );
}

/** @brief [MonsterCatalogTest] 허수아비에 주는 어빌리티 세트는 표의 `<Combatant>` 가 정한다. 적지 않은 표는 nullptr 이라 게임 기능이 켜지지 않고, 세트를 비우면 파일째 거절한다 */
SW_TEST_CASE( MonsterCatalogTest, CombatantAbilitySetComesFromTheTable )
{
    SW_EXPECT_LOG( "XMLFields.RequiredFieldMissing" );

    sw::MonsterCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<MonsterCatalog><Combatant abilitySet="Dummy"/><Monster id="one" name="o"/></MonsterCatalog>)", "combatant" ) );
    SW_REQUIRE_NOT_NULL( catalog.findCombatant() );
    SW_EXPECT_TRUE( catalog.findCombatant()->_abilitySet.key() == sw::hashed_string( "Dummy" ) );
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<MonsterCatalog><Combatant/><Monster id="one" name="o"/></MonsterCatalog>)", "unset" ) );
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<MonsterCatalog><Monster id="one" name="o"/></MonsterCatalog>)", "plain" ) );
    SW_EXPECT_NULL( catalog.findCombatant() );
}

/** @brief [MonsterCatalogTest] 게임 기능 ActionCombat 를 켜는 두 미니게임의 표는 `<Combatant>` 를 적었고, 그 세트는 공용 어빌리티 카탈로그에 있다 */
SW_TEST_CASE( MonsterCatalogTest, ShippedTablesNameAnExistingCombatantSet )
{
    const sw::shared_ptr<const sw::AbilityCatalog> pAbilities = sw::SharedAssetCache<sw::AbilityCatalog>::load( "common/definitions/catalogs/common.abilities.xml" ).snapshot();
    SW_REQUIRE_TRUE( pAbilities != nullptr );
    for ( const utf8* const pPath : { "game/definitions/kit_demos/kit_demos.monsters.xml", "game/definitions/velmora/velmora.monsters.xml" } )
    {
        const sw::shared_ptr<const sw::MonsterCatalog> pMonsters = sw::SharedAssetCache<sw::MonsterCatalog>::load( pPath ).snapshot();
        SW_REQUIRE_TRUE( pMonsters != nullptr );
        SW_REQUIRE_NOT_NULL( pMonsters->findCombatant() );
        SW_EXPECT_TRUE( pAbilities->findAbilitySet( pMonsters->findCombatant()->_abilitySet.key() ) != nullptr );
    }
}

/** @brief [MonsterCatalogTest] 결함: 순찰 · 감지 · 공격 거리를 읽고 액션 룸이 버렸다. 칸을 지웠으므로 적으면 파일째 거절한다 - 적은 값이 말없이 버려지지 않는다 */
SW_TEST_CASE( MonsterCatalogTest, UnusedAIFieldIsRejected )
{
    SW_EXPECT_LOG( "XMLFields.UnknownField" );

    sw::MonsterCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<MonsterCatalog><Monster id="a" name="a"><AI patrolRange="4"/></Monster><Monster id="b" name="b"><AI coolTime="1"/></Monster></MonsterCatalog>)", "dropped" ) );
    SW_EXPECT_TRUE( catalog.isEmpty() );
}

/** @brief [MonsterCatalogTest] 표의 `<Pattern>` 을 읽고 `<Monster pattern>` 이 가리킨다. 패턴 종은 사격 간격 0 이어도 되고, 쏘는 패턴(fire)인데 `<Shot>` 이 없으면 파일째 거절한다 */
SW_TEST_CASE( MonsterCatalogTest, PatternsBelongToTheTable )
{
    SW_EXPECT_LOG( "MonsterCatalog.PatternFiresWithoutShot" );

    sw::MonsterCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kPatternMonsterXML, "pattern" ) );
    const sw::MonsterDef* const pCharger = catalog.find( kCharger );
    SW_REQUIRE_NOT_NULL( pCharger );
    const sw::AIPatternDef* const pPattern = catalog.getPatternCatalog().find( pCharger->_patternID );
    SW_REQUIRE_NOT_NULL( pPattern );
    SW_EXPECT_EQUAL( size_t( 5 ), pPattern->_listState.size() );
    SW_EXPECT_EQUAL( size_t( 1 ), pPattern->_listPhase.size() );

    SW_EXPECT_FALSE( catalog.loadFromDetachedText(
        R"(<MonsterCatalog><Monster id="mute" name="m" pattern="p"/><Pattern id="p" start="a"><State id="a" frames="2" next="b"/><State id="b" frames="2" next="a" fire="true"/></Pattern></MonsterCatalog>)", "mute" ) );
    SW_EXPECT_TRUE( catalog.find( kCharger ) != nullptr ); // 거절한 읽기는 앞 표를 그대로 둔다
}

SW_TEST_FILE_END()
