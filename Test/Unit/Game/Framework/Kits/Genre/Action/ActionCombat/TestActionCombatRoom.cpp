#include "pch.h"

#include "Core/Event/EventDispatcherSubsystem.h"
#include "Core/Math/MathUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/ActionCombat/ActionCombatRoom.h"
#include "Game/Framework/Runtime/Base/Flow/GameEventUtil.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileDef.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileSimulation.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/CombatAttributeSet.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestActionCombatRoom )

// ActionCombatRoomTest — 룸 전투: 공격 방향 · 방어 · 쿨다운, 닿음과 탄 피해, 무적과 대시, 사격 간격과 탄 방향, 탄 카탈로그의 탄, 클리어 · 패배 이벤트, 상태 왕복.
// 결함: 적을 세우지 못한 보스 룸이 "보스 처치" 를 알렸다 · 클리어 뒤 남은 탄이 플레이어를 때렸다 · 음수 시간이 적을 거꾸로 움직였다 · NaN · 최대 초과 체력의 상태를 받았다.
// MonsterCatalogTest — 카탈로그: 사격 · 보상 읽기, 공격 간격 0 인 사격 종(결함), 이번 읽기에 하나도 없으면 실패(결함). 키트 Game_ActionCombat(nogpu).

namespace
{
    /** @brief 이 룸의 적을 다 쓰러뜨렸으면 true 입니다. `_bCleared` 는 `PROPERTY( RuntimeState )` 칸이다. */
    bool isCleared( const sw::ActionCombatRoom& room ) { return sw::test::ReflectedFieldRead::read<bool>( room, "_bCleared" ); }

    /** @brief 룸이 쓰는 배치입니다. `_layout` 은 `PROPERTY( Transient )` 칸이다. */
    const sw::ActionCombatRoomLayout& getLayout( const sw::ActionCombatRoom& room ) { return sw::test::ReflectedFieldRead::readReference<sw::ActionCombatRoomLayout>( room, "_layout" ); }

    // 시간은 0.25 초 스텝이라 float 오차가 없다. 공격 피해 34, 공격 상자는 앞 0.85 중심 반지름 0.45, 몸은 반지름 0.28 이다.
    constexpr const utf8* kRoomMonsterXML = R"(<MonsterCatalog>
  <Monster id="grunt" name="Grunt"><Stats hp="50" maxHP="50" atk="7" def="4" speed="0" radius="0.5"/></Monster>
  <Monster id="walker" name="Walker"><Stats hp="50" maxHP="50" atk="7" speed="2" radius="0.5"/></Monster>
  <Monster id="heavy" name="Heavy"><Stats hp="100" maxHP="100" atk="7" def="0" speed="0" radius="0.5" invincibility="1"/></Monster>
  <Monster id="shooter" name="Shooter" archetype="RangedShooter"><Stats hp="50" maxHP="50" atk="7" speed="2" radius="0.5"/></Monster>
  <Monster id="gunner" name="Gunner"><Stats hp="10" maxHP="10" speed="0" radius="0.5"/><AI coolTime="1" firstDelay="0.5"/><Shot projectile="bolt"/></Monster>
  <Monster id="sideGunner" name="SideGunner"><Stats hp="10" maxHP="10" speed="0" radius="0.5"/><AI coolTime="4" firstDelay="0.25"/><Shot angle="90" projectile="bolt_long"/></Monster>
  <Monster id="slowGunner" name="SlowGunner"><Stats hp="10" maxHP="10" speed="0" radius="0.5"/><AI coolTime="4" firstDelay="0.25"/><Shot projectile="drift"/></Monster>
  <Monster id="sniper" name="Sniper"><Stats hp="10" maxHP="10" speed="0" radius="0.5"/><AI coolTime="4" firstDelay="0.25"/><Shot projectile="bullet"/></Monster>
  <Monster id="marksman" name="Marksman"><Stats hp="10" maxHP="10" speed="0" radius="0.5"/><AI coolTime="4" firstDelay="0.25"/><Shot projectile="spent"/></Monster>
  <Monster id="forever" name="Forever"><Stats hp="10" maxHP="10" speed="0" radius="0.5"/><AI coolTime="1"/><Shot projectile="endless"/></Monster>
  <Monster id="ghostShot" name="GhostShot"><Stats hp="10" maxHP="10" speed="0" radius="0.5"/><AI coolTime="1"/><Shot projectile="ghost"/></Monster>
</MonsterCatalog>)";

    // 사격 줄이 가리키는 탄(쏘는 법은 몬스터, 날아가는 것은 탄). 룸에는 벽이 없어 수명으로 끝나고 사거리는 두지 않는다. `endless` 는 수명도 사거리도 없어 룸이 받지 않는다.
    constexpr const utf8* kRoomProjectileXML = R"(<ProjectileCatalog>
  <Projectile id="bolt" speed="2" lifetime="1" range="0" radius="0.25" damage="9"/>
  <Projectile id="bolt_long" speed="2" lifetime="2" range="0" radius="0.25" damage="9"/>
  <Projectile id="drift" speed="1" lifetime="8" range="0" radius="0.1" damage="9"/>
  <Projectile id="bullet" speed="40" lifetime="1" range="0" radius="0.1" damage="9"/>
  <Projectile id="spent" speed="40" lifetime="0" range="4" radius="0.1" damage="9"/>
  <Projectile id="endless" speed="1" lifetime="0" range="0" radius="0.1" damage="9"/>
</ProjectileCatalog>)";

    // 패턴으로 도는 종. 속도 6 m/s 는 패턴 프레임(60 Hz)마다 0.1 m 다. wait 4 프레임 → rush(다가가며 닿으면 피해) 4 프레임 → spit(들어설 때 한 차례 쏜다) 4 프레임을 돈다.
    // 맞으면 wait 에서 reel(물러난다)로, 체력이 절반 아래면 rage(2 프레임) 를 거쳐 바로 rush 로 간다. 패턴 종은 사격 간격(<AI coolTime>)이 0 이어도 된다.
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

    constexpr float32 kRoomStep      = 0.25f;
    constexpr float32 kRoomTolerance = sw::MathUtil::kCoarseEpsilon;
    /** @brief 패턴 프레임 하나의 걸음입니다. 룸이 쓰는 길이와 같은 식이라 걸음마다 정확히 한 프레임이 돈다. */
    const float32 kPatternStep = sw::Duration::fromSeconds( sw::constant::time::kDefaultFixedStepSeconds ).toSecondsFloat32();

    const sw::hashed_string kGrunt{ "grunt" };
    const sw::hashed_string kWalker{ "walker" };
    const sw::hashed_string kHeavy{ "heavy" };
    const sw::hashed_string kShooter{ "shooter" };
    const sw::hashed_string kGunner{ "gunner" };
    const sw::hashed_string kSideGunner{ "sideGunner" };
    const sw::hashed_string kSlowGunner{ "slowGunner" };
    const sw::hashed_string kCharger{ "charger" };

    /** @brief 카탈로그를 건 게임 범위입니다. 테스트 본문이 `ScopedGameScope` 로 겁니다. */
    struct RoomFixture
    {
        sw::MonsterCatalog      _catalog;
        sw::ProjectileCatalog   _projectiles;
        sw::SubsystemCollection _scope;

        [[nodiscard]] bool setUp( const utf8* pMonsterXML = kRoomMonsterXML )
        {
            return _catalog.loadFromDetachedText( pMonsterXML, "ActionCombatRoomTest" ) && _projectiles.loadFromDetachedText( kRoomProjectileXML, "ActionCombatRoomTest" ) &&
                   _scope.registerBorrowed<sw::MonsterCatalog>( &_catalog ) && _scope.registerBorrowed<sw::ProjectileCatalog>( &_projectiles );
        }
    };

    struct ActionCombatRoomTestUtil
    {
        /** @brief 씬 데이터(`kit_demo_action_combat.scene.xml`)와 같은 플레이어 값입니다(코드에는 기본값이 없다). */
        static sw::ActionCombatRoomRules makeSettings()
        {
            sw::ActionCombatRoomRules settings{};
            settings._dashCooldown       = sw::Duration::fromMilliseconds( 850 );
            settings._dashInvulnerable   = sw::Duration::fromMilliseconds( 220 );
            settings._hitInvulnerable    = sw::Duration::fromMilliseconds( 700 );
            settings._attackCooldown     = sw::Duration::fromMilliseconds( 280 );
            settings._playerAttackDamage = 34.0f;
            settings._playerRadius       = 0.28f;
            settings._attackReach        = 0.85f;
            settings._attackRadius       = 0.45f;
            return settings;
        }

        static sw::ActionCombatRoomFrameInput makeInput( const sw::float2& position = sw::float2{ 0.0f, 0.0f }, sw::FacingDirection facing = sw::FacingDirection::Right, bool bAttack = false, bool bDash = false )
        {
            sw::ActionCombatRoomFrameInput input;
            input._playerPosition = position;
            input._facing         = facing;
            input._bAttackPressed = bAttack ? SW_TRUE : SW_FALSE;
            input._bDashPressed   = bDash ? SW_TRUE : SW_FALSE;
            return input;
        }

        static sw::ActionCombatRoomFrameInput makeAttack( sw::FacingDirection facing = sw::FacingDirection::Right ) { return makeInput( sw::float2{ 0.0f, 0.0f }, facing, true ); }

        /** @brief 적 하나를 세운 보스 룸을 시작합니다. 보스 룸은 `getBossHPFill` 로 체력이 보인다. */
        static void startBossWith( sw::ActionCombatRoom& room, const sw::hashed_string& monsterID, const sw::float2& position )
        {
            sw::ActionCombatRoomLayout   layout;
            sw::ActionCombatRoomSpawnDef spawn;
            spawn._monsterID = monsterID;
            spawn._position  = position;
            layout._bossSpawns.push_back( spawn );
            room.setLayout( layout );
            room.startBoss();
        }

        static void startHallWith( sw::ActionCombatRoom& room, const sw::hashed_string& monsterID, const sw::float2& position )
        {
            sw::ActionCombatRoomLayout   layout;
            sw::ActionCombatRoomSpawnDef spawn;
            spawn._monsterID = monsterID;
            spawn._position  = position;
            layout._hallSpawns.push_back( spawn );
            room.setLayout( layout );
            room.startHall();
        }

        /** @brief 룸의 첫 적의 x 자리입니다. */
        static float32 readFirstEnemyX( const sw::ActionCombatRoom& room )
        {
            sw::vector<sw::ActionCombatRoomEnemy> enemies;
            room.collectEnemies( enemies );
            return enemies.empty() ? std::numeric_limits<float32>::quiet_NaN() : enemies[0]._position._x;
        }
    };
} // namespace

/**
 * @brief [ActionCombatRoomTest] 공격은 바라보는 쪽 상자에 닿은 적에게만 들어가고, 방어를 뺀 값이며, 쿨다운이 끝나야 다시 나간다
 */
SW_TEST_CASE( ActionCombatRoomTest, AttackHitsFacingBoxWithArmorAndCooldown )
{
    RoomFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    sw::game::ScopedGameScope scopedScope( fixture._scope );
    sw::ActionCombatRoom      room;
    room.setSettings( ActionCombatRoomTestUtil::makeSettings() );
    ActionCombatRoomTestUtil::startBossWith( room, kGrunt, sw::float2{ 1.0f, 0.0f } );
    SW_EXPECT_NEAR( 1.0f, room.getBossHPFill(), kRoomTolerance );

    (void)room.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeAttack( sw::FacingDirection::Left ) ); // 등 뒤로 휘두른다 — 쿨다운만 돈다
    SW_EXPECT_NEAR( 1.0f, room.getBossHPFill(), kRoomTolerance );
    (void)room.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeInput() );

    (void)room.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeAttack() ); // 34 - 방어 4 = 30
    SW_EXPECT_NEAR( 0.4f, room.getBossHPFill(), kRoomTolerance );
    (void)room.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeAttack() ); // 쿨다운 0.28 초가 아직 남았다
    SW_EXPECT_NEAR( 0.4f, room.getBossHPFill(), kRoomTolerance );

    const sw::ActionCombatRoomFrameResult result = room.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeAttack() ); // 20 - 30 은 0 에서 멈춘다
    SW_EXPECT_NEAR( 0.0f, room.getBossHPFill(), kRoomTolerance );
    SW_EXPECT_EQUAL( 0, room.getAliveEnemyCount() );
    SW_EXPECT_TRUE( result._bClearedThisFrame == SW_TRUE );
    SW_EXPECT_TRUE( result._bBossDefeated == SW_TRUE );
    SW_EXPECT_TRUE( isCleared( room ) );
}

/** @brief [ActionCombatRoomTest] 공격 상자의 거리 · 크기는 룸 규칙에서 온다. 코드 상수였을 때는 데이터를 바꿔도 판정이 그대로였다(AC-02). */
SW_TEST_CASE( ActionCombatRoomTest, AttackBoxFollowsRules )
{
    RoomFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    sw::game::ScopedGameScope scopedScope( fixture._scope );

    sw::ActionCombatRoom room;
    room.setSettings( ActionCombatRoomTestUtil::makeSettings() );
    ActionCombatRoomTestUtil::startBossWith( room, kGrunt, sw::float2{ 2.0f, 0.0f } ); // 맞음 상자 1.5 ~ 2.5
    (void)room.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeAttack() ); // 0.4 ~ 1.3 은 닿지 않는다
    SW_EXPECT_NEAR( 1.0f, room.getBossHPFill(), kRoomTolerance );

    sw::ActionCombatRoomRules settings = ActionCombatRoomTestUtil::makeSettings();
    settings._attackReach              = 1.8f;
    room.setSettings( settings );
    (void)room.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeInput() ); // 쿨다운 0.28 초를 넘긴다
    (void)room.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeAttack() ); // 1.35 ~ 2.25 가 닿는다
    SW_EXPECT_NEAR( 0.4f, room.getBossHPFill(), kRoomTolerance );
}

/**
 * @brief [ActionCombatRoomTest] 위 · 아래 방향은 Y 축을 따라 상자를 놓고(아래가 +Y), 방어가 공격보다 커도 최소 1 은 들어간다
 */
SW_TEST_CASE( ActionCombatRoomTest, AttackDirectionsAndMinimumDamage )
{
    RoomFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    sw::game::ScopedGameScope scopedScope( fixture._scope );

    sw::ActionCombatRoom room;
    room.setSettings( ActionCombatRoomTestUtil::makeSettings() );
    sw::ActionCombatRoomRules settings = ActionCombatRoomTestUtil::makeSettings();
    settings._playerAttackDamage       = 1.0f;
    settings._attackCooldown           = sw::Duration::fromMilliseconds( 125 );
    room.setSettings( settings );
    ActionCombatRoomTestUtil::startBossWith( room, kGrunt, sw::float2{ 0.0f, 1.0f } );

    (void)room.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeAttack( sw::FacingDirection::Up ) );
    SW_EXPECT_NEAR( 1.0f, room.getBossHPFill(), kRoomTolerance );
    (void)room.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeAttack( sw::FacingDirection::Down ) ); // 방어 4 > 피해 1 이어도 1
    SW_EXPECT_NEAR( 49.0f / 50.0f, room.getBossHPFill(), kRoomTolerance );
}

/**
 * @brief [ActionCombatRoomTest] 클리어는 한 번만 알리고 홀은 보스 처치가 아니다. 클리어 전에는 게이지가 그대로고 비활성 룸은 아무 일도 없다
 */
SW_TEST_CASE( ActionCombatRoomTest, ClearReportsOnce )
{
    RoomFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    sw::game::ScopedGameScope scopedScope( fixture._scope );

    sw::ActionCombatRoom idle;
    SW_EXPECT_FALSE( idle.isActive() );
    const sw::ActionCombatRoomFrameResult idleResult = idle.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeAttack() );
    SW_EXPECT_TRUE( idleResult._bClearedThisFrame == SW_FALSE );
    SW_EXPECT_NEAR( 0.0f, idle.getBossHPFill(), kRoomTolerance );

    sw::ActionCombatRoom room;
    room.setSettings( ActionCombatRoomTestUtil::makeSettings() );
    ActionCombatRoomTestUtil::startHallWith( room, kGunner, sw::float2{ 1.0f, 0.0f } );
    SW_EXPECT_TRUE( room.getType() == sw::ActionCombatRoomType::Hall );
    SW_EXPECT_NEAR( 0.0f, room.getBossHPFill(), kRoomTolerance ); // 보스 룸이 아니다
    const sw::ActionCombatRoomFrameResult cleared = room.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeAttack() );
    SW_EXPECT_TRUE( cleared._bClearedThisFrame == SW_TRUE );
    SW_EXPECT_TRUE( cleared._bBossDefeated == SW_FALSE );
    const sw::ActionCombatRoomFrameResult after = room.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeInput() );
    SW_EXPECT_TRUE( after._bClearedThisFrame == SW_FALSE );
}

/**
 * @brief [ActionCombatRoomTest] 결함: 배치가 비었거나 카탈로그에 없는 종뿐인 보스 룸이 다음 프레임에 "보스 처치" 를 알렸다. 비어서 끝나도 처치는 아니다
 */
SW_TEST_CASE( ActionCombatRoomTest, EmptyBossRoomIsNotABossKill )
{
    SW_EXPECT_LOG( "Action.RoomLayoutNoSpawns" );
    SW_EXPECT_LOG( "Action.RoomMonsterNotInCatalog" );
    RoomFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    sw::game::ScopedGameScope scopedScope( fixture._scope );

    sw::ActionCombatRoom empty;
    empty.startBoss();
    SW_EXPECT_TRUE( empty.isActive() );
    const sw::ActionCombatRoomFrameResult emptyResult = empty.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeInput() );
    SW_EXPECT_TRUE( emptyResult._bClearedThisFrame == SW_TRUE );
    SW_EXPECT_TRUE( emptyResult._bBossDefeated == SW_FALSE );

    sw::ActionCombatRoom unknown;
    ActionCombatRoomTestUtil::startBossWith( unknown, sw::hashed_string( "ghost" ), sw::float2{} );
    SW_EXPECT_EQUAL( 0, unknown.getAliveEnemyCount() );
    const sw::ActionCombatRoomFrameResult unknownResult = unknown.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeInput() );
    SW_EXPECT_TRUE( unknownResult._bBossDefeated == SW_FALSE );
}

/**
 * @brief [ActionCombatRoomTest] 카탈로그 서비스가 없으면 적을 세우지 않고 오류를 남긴다(코드 폴백이 없다). 그런 상태 바이트도 읽지 않는다
 */
SW_TEST_CASE( ActionCombatRoomTest, MissingCatalogServiceSpawnsNothing )
{
    SW_EXPECT_LOG( "ActionCombatRoom.MonsterNoMonsterCatalogRegistered" );
    sw::Archive written;
    {
        RoomFixture fixture;
        SW_REQUIRE_TRUE( fixture.setUp() );
        sw::game::ScopedGameScope scopedScope( fixture._scope );
        sw::ActionCombatRoom      source;
        ActionCombatRoomTestUtil::startHallWith( source, kGrunt, sw::float2{ 1.0f, 0.0f } );
        source.writeState( written );
    }
    sw::ActionCombatRoom room;
    room.setSettings( ActionCombatRoomTestUtil::makeSettings() );
    ActionCombatRoomTestUtil::startHallWith( room, kGrunt, sw::float2{ 1.0f, 0.0f } );
    SW_EXPECT_EQUAL( 0, room.getAliveEnemyCount() );

    sw::Archive reading( written.getData(), written.getSize() );
    SW_EXPECT_FALSE( room.readState( reading ) );
    SW_EXPECT_EQUAL( 0, room.getAliveEnemyCount() );
}

/**
 * @brief [ActionCombatRoomTest] 닿으면 공격력만큼 피해를 주고, 무적이 끝날 때까지 다시 맞지 않는다
 */
SW_TEST_CASE( ActionCombatRoomTest, ContactDamageRespectsInvulnerability )
{
    RoomFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    sw::game::ScopedGameScope scopedScope( fixture._scope );
    sw::ActionCombatRoom      room;
    room.setSettings( ActionCombatRoomTestUtil::makeSettings() );
    ActionCombatRoomTestUtil::startHallWith( room, kGrunt, sw::float2{ 0.0f, 0.0f } );
    const sw::ActionCombatRoomFrameInput input = ActionCombatRoomTestUtil::makeInput();

    SW_EXPECT_EQUAL( 7, room.update( sw::GameSeconds{ kRoomStep }, input )._damageToPlayer );
    SW_EXPECT_TRUE( room.isPlayerInvulnerable() );
    SW_EXPECT_EQUAL( 0, room.update( sw::GameSeconds{ kRoomStep }, input )._damageToPlayer ); // 0.45 남음
    SW_EXPECT_EQUAL( 0, room.update( sw::GameSeconds{ kRoomStep }, input )._damageToPlayer ); // 0.2 남음
    SW_EXPECT_EQUAL( 7, room.update( sw::GameSeconds{ kRoomStep }, input )._damageToPlayer ); // 끝났다

    // 닿지 않으면 맞지 않는다: 적 상자 끝 0.5 와 몸 끝 0.28 사이가 벌어진 곳.
    sw::ActionCombatRoom apart;
    ActionCombatRoomTestUtil::startHallWith( apart, kGrunt, sw::float2{ 0.79f, 0.0f } );
    SW_EXPECT_EQUAL( 0, apart.update( sw::GameSeconds{ kRoomStep }, input )._damageToPlayer );
}

/**
 * @brief [ActionCombatRoomTest] 대시는 쿨다운 동안 다시 안 나가고, 잠깐 무적을 주되 맞아서 얻은 더 긴 무적을 줄이지 않는다. 게이지는 쿨다운을 따른다
 */
SW_TEST_CASE( ActionCombatRoomTest, DashGrantsInvulnerabilityWithoutShorteningIt )
{
    RoomFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    sw::game::ScopedGameScope scopedScope( fixture._scope );

    sw::ActionCombatRoomRules settings = ActionCombatRoomTestUtil::makeSettings();
    settings._dashCooldown             = sw::Duration::fromSeconds( 1 );
    settings._dashInvulnerable         = sw::Duration::fromMilliseconds( 500 );
    settings._hitInvulnerable          = sw::Duration::fromMilliseconds( 1500 );
    sw::ActionCombatRoom room;
    room.setSettings( ActionCombatRoomTestUtil::makeSettings() );
    room.setSettings( settings );
    ActionCombatRoomTestUtil::startHallWith( room, kGrunt, sw::float2{ 0.0f, 0.0f } );
    const sw::ActionCombatRoomFrameInput idle = ActionCombatRoomTestUtil::makeInput();
    const sw::ActionCombatRoomFrameInput dash = ActionCombatRoomTestUtil::makeInput( sw::float2{ 0.0f, 0.0f }, sw::FacingDirection::Right, false, true );
    SW_EXPECT_NEAR( 1.0f, room.getDashFill(), kRoomTolerance );

    sw::ActionCombatRoomFrameResult result = room.update( sw::GameSeconds{ kRoomStep }, dash ); // 대시한 프레임에는 맞지 않는다
    SW_EXPECT_TRUE( result._bDashStarted == SW_TRUE );
    SW_EXPECT_EQUAL( 0, result._damageToPlayer );
    SW_EXPECT_NEAR( 0.0f, room.getDashFill(), kRoomTolerance );
    result = room.update( sw::GameSeconds{ kRoomStep }, dash ); // 쿨다운 중
    SW_EXPECT_TRUE( result._bDashStarted == SW_FALSE );
    SW_EXPECT_NEAR( 0.25f, room.getDashFill(), kRoomTolerance );

    SW_EXPECT_EQUAL( 7, room.update( sw::GameSeconds{ kRoomStep }, idle )._damageToPlayer ); // 대시 무적 0.5 초 끝, 맞아서 1.5 초 무적
    SW_EXPECT_EQUAL( 0, room.update( sw::GameSeconds{ kRoomStep }, idle )._damageToPlayer ); // 1.25 남음, 대시 쿨다운 0.25 남음
    SW_EXPECT_EQUAL( 0, room.update( sw::GameSeconds{ kRoomStep }, idle )._damageToPlayer ); // 1.0 남음, 쿨다운 끝
    result = room.update( sw::GameSeconds{ kRoomStep }, dash );                              // 0.75 남음에 대시 0.5 — 줄지 않는다
    SW_EXPECT_TRUE( result._bDashStarted == SW_TRUE );
    SW_EXPECT_EQUAL( 0, room.update( sw::GameSeconds{ kRoomStep }, idle )._damageToPlayer ); // 0.5
    SW_EXPECT_EQUAL( 0, room.update( sw::GameSeconds{ kRoomStep }, idle )._damageToPlayer ); // 0.25
    SW_EXPECT_EQUAL( 7, room.update( sw::GameSeconds{ kRoomStep }, idle )._damageToPlayer ); // 0

    settings._dashCooldown = sw::Duration::zero(); // 분모 0 이어도 게이지는 가득이다
    sw::ActionCombatRoom noCooldown;
    noCooldown.setSettings( settings );
    SW_EXPECT_NEAR( 1.0f, noCooldown.getDashFill(), kRoomTolerance );
}

/**
 * @brief [ActionCombatRoomTest] 맞은 적은 `invincibility` 초 동안 다음 공격이 닿지 않는다(쿨다운이 끝난 두 번째 공격도 막힌다). 무적이 끝나면 다시 들어간다
 */
SW_TEST_CASE( ActionCombatRoomTest, HitMonsterIsInvincibleForItsInvincibilityTime )
{
    RoomFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    sw::game::ScopedGameScope scopedScope( fixture._scope );
    sw::ActionCombatRoom      room;
    room.setSettings( ActionCombatRoomTestUtil::makeSettings() );
    ActionCombatRoomTestUtil::startBossWith( room, kHeavy, sw::float2{ 1.0f, 0.0f } );

    (void)room.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeAttack() ); // 34 — 무적 1 초가 걸린다
    SW_EXPECT_NEAR( 0.66f, room.getBossHPFill(), kRoomTolerance );
    (void)room.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeInput() );
    (void)room.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeAttack() ); // 쿨다운은 끝났지만 무적이 0.5 초 남았다
    SW_EXPECT_NEAR( 0.66f, room.getBossHPFill(), kRoomTolerance );
    (void)room.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeInput() );
    (void)room.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeAttack() ); // 무적이 끝났다
    SW_EXPECT_NEAR( 0.32f, room.getBossHPFill(), kRoomTolerance );
}

/**
 * @brief [ActionCombatRoomTest] 입력이 이번 공격의 피해를 정하면(`_attackDamage`) 룸 규칙의 피해 대신 그 값이 들어가고, 공격이 나간 뒤 쿨다운이 흐르는 걸음만 `isAttackReadyAfter` 가 참이다
 */
SW_TEST_CASE( ActionCombatRoomTest, AttackDamageFromInputReplacesRuleDamage )
{
    RoomFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    sw::game::ScopedGameScope scopedScope( fixture._scope );
    sw::ActionCombatRoom      room;
    room.setSettings( ActionCombatRoomTestUtil::makeSettings() );
    ActionCombatRoomTestUtil::startBossWith( room, kHeavy, sw::float2{ 1.0f, 0.0f } );

    sw::ActionCombatRoomFrameInput attack = ActionCombatRoomTestUtil::makeAttack();
    attack._attackDamage                  = 10.0f;
    (void)room.update( sw::GameSeconds{ kRoomStep }, attack );
    SW_EXPECT_NEAR( 0.9f, room.getBossHPFill(), kRoomTolerance ); // 규칙 피해 34 면 0.66
    SW_EXPECT_FALSE( room.isAttackReadyAfter( sw::GameSeconds{ 0.0f } ) );
    SW_EXPECT_TRUE( room.isAttackReadyAfter( sw::GameSeconds{ 100.0f } ) );
}

/**
 * @brief [ActionCombatRoomTest] 행동 유형이 사격수(`RangedShooter`)인 적은 속도가 있어도 제자리에서 쏘고, 그 밖의 유형은 플레이어 쪽으로 다가온다
 */
SW_TEST_CASE( ActionCombatRoomTest, RangedShooterHoldsItsGround )
{
    RoomFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    sw::game::ScopedGameScope scopedScope( fixture._scope );
    sw::ActionCombatRoom      room;
    room.setSettings( ActionCombatRoomTestUtil::makeSettings() );
    ActionCombatRoomTestUtil::startHallWith( room, kShooter, sw::float2{ 2.0f, 0.0f } );
    const sw::ActionCombatRoomFrameInput input = ActionCombatRoomTestUtil::makeInput();
    for ( int32 frame = 0; frame < 20; ++frame )
    {
        SW_EXPECT_EQUAL( 0, room.update( sw::GameSeconds{ kRoomStep }, input )._damageToPlayer ); // 걷는 적(위의 walker)이면 9 걸음 안에 닿는다
    }
}

/**
 * @brief [ActionCombatRoomTest] 적은 플레이어 쪽으로 걸어와 닿는다. 결함: 음수 시간이 적을 거꾸로 움직였다 — 음수 시간은 아무 일도 하지 않는다
 */
SW_TEST_CASE( ActionCombatRoomTest, WalkersApproachAndNegativeTimeIsIgnored )
{
    RoomFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    sw::game::ScopedGameScope scopedScope( fixture._scope );
    sw::ActionCombatRoom      room;
    room.setSettings( ActionCombatRoomTestUtil::makeSettings() );
    ActionCombatRoomTestUtil::startHallWith( room, kWalker, sw::float2{ 5.0f, 0.0f } );
    const sw::ActionCombatRoomFrameInput input = ActionCombatRoomTestUtil::makeInput();

    // 정의대로면 프레임마다 0.5 씩 다가와 상자 끝이 몸에 닿는 x <= 0.78 은 9 번째 프레임이다.
    for ( int32 frame = 0; frame < 100; ++frame )
    {
        (void)room.update( sw::GameSeconds{ -1.0f }, input );
    }
    for ( int32 frame = 0; frame < 8; ++frame )
    {
        SW_EXPECT_EQUAL( 0, room.update( sw::GameSeconds{ kRoomStep }, input )._damageToPlayer );
    }
    SW_EXPECT_EQUAL( 7, room.update( sw::GameSeconds{ kRoomStep }, input )._damageToPlayer );

    // 플레이어 바로 위에 선 적의 방향은 0 이라 움직이지도 깨지지도 않는다.
    sw::ActionCombatRoom onTop;
    ActionCombatRoomTestUtil::startHallWith( onTop, kWalker, sw::float2{ 0.0f, 0.0f } );
    SW_EXPECT_EQUAL( 7, onTop.update( sw::GameSeconds{ kRoomStep }, input )._damageToPlayer );
    SW_EXPECT_EQUAL( 1, onTop.getAliveEnemyCount() );
}

/**
 * @brief [ActionCombatRoomTest] 쏘는 종만 쏘고, 첫 발은 지연 뒤, 그다음은 간격마다 한 번(탄 수와 상관없이 한 번으로 센다)이다
 */
SW_TEST_CASE( ActionCombatRoomTest, VolleysFollowDelayAndCoolTime )
{
    RoomFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    sw::game::ScopedGameScope scopedScope( fixture._scope );
    sw::ActionCombatRoom      room;
    room.setSettings( ActionCombatRoomTestUtil::makeSettings() );
    ActionCombatRoomTestUtil::startHallWith( room, kGunner, sw::float2{ 20.0f, 0.0f } ); // 탄이 닿지 않는 거리
    const sw::ActionCombatRoomFrameInput input = ActionCombatRoomTestUtil::makeInput();

    SW_EXPECT_EQUAL( 0, room.update( sw::GameSeconds{ kRoomStep }, input )._enemyVolleyCount ); // 0.25
    SW_EXPECT_EQUAL( 1, room.update( sw::GameSeconds{ kRoomStep }, input )._enemyVolleyCount ); // 0.5 — 첫 발
    for ( int32 frame = 0; frame < 3; ++frame )
    {
        SW_EXPECT_EQUAL( 0, room.update( sw::GameSeconds{ kRoomStep }, input )._enemyVolleyCount );
    }
    SW_EXPECT_EQUAL( 1, room.update( sw::GameSeconds{ kRoomStep }, input )._enemyVolleyCount ); // 1 초 뒤

    sw::ActionCombatRoom melee;
    ActionCombatRoomTestUtil::startHallWith( melee, kGrunt, sw::float2{ 20.0f, 0.0f } );
    for ( int32 frame = 0; frame < 8; ++frame )
    {
        SW_EXPECT_EQUAL( 0, melee.update( sw::GameSeconds{ kRoomStep }, input )._enemyVolleyCount );
    }
}

/**
 * @brief [ActionCombatRoomTest] 탄은 겨눈 쪽으로 날아 맞으면 정의의 피해를 주고 사라지며, 수명 안에 못 닿으면 피해가 없다
 */
SW_TEST_CASE( ActionCombatRoomTest, ProjectilesHitOrExpire )
{
    RoomFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    sw::game::ScopedGameScope            scopedScope( fixture._scope );
    const sw::ActionCombatRoomFrameInput input = ActionCombatRoomTestUtil::makeInput();

    // x = 1.5 에서 쏜 탄(속도 2)은 쏜 프레임에 1.0, 다음 프레임에 0.5 로, 그 상자 끝 0.25 가 몸 끝 0.28 안이다.
    sw::ActionCombatRoom near_;
    near_.setSettings( ActionCombatRoomTestUtil::makeSettings() ); // 맞은 뒤 무적 시간은 설정 칸이다
    ActionCombatRoomTestUtil::startHallWith( near_, kGunner, sw::float2{ 1.5f, 0.0f } );
    SW_EXPECT_EQUAL( 0, near_.update( sw::GameSeconds{ kRoomStep }, input )._damageToPlayer );
    SW_EXPECT_EQUAL( 0, near_.update( sw::GameSeconds{ kRoomStep }, input )._damageToPlayer ); // 쏜 프레임
    SW_EXPECT_EQUAL( 9, near_.update( sw::GameSeconds{ kRoomStep }, input )._damageToPlayer );
    SW_EXPECT_TRUE( near_.isPlayerInvulnerable() );

    // x = 4 에서는 수명 1 초에 2 만큼만 날아 사라진다(다음 탄도 같다).
    sw::ActionCombatRoom distant;
    distant.setSettings( ActionCombatRoomTestUtil::makeSettings() );
    ActionCombatRoomTestUtil::startHallWith( distant, kGunner, sw::float2{ 4.0f, 0.0f } );
    for ( int32 frame = 0; frame < 16; ++frame )
    {
        SW_EXPECT_EQUAL( 0, distant.update( sw::GameSeconds{ kRoomStep }, input )._damageToPlayer );
    }
}

/**
 * @brief [ActionCombatRoomTest] 결함: 탄의 끝 자리만 봐, 한 걸음에 몸을 지나친 빠른 탄이 맞지 않았다. 지난 길이 몸에 닿으면 맞고, 비켜 간 길은 맞지 않는다
 */
SW_TEST_CASE( ActionCombatRoomTest, FastProjectileHitsTheBodyItPassed )
{
    RoomFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    sw::game::ScopedGameScope scopedScope( fixture._scope );

    // x = 3 에서 쏜 탄은 한 걸음에 10 을 날아 몸(x = 0)을 지나 -7 에 선다.
    sw::ActionCombatRoom hit;
    hit.setSettings( ActionCombatRoomTestUtil::makeSettings() );
    ActionCombatRoomTestUtil::startHallWith( hit, sw::hashed_string( "sniper" ), sw::float2{ 3.0f, 0.0f } );
    SW_EXPECT_EQUAL( 9, hit.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeInput() )._damageToPlayer );
    SW_EXPECT_TRUE( hit.getProjectiles().empty() );

    // 사거리 4 인 탄은 몸을 지나 -1 에서 그 걸음에 끝나 사라진다. 끝나기 전에 지난 몸은 맞는다.
    sw::ActionCombatRoom spent;
    spent.setSettings( ActionCombatRoomTestUtil::makeSettings() );
    ActionCombatRoomTestUtil::startHallWith( spent, sw::hashed_string( "marksman" ), sw::float2{ 3.0f, 0.0f } );
    SW_EXPECT_EQUAL( 9, spent.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeInput() )._damageToPlayer );
    SW_EXPECT_TRUE( spent.getProjectiles().empty() );

    // 다음 걸음의 길(-7 → -17) 옆에 비켜 선 몸은 맞지 않고, 그 길 위에 선 몸은 맞는다.
    const sw::float2 spots[] = {
        sw::float2{-12.0f, 1.0f},
        sw::float2{-12.0f, 0.0f}
    };
    const int32 expectedArray[] = { 0, 9 };
    for ( int32 caseIndex = 0; caseIndex < 2; ++caseIndex )
    {
        sw::ActionCombatRoom room;
        room.setSettings( ActionCombatRoomTestUtil::makeSettings() );
        ActionCombatRoomTestUtil::startHallWith( room, sw::hashed_string( "sniper" ), sw::float2{ 3.0f, 0.0f } );
        const sw::ActionCombatRoomFrameInput dash = ActionCombatRoomTestUtil::makeInput( sw::float2{ 0.0f, 0.0f }, sw::FacingDirection::Right, false, true );
        SW_EXPECT_EQUAL( 0, room.update( sw::GameSeconds{ kRoomStep }, dash )._damageToPlayer ); // 무적으로 흘린다
        SW_EXPECT_EQUAL( expectedArray[caseIndex], room.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeInput( spots[caseIndex] ) )._damageToPlayer );
    }
}

/**
 * @brief [ActionCombatRoomTest] 결함: 허공을 갈라도 무기가 닳았다. `willAttackHit` 는 이 걸음의 공격이 적에게 닿을 때만 참이다(빗나감 · 쿨다운 · 맞은 뒤 무적 · 누르지 않음은 거짓)
 */
SW_TEST_CASE( ActionCombatRoomTest, WillAttackHitMatchesTheUpdate )
{
    RoomFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    sw::game::ScopedGameScope scopedScope( fixture._scope );
    sw::ActionCombatRoom      room;
    const sw::GameSeconds     step{ kRoomStep };
    room.setSettings( ActionCombatRoomTestUtil::makeSettings() );
    SW_EXPECT_FALSE( room.willAttackHit( step, ActionCombatRoomTestUtil::makeAttack() ) ); // 비활성 룸
    ActionCombatRoomTestUtil::startBossWith( room, kHeavy, sw::float2{ 1.0f, 0.0f } );
    SW_EXPECT_FALSE( room.willAttackHit( step, ActionCombatRoomTestUtil::makeInput() ) );
    SW_EXPECT_FALSE( room.willAttackHit( step, ActionCombatRoomTestUtil::makeAttack( sw::FacingDirection::Left ) ) );
    // 맞음 · 쿨다운 0.28 초 · 무적 1 초를 지나는 동안 예고와 결과가 같다.
    int32 hitCount = 0;
    for ( int32 frame = 0; frame < 12; ++frame )
    {
        const bool bExpected = room.willAttackHit( step, ActionCombatRoomTestUtil::makeAttack() );
        const bool bHit      = room.update( step, ActionCombatRoomTestUtil::makeAttack() )._hitCount > 0;
        SW_EXPECT_EQUAL( bExpected, bHit );
        hitCount += bHit ? 1 : 0;
    }
    SW_EXPECT_TRUE( 1 < hitCount && hitCount < 6 );
}

/**
 * @brief [ActionCombatRoomTest] 각도 π/2 인 탄은 겨눈 방향 (x, y) 를 (−y, x) 로 돌린 쪽으로 난다
 */
SW_TEST_CASE( ActionCombatRoomTest, ShotAngleRotatesTheAim )
{
    RoomFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    sw::game::ScopedGameScope scopedScope( fixture._scope );

    // 적 (0, 1.5), 플레이어 (0, 0): 겨눈 방향 (0, −1), 돌리면 (1, 0). 탄은 x = 0.5 → 1.0 으로 간다.
    const sw::float2 spots[] = {
        sw::float2{ 1.0f, 1.5f},
        sw::float2{-1.0f, 1.5f}
    };
    const int32 expectedArray[] = { 9, 0 };
    for ( int32 caseIndex = 0; caseIndex < 2; ++caseIndex )
    {
        sw::ActionCombatRoom room;
        room.setSettings( ActionCombatRoomTestUtil::makeSettings() );
        ActionCombatRoomTestUtil::startHallWith( room, kSideGunner, sw::float2{ 0.0f, 1.5f } );
        SW_EXPECT_EQUAL( 1, room.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeInput() )._enemyVolleyCount );
        const sw::ActionCombatRoomFrameInput moved = ActionCombatRoomTestUtil::makeInput( spots[caseIndex] );
        SW_EXPECT_EQUAL( expectedArray[caseIndex], room.update( sw::GameSeconds{ kRoomStep }, moved )._damageToPlayer );
    }
}

/**
 * @brief [ActionCombatRoomTest] 사격 줄의 탄은 탄 카탈로그(게임 서비스)에서 찾는다. 없는 탄 · 수명도 사거리도 없는 탄(벽 없는 방에 영원히 남는다)을 쏘는 종과, 탄 카탈로그가 없을 때 쏘는 종은 세우지 않는다
 */
SW_TEST_CASE( ActionCombatRoomTest, ShotsResolveFromTheProjectileCatalog )
{
    SW_EXPECT_LOG( "ActionCombatRoom.ShotProjectileUnusable" );
    SW_EXPECT_LOG( "ActionCombatRoom.ShooterNoProjectileCatalog" );
    {
        RoomFixture fixture;
        SW_REQUIRE_TRUE( fixture.setUp() );
        sw::game::ScopedGameScope scopedScope( fixture._scope );
        sw::ActionCombatRoom      ghost;
        ActionCombatRoomTestUtil::startHallWith( ghost, sw::hashed_string( "ghostShot" ), sw::float2{ 5.0f, 0.0f } );
        SW_EXPECT_EQUAL( 0, ghost.getAliveEnemyCount() );
        sw::ActionCombatRoom forever;
        ActionCombatRoomTestUtil::startHallWith( forever, sw::hashed_string( "forever" ), sw::float2{ 5.0f, 0.0f } );
        SW_EXPECT_EQUAL( 0, forever.getAliveEnemyCount() );
    }

    sw::MonsterCatalog monsters;
    SW_REQUIRE_TRUE( monsters.loadFromDetachedText( kRoomMonsterXML, "ActionCombatRoomTest" ) );
    sw::SubsystemCollection scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed<sw::MonsterCatalog>( &monsters ) );
    sw::game::ScopedGameScope scopedScope( scope );
    sw::ActionCombatRoom      room;
    room.setSettings( ActionCombatRoomTestUtil::makeSettings() );
    ActionCombatRoomTestUtil::startHallWith( room, kGunner, sw::float2{ 5.0f, 0.0f } );
    SW_EXPECT_EQUAL( 0, room.getAliveEnemyCount() );
    ActionCombatRoomTestUtil::startHallWith( room, kGrunt, sw::float2{ 5.0f, 0.0f } ); // 쏘지 않는 종은 탄 카탈로그가 없어도 선다
    SW_EXPECT_EQUAL( 1, room.getAliveEnemyCount() );
}

/**
 * @brief [ActionCombatRoomTest] 결함: 클리어한 뒤에도 날아오던 탄이 플레이어를 때려, 이긴 방에서 질 수 있었다. 클리어하면 탄이 사라진다
 */
SW_TEST_CASE( ActionCombatRoomTest, ClearRemovesRemainingProjectiles )
{
    RoomFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    sw::game::ScopedGameScope scopedScope( fixture._scope );
    sw::ActionCombatRoom      room;
    room.setSettings( ActionCombatRoomTestUtil::makeSettings() );
    ActionCombatRoomTestUtil::startHallWith( room, kSlowGunner, sw::float2{ 1.0f, 0.0f } );

    SW_REQUIRE_TRUE( room.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeInput() )._enemyVolleyCount == 1 );        // 탄은 x = 0.75
    const sw::ActionCombatRoomFrameResult cleared = room.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeAttack() ); // 쏜 적을 쓰러뜨렸다, 탄은 x = 0.5
    SW_EXPECT_TRUE( cleared._bClearedThisFrame == SW_TRUE );
    for ( int32 frame = 0; frame < 8; ++frame )
    {
        SW_EXPECT_EQUAL( 0, room.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeInput() )._damageToPlayer ); // 지우지 않으면 다음 프레임에 맞는다
    }
}

/**
 * @brief [ActionCombatRoomTest] 전투 시작은 게이트를 닫고, 클리어는 클리어 알림 뒤 게이트를 열며, 패배는 패배 알림 뒤 게이트를 열고 룸을 비운다. 위치 정보가 실린다
 */
SW_TEST_CASE( ActionCombatRoomTest, EventsFollowTheFight )
{
    RoomFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    sw::EventDispatcherSubsystem dispatcher;
    SW_REQUIRE_TRUE( fixture._scope.registerBorrowed<sw::EventDispatcherSubsystem>( &dispatcher ) );
    sw::game::ScopedGameScope scopedScope( fixture._scope );

    sw::vector<sw::string> logs;
    sw::string             lastZone;
    sw::string             lastMap;
    sw::string             lastReturn;
    uint8                  bLastBoss = SW_FALSE;

    const sw::Subscription gateSubscription   = dispatcher.subscribe<sw::ClearGateStateChangedEvent>( sw::GameEventUtil::getChannel(), [&]( const sw::ClearGateStateChangedEvent& event )
    {
        logs.push_back( event._bLocked == SW_TRUE ? "locked" : "open" );
        lastZone = event._zoneID;
    } );
    const sw::Subscription clearSubscription  = dispatcher.subscribe<sw::RoomClearedEvent>( sw::GameEventUtil::getChannel(), [&]( const sw::RoomClearedEvent& event )
    {
        logs.push_back( "cleared" );
        lastMap   = event._mapPath;
        bLastBoss = event._bBossDefeated;
    } );
    const sw::Subscription defeatSubscription = dispatcher.subscribe<sw::PlayerDefeatedInRoomEvent>( sw::GameEventUtil::getChannel(), [&]( const sw::PlayerDefeatedInRoomEvent& event )
    {
        logs.push_back( "defeated" );
        lastReturn = event._returnMapPath;
    } );

    sw::ActionCombatRoomSite site;
    site._mapPath       = "map/boss";
    site._zoneID        = "zone1";
    site._returnMapPath = "map/field";
    sw::ActionCombatRoom room;
    room.setSettings( ActionCombatRoomTestUtil::makeSettings() );
    room.setSite( site );
    room.onPlayerDefeated(); // 비활성이면 아무 일도 없다
    SW_EXPECT_TRUE( logs.empty() );

    ActionCombatRoomTestUtil::startBossWith( room, kGunner, sw::float2{ 1.0f, 0.0f } );
    SW_REQUIRE_EQUAL( size_t( 1 ), logs.size() );
    SW_EXPECT_EQUAL( sw::string( "locked" ), logs[0] );
    SW_EXPECT_EQUAL( sw::string( "zone1" ), lastZone );

    (void)room.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeAttack() );
    SW_REQUIRE_EQUAL( size_t( 3 ), logs.size() );
    SW_EXPECT_EQUAL( sw::string( "cleared" ), logs[1] );
    SW_EXPECT_EQUAL( sw::string( "open" ), logs[2] );
    SW_EXPECT_EQUAL( sw::string( "map/boss" ), lastMap );
    SW_EXPECT_TRUE( bLastBoss == SW_TRUE );

    logs.clear();
    ActionCombatRoomTestUtil::startHallWith( room, kGrunt, sw::float2{ 1.0f, 0.0f } );
    room.onPlayerDefeated();
    SW_REQUIRE_EQUAL( size_t( 3 ), logs.size() );
    SW_EXPECT_EQUAL( sw::string( "defeated" ), logs[1] );
    SW_EXPECT_EQUAL( sw::string( "open" ), logs[2] );
    SW_EXPECT_EQUAL( sw::string( "map/field" ), lastReturn );
    SW_EXPECT_FALSE( room.isActive() );
    SW_EXPECT_EQUAL( 0, room.getAliveEnemyCount() );
    SW_EXPECT_EQUAL( sw::string( "zone1" ), room.getSite()._zoneID ); // 비워도 위치 · 설정 · 배치는 남는다
    SW_EXPECT_EQUAL( size_t( 1 ), getLayout( room )._hallSpawns.size() );
}

/**
 * @brief [ActionCombatRoomTest] 쓰고 읽은 룸은 체력 · 공격 쿨다운 · 날아가는 탄까지 이어져 원본과 같이 굴러가고, 읽기는 룸 이벤트를 내지 않는다
 */
SW_TEST_CASE( ActionCombatRoomTest, StateRoundTripResumes )
{
    RoomFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    sw::EventDispatcherSubsystem dispatcher;
    SW_REQUIRE_TRUE( fixture._scope.registerBorrowed<sw::EventDispatcherSubsystem>( &dispatcher ) );
    sw::game::ScopedGameScope scopedScope( fixture._scope );

    int32                  gateCount        = 0;
    const sw::Subscription gateSubscription = dispatcher.subscribe<sw::ClearGateStateChangedEvent>( sw::GameEventUtil::getChannel(), [&gateCount]( const sw::ClearGateStateChangedEvent& ) { ++gateCount; } );

    sw::ActionCombatRoom original;
    ActionCombatRoomTestUtil::startBossWith( original, kGunner, sw::float2{ 1.5f, 0.0f } );
    const sw::ActionCombatRoomFrameInput input = ActionCombatRoomTestUtil::makeInput();
    (void)original.update( sw::GameSeconds{ kRoomStep }, input );
    (void)original.update( sw::GameSeconds{ kRoomStep }, input ); // 탄이 x = 1.0 에 있다

    sw::Archive written;
    original.writeState( written );
    const int32 gateCountBefore = gateCount;

    sw::ActionCombatRoom restored;
    sw::Archive          reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( gateCountBefore, gateCount );
    SW_EXPECT_TRUE( restored.getType() == sw::ActionCombatRoomType::Boss );
    SW_EXPECT_EQUAL( 1, restored.getAliveEnemyCount() );
    SW_EXPECT_NEAR( 1.0f, restored.getBossHPFill(), kRoomTolerance );

    for ( int32 frame = 0; frame < 6; ++frame )
    {
        const sw::ActionCombatRoomFrameResult expected = original.update( sw::GameSeconds{ kRoomStep }, input );
        const sw::ActionCombatRoomFrameResult actual   = restored.update( sw::GameSeconds{ kRoomStep }, input );
        SW_EXPECT_EQUAL( expected._damageToPlayer, actual._damageToPlayer );
        SW_EXPECT_EQUAL( expected._enemyVolleyCount, actual._enemyVolleyCount );
        SW_EXPECT_TRUE( original.isPlayerInvulnerable() == restored.isPlayerInvulnerable() );
    }
}

/**
 * @brief [ActionCombatRoomTest] 결함: NaN · 음수 · 최대를 넘는 체력, NaN 위치, 음수 피해 탄을 받아들였다(NaN 체력은 죽지 않는 적이 된다). 범위 밖 인덱스 · 종류 · 표시 · 잘린 바이트와 함께 거절하고 룸을 그대로 둔다
 */
SW_TEST_CASE( ActionCombatRoomTest, ReadRejectsBrokenBytes )
{
    RoomFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    sw::game::ScopedGameScope scopedScope( fixture._scope );

    sw::ActionCombatRoom source;
    ActionCombatRoomTestUtil::startHallWith( source, kGunner, sw::float2{ 20.0f, 0.0f } );
    (void)source.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeInput() );
    (void)source.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeInput() ); // 탄 하나가 난다
    sw::Archive written;
    source.writeState( written );
    const size_t size = static_cast<size_t>( written.getSize() );

    // 리플렉션 머리 뒤 종류(열거는 int64, 8), 적 수(4)와 적 하나, 탄, 쿨다운 셋(12), 클리어(1). 다음이 손 본문의 종 수(4), 이름 길이(4) + "gunner"(6).
    // 적: 위치(8) 체력(4) 사격(4) 무적(4) 붙잡힘(4) 종 인덱스(2) 생존 · 휴면 깃발(1). 탄은 공통 발사체의 바이트다: 다음 id(4) 수(4), 끝 탄 한 줄(이름 "bolt" 4 글자 + 칸 자리는 탄 끝에서 센 `StateOffsetFromEnd`).
    using ProjectileAt             = sw::ProjectileSimulation::StateOffsetFromEnd;
    const size_t     typeAt        = sw::StateIO::kReflectedHeaderBytes;
    const size_t     kCombatantAt  = typeAt + sizeof( int64 ) + 4;
    constexpr size_t kProjectile   = ProjectileAt::kNameLength + 4;
    const size_t     projectileEnd = kCombatantAt + 27 + 4 + 4 + kProjectile;
    const size_t     clearedAt     = projectileEnd + 12;
    SW_REQUIRE_EQUAL( clearedAt + 1 + 4 + 4 + 6, size );

    sw::ActionCombatRoom target;
    const auto           expectRejected = [&]( size_t offset, auto value )
    {
        sw::vector<uint8> byteList( written.getData(), written.getData() + size );
        sw::Memory::copy( byteList.data() + offset, &value, sizeof( value ) );
        sw::Archive reading( byteList.data(), byteList.size() );
        SW_EXPECT_FALSE( target.readState( reading ) );
        SW_EXPECT_FALSE( target.isActive() );
    };
    const float32 nan      = std::numeric_limits<float32>::quiet_NaN();
    const float32 infinity = std::numeric_limits<float32>::infinity();
    expectRejected( typeAt, static_cast<int64>( 9 ) );                               // 종류
    expectRejected( clearedAt, static_cast<uint8>( 2 ) );                            // 클리어 표시
    expectRejected( kCombatantAt, nan );                                             // 위치
    expectRejected( kCombatantAt + 4, infinity );                                    // 위치
    expectRejected( kCombatantAt + 8, nan );                                         // 체력
    expectRejected( kCombatantAt + 8, -1.0f );                                       // 체력
    expectRejected( kCombatantAt + 8, 11.0f );                                       // 최대 10 초과
    expectRejected( kCombatantAt + 24, static_cast<uint16>( 1 ) );                   // 종 인덱스 범위 밖
    expectRejected( kCombatantAt + 26, static_cast<uint8>( 4 ) );                    // 생존 · 휴면 깃발의 없는 비트
    expectRejected( projectileEnd - ProjectileAt::kPosition, nan );                  // 탄 위치
    expectRejected( projectileEnd - ProjectileAt::kPosition + 8, 1.0f );             // 탄 위치 Z(룸 평면 밖)
    expectRejected( projectileEnd - ProjectileAt::kVelocity, infinity );             // 탄 속도
    expectRejected( projectileEnd - ProjectileAt::kDamage, -1.0f );                  // 탄 피해
    expectRejected( projectileEnd - ProjectileAt::kRadius, -1.0f );                  // 탄 반지름
    expectRejected( projectileEnd - ProjectileAt::kFlags, static_cast<uint8>( 2 ) ); // 탄 깃발(살아 있지 않다)

    sw::Archive truncated( written.getData(), written.getSize() - 1 );
    SW_EXPECT_FALSE( target.readState( truncated ) );
    sw::Archive whole( written.getData(), written.getSize() );
    SW_EXPECT_TRUE( target.readState( whole ) );
    SW_EXPECT_EQUAL( 1, target.getAliveEnemyCount() );
}

/**
 * @brief [ActionCombatRoomTest] 카탈로그에 없는 종의 상태는 오류를 남기고 거절한다
 */
SW_TEST_CASE( ActionCombatRoomTest, ReadRejectsUnknownMonster )
{
    SW_EXPECT_LOG( "Action.RoomMonsterNotInCatalog" );
    RoomFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    sw::game::ScopedGameScope scopedScope( fixture._scope );

    sw::ActionCombatRoom source;
    ActionCombatRoomTestUtil::startHallWith( source, kGrunt, sw::float2{ 5.0f, 0.0f } );
    sw::Archive written;
    source.writeState( written );

    sw::vector<uint8> byteList( written.getData(), written.getData() + static_cast<size_t>( written.getSize() ) );
    // 이름 "grunt" 의 첫 글자: 손 본문의 종 목록이 맨 끝이고 종은 하나다
    byteList[byteList.size() - ( sizeof( "grunt" ) - 1 )] = static_cast<uint8>( 'x' );
    sw::ActionCombatRoom target;
    sw::Archive          reading( byteList.data(), byteList.size() );
    SW_EXPECT_FALSE( target.readState( reading ) );
    SW_EXPECT_FALSE( target.isActive() );
}

/**
 * @brief [ActionCombatRoomTest] 결정성: 걷는 적 · 쏘는 적 · 서 있는 적의 홀에서 걸음 번호로 정한 공격 · 대시 · 이동이면 상태 바이트가 같고, 중간 세이브를 읽어 이어 돌려도 같다
 */
SW_TEST_CASE( ActionCombatRoomTest, RoomDeterminism )
{
    RoomFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    sw::game::ScopedGameScope scopedScope( fixture._scope );

    const auto setup = []( sw::ActionCombatRoom& room )
    {
        sw::ActionCombatRoomLayout layout;
        for ( const sw::ActionCombatRoomSpawnDef& spawn : {
                  sw::ActionCombatRoomSpawnDef{    kWalker,  sw::float2{ 3.0f, 1.0f }},
                  sw::ActionCombatRoomSpawnDef{    kGunner, sw::float2{ -2.0f, 2.0f }},
                  sw::ActionCombatRoomSpawnDef{kSideGunner, sw::float2{ 2.0f, -2.0f }},
                  sw::ActionCombatRoomSpawnDef{     kGrunt,  sw::float2{ 0.8f, 0.0f }}
        } )
        {
            layout._hallSpawns.push_back( spawn );
        }
        room.setLayout( layout );
        room.startHall();
        return room.getAliveEnemyCount() == 4;
    };
    const auto step = []( sw::ActionCombatRoom& room, int32 stepIndex )
    {
        const sw::float2          position{ static_cast<float32>( stepIndex % 8 ) * 0.25f - 1.0f, static_cast<float32>( stepIndex % 5 ) * 0.2f - 0.4f };
        const sw::FacingDirection facing = stepIndex % 4 < 2 ? sw::FacingDirection::Right : sw::FacingDirection::Left;
        (void)room.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeInput( position, facing, stepIndex % 2 == 0, stepIndex % 7 == 3 ) );
    };
    SW_EXPECT_TRUE( sw::StateBytesTestUtil::isDeterministic<sw::ActionCombatRoom>( setup, step, 120 ) );
}
/**
 * @brief [MonsterCatalogTest] 스탯 · AI · 사격 줄 · 보상을 읽는다. 적지 않은 보상은 0 이다
 */
SW_TEST_CASE( MonsterCatalogTest, ReadsAllSections )
{
    sw::MonsterCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<MonsterCatalog>
  <Monster id="boss" name="Boss" archetype="RangedShooter" prefab="prefabs/boss.prefab.xml" drop="exp:10 souls:3">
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
    SW_EXPECT_NEAR( 220.0f, pUnit->getAttributeValue( sw::CombatAttributes::health() ).value_or( 0.0f ), kRoomTolerance );
    SW_EXPECT_NEAR( 300.0f, pUnit->getAttributeValue( sw::CombatAttributes::maxHealth() ).value_or( 0.0f ), kRoomTolerance );
    SW_EXPECT_NEAR( 12.0f, pUnit->getAttributeValue( sw::CombatAttributes::attackPower() ).value_or( 0.0f ), kRoomTolerance );
    SW_EXPECT_NEAR( 3.0f, pUnit->getAttributeValue( sw::CombatAttributes::armor() ).value_or( 0.0f ), kRoomTolerance ); // 세트의 값은 그대로다
    SW_EXPECT_TRUE( pBoss->_ai._firstAttackDelay == sw::Duration::fromMilliseconds( 1250 ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), pBoss->_shots.size() );
    SW_EXPECT_NEAR( 1.5f, pBoss->_shots[1]._angle.radians(), kRoomTolerance );
    SW_EXPECT_TRUE( pBoss->_shots[1]._projectileID.key() == sw::hashed_string( "orb_slow" ) );
    SW_EXPECT_FALSE( pBoss->_prefab.empty() ); // 프리팹 칸을 읽었다(경로는 색인이 풀므로 글 그대로를 견주지 않는다)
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
    const sw::vector<sw::MonsterDef>& monsterList = catalog.getAll();
    SW_REQUIRE_EQUAL( size_t( 3 ), monsterList.size() );
    SW_EXPECT_TRUE( monsterList[0]._id == sw::hashed_string( "zombie" ) );
    SW_EXPECT_TRUE( monsterList[1]._id == sw::hashed_string( "bat" ) );
    SW_EXPECT_TRUE( monsterList[2]._id == sw::hashed_string( "mimic" ) );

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
  <Monster id="debt" name="d" drop="gold:-1"/>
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
    const sw::shared_ptr<const sw::AbilityCatalog> pAbilities = sw::SharedAssetCache<sw::AbilityCatalog>::acquire( "common/definitions/catalogs/common.abilities.xml" ).snapshot();
    SW_REQUIRE_TRUE( pAbilities != nullptr );
    for ( const utf8* const pPath : { "game/definitions/kit_demos/kit_demos.monsters.xml", "game/definitions/velmora/velmora.monsters.xml" } )
    {
        const sw::shared_ptr<const sw::MonsterCatalog> pMonsters = sw::SharedAssetCache<sw::MonsterCatalog>::acquire( pPath ).snapshot();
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

/** @brief [ActionCombatRoomTest] 록온 후보는 살아 있는 적만이고, 자리는 룸 평면 (x, y) 를 (x, 0, y) 로 둔 것이며, id 는 순번 + 1 이라 죽은 적이 있어도 남은 적의 번호가 바뀌지 않는다 */
SW_TEST_CASE( ActionCombatRoomTest, LockCandidatesAreLiveEnemiesWithStableIds )
{
    RoomFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    sw::game::ScopedGameScope scopedScope( fixture._scope );

    sw::ActionCombatRoom         room;
    sw::ActionCombatRoomLayout   layout;
    sw::ActionCombatRoomSpawnDef nearSpawn;
    nearSpawn._monsterID = kGrunt;
    nearSpawn._position  = sw::float2{ 1.0f, 0.0f };
    sw::ActionCombatRoomSpawnDef farSpawn;
    farSpawn._monsterID = kGrunt;
    farSpawn._position  = sw::float2{ 3.0f, 2.0f };
    layout._hallSpawns.push_back( nearSpawn );
    layout._hallSpawns.push_back( farSpawn );
    room.setSettings( ActionCombatRoomTestUtil::makeSettings() );
    room.setLayout( layout );
    room.startHall();

    sw::vector<sw::LockOnCandidate> candidates;
    room.collectLockCandidates( candidates );
    SW_REQUIRE_EQUAL( 2, static_cast<int32>( candidates.size() ) );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( candidates[0]._id ) );
    SW_EXPECT_EQUAL( 2, static_cast<int32>( candidates[1]._id ) );
    SW_EXPECT_NEAR( 3.0f, candidates[1]._position._x, kRoomTolerance );
    SW_EXPECT_NEAR( 0.0f, candidates[1]._position._y, kRoomTolerance );
    SW_EXPECT_NEAR( 2.0f, candidates[1]._position._z, kRoomTolerance );

    // 가까운 적(순번 0)을 쓰러뜨린다: 방어 4 를 뺀 30 씩 두 번이면 hp 50 이 0 이다.
    (void)room.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeAttack() );
    (void)room.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeInput() );
    (void)room.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeAttack() );
    room.collectLockCandidates( candidates );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( candidates.size() ) );
    SW_EXPECT_EQUAL( 2, static_cast<int32>( candidates[0]._id ) ); // 남은 적의 번호는 그대로다
}

/** @brief [ActionCombatRoomTest] 게임이 더한 무적(주목 회피)은 늘기만 하고 줄지 않으며, 그 동안 닿은 피해가 들지 않는다 */
SW_TEST_CASE( ActionCombatRoomTest, ExtendedInvulnerabilityBlocksTouchDamage )
{
    RoomFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    sw::game::ScopedGameScope scopedScope( fixture._scope );

    sw::ActionCombatRoom room;
    room.setSettings( ActionCombatRoomTestUtil::makeSettings() );
    ActionCombatRoomTestUtil::startHallWith( room, kGrunt, sw::float2{ 0.0f, 0.0f } ); // 플레이어와 겹쳐 서 있는 적이다
    SW_EXPECT_FALSE( room.isPlayerInvulnerable() );

    room.extendPlayerInvulnerable( sw::Duration::fromMilliseconds( 500 ) );
    room.extendPlayerInvulnerable( sw::Duration::fromMilliseconds( 100 ) ); // 더 짧은 것은 줄이지 않는다
    SW_EXPECT_TRUE( room.isPlayerInvulnerable() );
    const sw::ActionCombatRoomFrameResult covered = room.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeInput() ); // 0.25 초 — 아직 무적이다
    SW_EXPECT_EQUAL( 0, covered._damageToPlayer );

    const sw::ActionCombatRoomFrameResult released = room.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeInput() ); // 0.5 초가 지나 무적이 풀리고 닿은 피해가 든다
    SW_EXPECT_TRUE( released._damageToPlayer > 0 );
}

/** @brief [ActionCombatRoomTest] 주목이 공격을 대상 쪽으로 돌리는 방향 고르기: 가로가 세로 이상이면 좌우, 아니면 위아래(화면 위가 -y)이고 변위가 0 이면 오른쪽이다 */
SW_TEST_CASE( ActionCombatRoomTest, FacingFromOffsetPicksTheDominantAxis )
{
    SW_EXPECT_TRUE( sw::FacingDirectionInfo::fromOffset( 3.0f, 1.0f ) == sw::FacingDirection::Right );
    SW_EXPECT_TRUE( sw::FacingDirectionInfo::fromOffset( -3.0f, 1.0f ) == sw::FacingDirection::Left );
    SW_EXPECT_TRUE( sw::FacingDirectionInfo::fromOffset( 1.0f, -3.0f ) == sw::FacingDirection::Up );
    SW_EXPECT_TRUE( sw::FacingDirectionInfo::fromOffset( 1.0f, 3.0f ) == sw::FacingDirection::Down );
    SW_EXPECT_TRUE( sw::FacingDirectionInfo::fromOffset( 2.0f, 2.0f ) == sw::FacingDirection::Right ); // 같으면 좌우
    SW_EXPECT_TRUE( sw::FacingDirectionInfo::fromOffset( 0.0f, 0.0f ) == sw::FacingDirection::Right );
}

/**
 * @brief [ActionCombatRoomTest] 붙잡히거나 알아채지 못한 적은 걷지 않고, 상자 밖 타격은 죽은 적에게 다시 들어가지 않는다
 */
SW_TEST_CASE( ActionCombatRoomTest, HeldAndDormantEnemiesStandAndStrikesKill )
{
    RoomFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp() );
    sw::game::ScopedGameScope scopedScope( fixture._scope );
    sw::ActionCombatRoom      room;
    room.setSettings( ActionCombatRoomTestUtil::makeSettings() );
    sw::ActionCombatRoomLayout layout;
    layout._hallSpawns = { sw::ActionCombatRoomSpawnDef{ kWalker, sw::float2{ 5.0f, 0.0f } }, sw::ActionCombatRoomSpawnDef{ kWalker, sw::float2{ -5.0f, 0.0f } } };
    room.setLayout( layout );
    room.startHall();
    room.holdEnemy( 0, sw::Duration::fromSeconds( 1 ) );
    room.setEnemyDormant( 1, true );
    (void)room.update( sw::GameSeconds{ kRoomStep }, ActionCombatRoomTestUtil::makeInput() );

    sw::vector<sw::ActionCombatRoomEnemy> enemies;
    room.collectEnemies( enemies );
    SW_REQUIRE_TRUE( enemies.size() == 2 );
    SW_EXPECT_NEAR( 5.0f, enemies[0]._position._x, kRoomTolerance );
    SW_EXPECT_NEAR( -5.0f, enemies[1]._position._x, kRoomTolerance );
    SW_EXPECT_TRUE( enemies[0]._bHeld );
    SW_EXPECT_TRUE( enemies[1]._bDormant );

    sw::ActionCombatRoomFrameResult result;
    SW_EXPECT_TRUE( room.strikeEnemy( 0, 1000.0f, result ) );
    SW_EXPECT_TRUE( room.strikeEnemy( 0, 1000.0f, result ) == false );
    SW_EXPECT_TRUE( result._defeatedMonsters.size() == 1 );
    SW_EXPECT_TRUE( room.getAliveEnemyCount() == 1 );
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
    SW_EXPECT_EQUAL( size_t( 5 ), pPattern->_states.size() );
    SW_EXPECT_EQUAL( size_t( 1 ), pPattern->_phases.size() );

    SW_EXPECT_FALSE( catalog.loadFromDetachedText(
        R"(<MonsterCatalog><Monster id="mute" name="m" pattern="p"/><Pattern id="p" start="a"><State id="a" frames="2" next="b"/><State id="b" frames="2" next="a" fire="true"/></Pattern></MonsterCatalog>)", "mute" ) );
    SW_EXPECT_TRUE( catalog.find( kCharger ) != nullptr ); // 거절한 읽기는 앞 표를 그대로 둔다
}

/**
 * @brief [ActionCombatRoomTest] 패턴 종은 패턴이 걷기 · 닿은 피해 · 사격을 정한다: wait 동안은 겹쳐 서 있어도 피해가 없고, rush 에 들어선 걸음에 다가가며 피해가 들고, spit 에 들어선 걸음에 한 차례 쏜다.
 *        다가가는 걸음은 플레이어를 지나치지 않는다
 */
SW_TEST_CASE( ActionCombatRoomTest, PatternDrivesWalkTouchAndVolley )
{
    RoomFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp( kPatternMonsterXML ) );
    sw::game::ScopedGameScope scopedScope( fixture._scope );
    sw::ActionCombatRoom      room;
    room.setSettings( ActionCombatRoomTestUtil::makeSettings() );
    ActionCombatRoomTestUtil::startBossWith( room, kCharger, sw::float2{ 0.5f, 0.0f } ); // 몸(반지름 0.5)이 플레이어(0.28)와 겹친다
    const sw::ActionCombatRoomFrameInput input = ActionCombatRoomTestUtil::makeInput();

    for ( int32 frame = 0; frame < 4; ++frame )
    {
        const sw::ActionCombatRoomFrameResult waiting = room.update( sw::GameSeconds{ kPatternStep }, input );
        SW_EXPECT_EQUAL( 0, waiting._damageToPlayer );
        SW_EXPECT_EQUAL( 0, waiting._enemyVolleyCount );
    }
    SW_EXPECT_NEAR( 0.5f, ActionCombatRoomTestUtil::readFirstEnemyX( room ), kRoomTolerance );

    const sw::ActionCombatRoomFrameResult rushResult = room.update( sw::GameSeconds{ kPatternStep }, input ); // rush 에 들어섰다
    SW_EXPECT_EQUAL( 5, rushResult._damageToPlayer );
    SW_EXPECT_NEAR( 0.4f, ActionCombatRoomTestUtil::readFirstEnemyX( room ), kRoomTolerance );
    for ( int32 frame = 0; frame < 3; ++frame )
    {
        (void)room.update( sw::GameSeconds{ kPatternStep }, input );
    }
    SW_EXPECT_NEAR( 0.1f, ActionCombatRoomTestUtil::readFirstEnemyX( room ), kRoomTolerance );

    const sw::ActionCombatRoomFrameResult fireResult = room.update( sw::GameSeconds{ kPatternStep }, input ); // spit 에 들어섰다
    SW_EXPECT_EQUAL( 1, fireResult._enemyVolleyCount );
    SW_EXPECT_NEAR( 0.1f, ActionCombatRoomTestUtil::readFirstEnemyX( room ), kRoomTolerance );

    // spit 3 · wait 4 프레임 뒤 다시 rush 다: 남은 0.1 m 를 한 프레임에 걷고, 플레이어 자리에서 멈춘다.
    for ( int32 frame = 0; frame < 11; ++frame )
    {
        (void)room.update( sw::GameSeconds{ kPatternStep }, input );
    }
    SW_EXPECT_NEAR( 0.0f, ActionCombatRoomTestUtil::readFirstEnemyX( room ), kRoomTolerance );
}

/** @brief [ActionCombatRoomTest] 맞은 패턴 종은 `onHit` 상태로 가고(reel — 물러난다), 체력이 절반 아래로 내려가면 `<Phase>` 의 상태로 건너뛴다(rage 2 프레임 뒤 바로 rush) */
SW_TEST_CASE( ActionCombatRoomTest, PatternReactsToHitsAndPhases )
{
    RoomFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp( kPatternMonsterXML ) );
    sw::game::ScopedGameScope scopedScope( fixture._scope );
    sw::ActionCombatRoom      room;
    room.setSettings( ActionCombatRoomTestUtil::makeSettings() );
    ActionCombatRoomTestUtil::startBossWith( room, kCharger, sw::float2{ 1.2f, 0.0f } ); // 공격 상자(0.4 ~ 1.3)에 닿고 몸은 닿지 않는다

    (void)room.update( sw::GameSeconds{ kPatternStep }, ActionCombatRoomTestUtil::makeAttack() ); // 34 를 맞아 reel 로 간다
    SW_EXPECT_NEAR( 0.66f, room.getBossHPFill(), kRoomTolerance );
    const sw::ActionCombatRoomFrameInput input = ActionCombatRoomTestUtil::makeInput();
    for ( int32 frame = 0; frame < 3; ++frame )
    {
        (void)room.update( sw::GameSeconds{ kPatternStep }, input );
    }
    SW_EXPECT_NEAR( 1.6f, ActionCombatRoomTestUtil::readFirstEnemyX( room ), kRoomTolerance ); // 네 프레임을 0.1 m 씩 물러났다

    sw::ActionCombatRoomFrameResult struck;
    SW_REQUIRE_TRUE( room.strikeEnemy( 0, 40.0f, struck ) ); // 체력 26 — 절반 아래
    (void)room.update( sw::GameSeconds{ kPatternStep }, input );
    (void)room.update( sw::GameSeconds{ kPatternStep }, input );
    SW_EXPECT_NEAR( 1.6f, ActionCombatRoomTestUtil::readFirstEnemyX( room ), kRoomTolerance ); // rage 두 프레임은 서 있다
    (void)room.update( sw::GameSeconds{ kPatternStep }, input );
    SW_EXPECT_NEAR( 1.5f, ActionCombatRoomTestUtil::readFirstEnemyX( room ), kRoomTolerance ); // wait(4 프레임)를 건너뛰고 rush 다
}

/** @brief [ActionCombatRoomTest] 쓰고 읽은 룸은 패턴의 상태 · 프레임까지 이어져 원본과 같은 걸음에 걷고 쏜다 */
SW_TEST_CASE( ActionCombatRoomTest, PatternStateRoundTripResumes )
{
    RoomFixture fixture;
    SW_REQUIRE_TRUE( fixture.setUp( kPatternMonsterXML ) );
    sw::game::ScopedGameScope scopedScope( fixture._scope );

    sw::ActionCombatRoom original;
    original.setSettings( ActionCombatRoomTestUtil::makeSettings() );
    ActionCombatRoomTestUtil::startBossWith( original, kCharger, sw::float2{ 2.0f, 0.0f } );
    const sw::ActionCombatRoomFrameInput input = ActionCombatRoomTestUtil::makeInput();
    for ( int32 frame = 0; frame < 6; ++frame )
    {
        (void)original.update( sw::GameSeconds{ kPatternStep }, input ); // rush 의 둘째 프레임까지
    }

    sw::Archive written;
    original.writeState( written );
    sw::ActionCombatRoom restored;
    restored.setSettings( ActionCombatRoomTestUtil::makeSettings() );
    sw::Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_NEAR( 1.8f, ActionCombatRoomTestUtil::readFirstEnemyX( restored ), kRoomTolerance );

    int32 volleyCount = 0;
    for ( int32 frame = 0; frame < 12; ++frame )
    {
        const sw::ActionCombatRoomFrameResult expected = original.update( sw::GameSeconds{ kPatternStep }, input );
        const sw::ActionCombatRoomFrameResult actual   = restored.update( sw::GameSeconds{ kPatternStep }, input );
        SW_EXPECT_EQUAL( expected._enemyVolleyCount, actual._enemyVolleyCount );
        SW_EXPECT_NEAR( ActionCombatRoomTestUtil::readFirstEnemyX( original ), ActionCombatRoomTestUtil::readFirstEnemyX( restored ), kRoomTolerance );
        volleyCount += actual._enemyVolleyCount;
    }
    SW_EXPECT_EQUAL( 1, volleyCount ); // 되살린 룸도 spit 에 들어선 걸음에 한 번 쏜다
}

SW_TEST_FILE_END()
