// ArenaEnemyStatsTest — 아레나 적의 체력 · 공격력 · 이동 속도는 몬스터 표의 행이 정하고 어빌리티 세트는 마나 · 방어만 적는다(`ArenaGameModeComponent::giveEnemySet`).
// 결함: 같은 수치를 어빌리티 세트와 몬스터 표가 따로 적어(`MonsterStatsDef::applyTo` 는 운영 호출이 없었다) 어느 쪽이 맞는지 알 수 없었다. 키트 Game_AbilityArena(nogpu).
#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Action/AbilityArena/Component/ArenaGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Action/ActionBase/MonsterCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/CombatAttributeSet.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestArenaEnemyStats )

using namespace sw;

namespace
{
    /** @struct ArenaGameModeComponentTestAccess @brief `ArenaGameModeComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ArenaGameModeComponentTestAccess
    {
        static constexpr const utf8* kGiveEnemySet = "giveEnemySet";

        static bool giveEnemySet( AbilitySystemComponent& abilities, const hashed_string& setID, const MonsterCatalog* pMonsters, const CatalogKey<MonsterDef>& monster ) { return test::ReflectedMethod<bool( AbilitySystemComponent&, const hashed_string&, const MonsterCatalog*, const CatalogKey<MonsterDef>& )>::callStatic<ArenaGameModeComponent>( kGiveEnemySet, abilities, setID, pMonsters, monster ); }
    };

    constexpr const utf8* kArenaSets = R"(<AbilityCatalog>
  <AbilitySet id="ArenaGrunt"><AttributeSet class="Combat"><Attribute name="Armor" base="20"/><Attribute name="Mana" base="100"/><Attribute name="MaxMana" base="100"/></AttributeSet></AbilitySet>
</AbilityCatalog>)";

    constexpr const utf8* kArenaMonsters = R"(<MonsterCatalog>
  <Monster id="arena_grunt" name="Arena Grunt"><Stats hp="40" maxHP="40" atk="4" speed="3"/></Monster>
</MonsterCatalog>)";

    /** @brief 세트 · 표를 읽고 어빌리티 시스템 하나를 세웁니다. */
    struct Fixture
    {
        AbilityCatalog          _abilities;
        MonsterCatalog          _monsters;
        AbilityClassRegistry    _classes;
        GameObjectManager       _manager;
        AbilitySystemComponent* _pUnit{ nullptr };
        uint8                   _bReady : 1; ///< 세트 · 표를 읽고 어빌리티 시스템을 세웠다

        Fixture()
            : _pUnit{ nullptr }
            , _bReady{ SW_FALSE }
        {
            _pUnit             = _manager.createGameObject( hashed_string( "ArenaGrunt" ) )->addComponent<AbilitySystemComponent>();
            const bool bLoaded = _pUnit != nullptr && _abilities.loadFromDetachedText( kArenaSets, "ArenaEnemyStatsTest" ) && _monsters.loadFromDetachedText( kArenaMonsters, "ArenaEnemyStatsTest" );
            if ( bLoaded == false )
                return;
            _bReady = SW_TRUE;
            _pUnit->setCatalog( &_abilities );
            _pUnit->setClassRegistry( &_classes );
        }

        float32 read( const hashed_string& attribute ) const { return _pUnit->getAttributeValue( attribute ).value_or( -1.0f ); }
    };
} // namespace

/** @brief [ArenaEnemyStatsTest] 행의 체력 · 공격력 · 이동 속도와 세트의 방어 · 마나가 한 몸에 모인다 */
SW_TEST_CASE( ArenaEnemyStatsTest, RowAndSetFillTheCombatSet )
{
    Fixture fixture;
    SW_REQUIRE_TRUE( fixture._bReady == SW_TRUE );
    SW_REQUIRE_TRUE( ArenaGameModeComponentTestAccess::giveEnemySet( *fixture._pUnit, hashed_string( "ArenaGrunt" ), &fixture._monsters, CatalogKey<MonsterDef>{ hashed_string( "arena_grunt" ) } ) );
    SW_EXPECT_EQUAL( 40.0f, fixture.read( CombatAttributes::health() ) );
    SW_EXPECT_EQUAL( 40.0f, fixture.read( CombatAttributes::maxHealth() ) );
    SW_EXPECT_EQUAL( 4.0f, fixture.read( CombatAttributes::attackPower() ) );
    SW_EXPECT_EQUAL( 3.0f, fixture.read( CombatAttributes::moveSpeed() ) );
    SW_EXPECT_EQUAL( 20.0f, fixture.read( CombatAttributes::armor() ) );
    SW_EXPECT_EQUAL( 100.0f, fixture.read( CombatAttributes::mana() ) );
}

/** @brief [ArenaEnemyStatsTest] 결함 방지: 몬스터 표가 없거나 행이 없으면 세트만으로 적을 세우지 않고 어빌리티 시스템에 아무것도 주지 않는다 */
SW_TEST_CASE( ArenaEnemyStatsTest, MissingTableOrRowGivesNothing )
{
    SW_EXPECT_LOG( "ArenaGameMode.MonsterCatalogMissing" );
    SW_EXPECT_LOG( "ArenaGameMode.EnemyRowMissing" );
    Fixture fixture;
    SW_REQUIRE_TRUE( fixture._bReady == SW_TRUE );
    SW_EXPECT_FALSE( ArenaGameModeComponentTestAccess::giveEnemySet( *fixture._pUnit, hashed_string( "ArenaGrunt" ), nullptr, CatalogKey<MonsterDef>{ hashed_string( "arena_grunt" ) } ) );
    SW_EXPECT_FALSE( ArenaGameModeComponentTestAccess::giveEnemySet( *fixture._pUnit, hashed_string( "ArenaGrunt" ), &fixture._monsters, CatalogKey<MonsterDef>{ hashed_string( "ghost" ) } ) );
    SW_EXPECT_FALSE( fixture._pUnit->attributes().has( CombatAttributes::health() ) );
}

SW_TEST_FILE_END()
