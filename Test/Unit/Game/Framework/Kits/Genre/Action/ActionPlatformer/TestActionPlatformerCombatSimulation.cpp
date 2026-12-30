#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Kits/Genre/Action/ActionBase/PlatformerMotor2D.h"
#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionPlatformerCatalog.h"
#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionPlatformerCombatSimulation.h"
#include "Game/Framework/Runtime/Base/Random/WorldSeed.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileSimulation.h"
#include "Game/Framework/Runtime/Gameplay/Match/TeamAttitude.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestActionPlatformerCombatSimulation )

// ActionCombatSimulationTest — 플랫포머 싸움: 콤보 잇기(캔슬 창 · 공격 기억 · 끝난 뒤 시작), 히트스톱이 세상을 멈춤, 패리 반사 경계, 탄 수명 · 벽 · 맞은 탄 꺼내기, 총, 상태 왕복과 깨진 탄 거절.
// 결함: 기술 표에 없는 기술을 든 콤보가 공격을 말없이 삼킴(이제 기술 표 읽기가 거절) · 음수 반경이 맞음 · 겹치는 탄 id · 수치가 깨진 탄을 받음. 키트 Game_ActionPlatformer(nogpu).

namespace
{
    constexpr const utf8* kRigCatalogXML = R"(<ActionPlatformer>
  <Motor halfExtents="0.35,0.45" runSpeed="7" groundAcceleration="70" airAcceleration="40" jumpHeight="3.2" timeToApex="0.38" fallGravityScale="1.6" jumpCutRatio="0.45" maxFallSpeed="18" coyoteTime="0.1" jumpBufferTime="0.12" wallSlideSpeed="2.5" wallJumpSpeedX="7.5" wallJumpSpeedY="12" wallJumpLockTime="0.15" dashSpeed="18" dashDuration="0.15" dashCooldown="0.3" climbSpeed="4" dropThroughTime="0.25" dashEndSpeedScale="0.4" climbJumpScale="0.8" climbSideScale="0.5" moveDeadzone="0.1" extraJumpCount="0" airDashCount="1" wallJump="true"/>
  <Grading><Grade id="S" min="90"/></Grading>
  <Defense reflectRadius="2" reflectSpeed="2" reflectDamage="3" reflectTime="0.0666"><Cue type="Parried" hitstop="0.0834"/></Defense>
</ActionPlatformer>)";

    // slash1 전체 6 프레임(캔슬 창 2..6), slash2 전체 2 프레임, heavy 전체 9 프레임.
    constexpr const utf8* kRigMoveXML = R"(<MoveCatalog>
  <Move id="slash1" startup="2" active="1" recovery="4" hitstop="3"><Cancel from="2" to="6" moves="slash2,heavy"/></Move>
  <Move id="slash2" startup="1" active="1" recovery="1"/>
  <Move id="heavy" startup="1" active="1" recovery="8"/>
  <Combo id="sword" moves="slash1,slash2" buffer="3"/>
  <Combo id="long" moves="heavy" buffer="3"/>
  <Combo id="spear" moves="slash2" buffer="3" switchMove="heavy" switchCooldown="5"/>
</MoveCatalog>)";

    const sw::hashed_string kSword{ "sword" };
    const sw::hashed_string kLong{ "long" };
    const sw::hashed_string kSlash1{ "slash1" };
    const sw::hashed_string kSlash2{ "slash2" };

    const sw::float2  kRigPlayer{ 0.0f, 0.0f };
    constexpr float32 kRigTolerance = sw::MathUtil::kCoarseEpsilon;

    struct ActionCombatSimulationTestUtil
    {
        /** @brief `PROPERTY( RuntimeState )` 칸(`_hitStop` · `_comboIndex` · `_gun`)을 읽습니다. */
        static int32                  getHitstopFrames( const sw::ActionPlatformerCombatSimulation& simulation ) { return sw::test::ReflectedFieldRead::read<sw::HitStopClock>( simulation, "_hitStop" ).getRemaining(); }
        static bool                   isParryActive( const sw::ActionPlatformerCombatSimulation& simulation ) { return simulation.getDefense().isReflectActive(); }
        static int32                  getComboIndex( const sw::ActionPlatformerCombatSimulation& simulation ) { return sw::test::ReflectedFieldRead::read<int32>( simulation, "_comboIndex" ); }
        static const sw::WeaponState& getGun( const sw::ActionPlatformerCombatSimulation& simulation ) { return sw::test::ReflectedFieldRead::readReference<sw::WeaponState>( simulation, "_gun" ); }

        static sw::ProjectileState makeShot( const sw::float2& position, const sw::float2& velocity, int32 team = sw::kEnemyTeam, float32 damage = 5.0f,
                                             sw::Duration lifetimeSeconds = sw::Duration::fromSeconds( 3 ) )
        {
            return sw::ActionPlatformerCombatSimulation::makeProjectile( position, velocity, team, damage, lifetimeSeconds );
        }

        static bool isTeam( const sw::ProjectileState& projectile, int32 team ) { return projectile._team == team; }

        /** @brief 판이 빌리는 카탈로그와 기술 표를 읽습니다. */
        [[nodiscard]] static bool loadRigData( sw::ActionPlatformerCatalog& outCatalog, sw::MoveCatalog& outMoves )
        {
            return outCatalog.loadFromDetachedText( kRigCatalogXML, "ActionCombatSimulationTest" ) && outMoves.loadFromDetachedText( kRigMoveXML, "ActionCombatSimulationTest" );
        }

        /** @brief 퍼짐이 없어 탄 방향이 정확한 산탄총입니다(3 알, 탄창 2, 예비 0). 탄은 `makePellet` 입니다. */
        static sw::WeaponDef makeShotgun()
        {
            sw::WeaponDef weapon;
            weapon._id             = sw::hashed_string( "gun" );
            weapon._projectileID   = sw::CatalogKey<sw::ProjectileDef>( sw::hashed_string( "pellet" ) );
            weapon._minSpread      = sw::Radians{};
            weapon._maxSpread      = sw::Radians{};
            weapon._spreadPerShot  = sw::Radians{};
            weapon._pelletCount    = 3;
            weapon._magazineSize   = 2;
            weapon._maxReserveAmmo = 0;
            weapon._fireInterval   = sw::Duration::fromSeconds( 0.1 );
            return weapon;
        }

        /** @brief 벽이 시험 자리에서 멀리 떨어진 지형입니다(한 칸 1000 m, 벽은 오른쪽 위 끝 칸 하나). */
        static const sw::PlatformTileMap& getOpenMap()
        {
            static const sw::PlatformTileMap s_map = []()
            {
                sw::PlatformTileMap map;
                SW_EXPECT_TRUE( map.loadFromDetachedText( "   #\n    \n    \n", 1000.0f, sw::float2{ -1500.0f, -1500.0f } ) );
                return map;
            }();
            return s_map;
        }

        /** @brief 탄속 30, 피해 7, 사거리 60 인 알입니다. */
        static sw::ProjectileDef makePellet()
        {
            sw::ProjectileDef pellet;
            pellet._id     = sw::hashed_string( "pellet" );
            pellet._speed  = 30.0f;
            pellet._damage = 7.0f;
            pellet._range  = 60.0f;
            return pellet;
        }
    };
} // namespace

/**
 * @brief [ActionCombatSimulationTest] 첫 기술은 누른 다음 프레임에 나가고, 다음 기술은 캔슬 창이 열린 프레임에 기억한 공격으로 이어지며, 콤보가 끝나면 이어 낸 수를 알린다
 */
SW_TEST_CASE( ActionCombatSimulationTest, ComboChainsThroughTheCancelWindow )
{
    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kRigCatalogXML, "ActionCombatSimulationTest" ) );
    sw::MoveCatalog moves;
    SW_REQUIRE_TRUE( moves.loadFromDetachedText( kRigMoveXML, "ActionCombatSimulationTest" ) );
    sw::ActionPlatformerCombatSimulation rig{ catalog, moves };
    SW_REQUIRE_TRUE( rig.initialize( kSword ) );

    rig.pressAttack();
    rig.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer );
    SW_EXPECT_EQUAL( 0, ActionCombatSimulationTestUtil::getComboIndex( rig ) );
    SW_EXPECT_EQUAL( 1, rig.getTimeline().getFrame() );

    rig.pressAttack();
    rig.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer ); // 1 프레임은 창 밖 — 기억만 줄고 기술은 2 프레임으로
    SW_EXPECT_EQUAL( 0, ActionCombatSimulationTestUtil::getComboIndex( rig ) );
    SW_EXPECT_EQUAL( 2, rig.getTimeline().getFrame() );
    rig.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer ); // 2 프레임은 창 안
    SW_EXPECT_EQUAL( 1, ActionCombatSimulationTestUtil::getComboIndex( rig ) );
    SW_EXPECT_EQUAL( kSlash2, rig.getTimeline().getMove()._id );
    SW_EXPECT_EQUAL( 1, rig.getTimeline().getFrame() );

    rig.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer );
    rig.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer );
    SW_EXPECT_FALSE( rig.getTimeline().isPlaying() );
    SW_EXPECT_EQUAL( -1, ActionCombatSimulationTestUtil::getComboIndex( rig ) );

    sw::vector<sw::ActionPlatformerCombatEvent> listEvent;
    rig.pollEvents( listEvent );
    SW_REQUIRE_EQUAL( size_t( 3 ), listEvent.size() );
    SW_EXPECT_TRUE( listEvent[0]._type == sw::ActionPlatformerCombatEventType::MoveStarted );
    SW_EXPECT_EQUAL( kSlash1, listEvent[0]._id );
    SW_EXPECT_EQUAL( 0, listEvent[0]._value );
    SW_EXPECT_EQUAL( kSlash2, listEvent[1]._id );
    SW_EXPECT_EQUAL( 1, listEvent[1]._value );
    SW_EXPECT_TRUE( listEvent[2]._type == sw::ActionPlatformerCombatEventType::ComboEnded );
    SW_EXPECT_EQUAL( 2, listEvent[2]._value );
}

/**
 * @brief [ActionCombatSimulationTest] 무기 전환은 캔슬 창에서만 진입 공격으로 잇고 이어 낸 수를 유지하며, 창이 닫혔거나 쿨다운이면 거절한다
 */
SW_TEST_CASE( ActionCombatSimulationTest, SwitchComboEntersThroughTheCancelWindow )
{
    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kRigCatalogXML, "ActionCombatSimulationTest" ) );
    sw::MoveCatalog moves;
    SW_REQUIRE_TRUE( moves.loadFromDetachedText( kRigMoveXML, "ActionCombatSimulationTest" ) );
    sw::ActionPlatformerCombatSimulation rig{ catalog, moves };
    SW_REQUIRE_TRUE( rig.initialize( kSword ) );
    const sw::hashed_string kOtherCombo{ "spear" };

    rig.pressAttack();
    rig.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer ); // slash1 1 프레임(창 밖)
    SW_EXPECT_FALSE( rig.switchCombo( kOtherCombo ) );
    SW_EXPECT_EQUAL( kSword, rig.getComboID() );
    rig.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer ); // 2 프레임(창 안)
    SW_EXPECT_TRUE( rig.switchCombo( kOtherCombo ) );
    SW_EXPECT_EQUAL( kOtherCombo, rig.getComboID() );
    SW_EXPECT_EQUAL( sw::hashed_string( "heavy" ), rig.getTimeline().getMove()._id );
    SW_EXPECT_FALSE( rig.switchCombo( kSword ) ); // 쿨다운

    while ( rig.getTimeline().isPlaying() )
    {
        rig.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer );
    }
    sw::vector<sw::ActionPlatformerCombatEvent> listEvent;
    rig.pollEvents( listEvent );
    SW_REQUIRE_FALSE( listEvent.empty() );
    SW_EXPECT_TRUE( listEvent.back()._type == sw::ActionPlatformerCombatEventType::ComboEnded );
    SW_EXPECT_EQUAL( 2, listEvent.back()._value );
    SW_EXPECT_TRUE( rig.switchCombo( kSword ) ); // 쉬는 중이고 쿨다운이 지났다
}

/**
 * @brief [ActionCombatSimulationTest] 공격 기억은 `buffer` 프레임 안에 기술이 끝나면 다음 콤보로 이어지고, 넘기면 사라진다
 */
SW_TEST_CASE( ActionCombatSimulationTest, AttackBufferExpires )
{
    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kRigCatalogXML, "ActionCombatSimulationTest" ) );
    sw::MoveCatalog moves;
    SW_REQUIRE_TRUE( moves.loadFromDetachedText( kRigMoveXML, "ActionCombatSimulationTest" ) );

    sw::ActionPlatformerCombatSimulation late{ catalog, moves }; // 8 프레임에서 누르면 기억 3 안에 기술이 끝난다
    SW_REQUIRE_TRUE( late.initialize( kLong ) );
    late.pressAttack();
    late.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer );
    while ( late.getTimeline().getFrame() < 8 )
    {
        late.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer );
    }
    late.pressAttack();
    late.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer ); // 9 프레임, 기억 2
    late.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer ); // 끝남, 기억 1
    SW_EXPECT_FALSE( late.getTimeline().isPlaying() );
    late.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer ); // 다시 시작
    SW_EXPECT_TRUE( late.getTimeline().isPlaying() );
    SW_EXPECT_EQUAL( 1, late.getTimeline().getFrame() );

    sw::ActionPlatformerCombatSimulation early{ catalog, moves }; // 2 프레임에서 누르면 기억이 끝날 때까지 기술이 안 끝난다
    SW_REQUIRE_TRUE( early.initialize( kLong ) );
    early.pressAttack();
    early.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer );
    early.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer );
    early.pressAttack();
    while ( early.getTimeline().isPlaying() )
    {
        early.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer );
    }
    early.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer );
    SW_EXPECT_FALSE( early.getTimeline().isPlaying() );
}

/**
 * @brief [ActionCombatSimulationTest] 콤보의 다음 단은 앞 단의 캔슬 창(이름이나 묶음)이 가리켜야 한다. 묶음을 빠뜨린 기술이 있는 콤보는 그 단에서 말없이 끊기므로 읽기가 거절한다
 */
SW_TEST_CASE( ActionCombatSimulationTest, ComboStepOutsideTheCancelGroupIsRejected )
{
    SW_EXPECT_LOG( "FrameData.ComboUnreachableStep" );
    sw::MoveCatalog grouped;
    SW_EXPECT_TRUE( grouped.loadFromDetachedText(
        R"(<MoveCatalog><Move id="a" group="sword" recovery="2"><Cancel groups="sword"/></Move><Move id="b" group="sword"/><Combo id="sword" moves="a,b"/></MoveCatalog>)", "ActionCombatSimulationTest" ) );
    sw::MoveCatalog ungrouped;
    SW_EXPECT_FALSE( ungrouped.loadFromDetachedText(
        R"(<MoveCatalog><Move id="a" group="sword" recovery="2"><Cancel groups="sword"/></Move><Move id="b"/><Combo id="sword" moves="a,b"/></MoveCatalog>)", "ActionCombatSimulationTest" ) );
}

/**
 * @brief [ActionCombatSimulationTest] 결함: 기술 표에 없는 기술을 든 콤보를 받아, 그 차례의 공격이 말없이 사라졌다. 그런 콤보는 기술 표 읽기가 거절하고, 모르는 콤보는 초기화가 거절하며 총과 패리는 그대로 쓴다
 */
SW_TEST_CASE( ActionCombatSimulationTest, ComboWithUnknownMoveIsRejected )
{
    SW_EXPECT_LOG( "FrameData.ComboUnknownMove" );
    SW_EXPECT_LOG( "FrameData.ComboNeedsMoves" );
    sw::MoveCatalog broken;
    SW_EXPECT_FALSE( broken.loadFromDetachedText( R"(<MoveCatalog><Move id="slash1"/><Combo id="empty"/></MoveCatalog>)", "ActionCombatSimulationTest" ) );
    SW_EXPECT_FALSE( broken.loadFromDetachedText( R"(<MoveCatalog><Move id="slash1"/><Combo id="ghost" moves="slash1,missing"/></MoveCatalog>)", "ActionCombatSimulationTest" ) );
    SW_EXPECT_FALSE( broken.loadFromDetachedText( R"(<MoveCatalog><Move id="slash1"/><Combo id="ghost" moves="slash1" switchMove="missing"/></MoveCatalog>)", "ActionCombatSimulationTest" ) );

    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kRigCatalogXML, "ActionCombatSimulationTest" ) );
    sw::MoveCatalog moves;
    SW_REQUIRE_TRUE( moves.loadFromDetachedText( kRigMoveXML, "ActionCombatSimulationTest" ) );

    sw::ActionPlatformerCombatSimulation rig{ catalog, moves };
    SW_EXPECT_FALSE( rig.initialize( sw::hashed_string( "nothing" ) ) );

    rig.pressAttack();
    rig.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer );
    SW_EXPECT_FALSE( rig.getTimeline().isPlaying() );
    rig.pressGuard();
    SW_EXPECT_TRUE( ActionCombatSimulationTestUtil::isParryActive( rig ) );
}

/**
 * @brief [ActionCombatSimulationTest] 닿으면 기술의 히트스톱만큼 탄 · 패리 창 · 기술이 함께 멈췄다가 같이 풀린다. 기술이 없으면 멈추지 않는다
 */
SW_TEST_CASE( ActionCombatSimulationTest, HitstopFreezesTheWorld )
{
    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kRigCatalogXML, "ActionCombatSimulationTest" ) );
    sw::MoveCatalog moves;
    SW_REQUIRE_TRUE( moves.loadFromDetachedText( kRigMoveXML, "ActionCombatSimulationTest" ) );
    sw::ActionPlatformerCombatSimulation rig{ catalog, moves };
    SW_REQUIRE_TRUE( rig.initialize( kSword ) );

    rig.onMeleeContact( false ); // 기술이 없다
    SW_EXPECT_FALSE( rig.isFrozen() );

    rig.pressAttack();
    rig.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer );
    (void)rig.spawnProjectile( ActionCombatSimulationTestUtil::makeShot( sw::float2{ 50.0f, 0.0f }, sw::float2{ 60.0f, 0.0f } ) );
    rig.pressGuard();
    rig.onMeleeContact( false );
    SW_EXPECT_TRUE( rig.isFrozen() );
    SW_EXPECT_EQUAL( 3, ActionCombatSimulationTestUtil::getHitstopFrames( rig ) );

    for ( int32 frame = 0; frame < 3; ++frame )
    {
        rig.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer );
        SW_EXPECT_NEAR( 50.0f, rig.getProjectiles()[0]._position._x, kRigTolerance );
        SW_EXPECT_EQUAL( 1, rig.getTimeline().getFrame() );
        SW_EXPECT_TRUE( ActionCombatSimulationTestUtil::isParryActive( rig ) );
    }
    SW_EXPECT_FALSE( rig.isFrozen() );

    rig.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer );
    SW_EXPECT_EQUAL( 2, rig.getTimeline().getFrame() );
    SW_EXPECT_NEAR( 51.0f, rig.getProjectiles()[0]._position._x, kRigTolerance );

    // 패리 창 4 프레임 중 하나를 썼다 — 멈춘 프레임은 세지 않았다
    rig.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer );
    rig.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer );
    SW_EXPECT_TRUE( ActionCombatSimulationTestUtil::isParryActive( rig ) );
    rig.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer );
    SW_EXPECT_FALSE( ActionCombatSimulationTestUtil::isParryActive( rig ) );
}

/**
 * @brief [ActionCombatSimulationTest] 패리는 반경 경계(포함) 안의 적 탄만 뒤집어 내 편으로 만들고 속도 · 피해 배율을 건다. 내 편 탄과 먼 탄은 그대로이고, 더 짧은 히트스톱은 긴 것을 줄이지 않는다
 */
SW_TEST_CASE( ActionCombatSimulationTest, ParryReflectsOnlyEnemyShotsInRadius )
{
    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kRigCatalogXML, "ActionCombatSimulationTest" ) );
    sw::MoveCatalog moves;
    SW_REQUIRE_TRUE( moves.loadFromDetachedText( kRigMoveXML, "ActionCombatSimulationTest" ) );
    sw::ActionPlatformerCombatSimulation rig{ catalog, moves };
    SW_REQUIRE_TRUE( rig.initialize( kSword ) );

    const uint32 edgeID = rig.spawnProjectile( ActionCombatSimulationTestUtil::makeShot( sw::float2{ 2.0f, 0.0f }, sw::float2{ -6.0f, 0.0f } ) );
    (void)rig.spawnProjectile( ActionCombatSimulationTestUtil::makeShot( sw::float2{ 2.01f, 0.0f }, sw::float2{ 0.0f, 0.0f } ) );
    (void)rig.spawnProjectile( ActionCombatSimulationTestUtil::makeShot( sw::float2{ 1.0f, 0.0f }, sw::float2{ 0.0f, 0.0f }, sw::kPlayerTeam ) );

    rig.pressAttack();
    rig.pressGuard();
    rig.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer );

    const sw::vector<sw::ProjectileState>& listShot = rig.getProjectiles();
    SW_REQUIRE_EQUAL( size_t( 3 ), listShot.size() );
    SW_EXPECT_TRUE( ActionCombatSimulationTestUtil::isTeam( listShot[0], sw::kPlayerTeam ) );
    SW_EXPECT_TRUE( listShot[0]._bReflected == SW_TRUE );
    SW_EXPECT_NEAR( 12.0f, listShot[0]._velocity._x, kRigTolerance );
    SW_EXPECT_NEAR( 15.0f, listShot[0]._damage, kRigTolerance );
    SW_EXPECT_TRUE( ActionCombatSimulationTestUtil::isTeam( listShot[1], sw::kEnemyTeam ) );
    SW_EXPECT_TRUE( listShot[1]._bReflected == SW_FALSE );
    SW_EXPECT_TRUE( listShot[2]._bReflected == SW_FALSE );
    SW_EXPECT_NEAR( 5.0f, listShot[2]._damage, kRigTolerance );

    SW_EXPECT_EQUAL( 5, ActionCombatSimulationTestUtil::getHitstopFrames( rig ) );
    rig.onMeleeContact( false ); // 기술의 히트스톱 3 < 남은 5
    SW_EXPECT_EQUAL( 5, ActionCombatSimulationTestUtil::getHitstopFrames( rig ) );

    sw::vector<sw::ActionPlatformerCombatEvent> listEvent;
    rig.pollEvents( listEvent );
    SW_EXPECT_EQUAL( 1, sw::VectorUtil::countBy<&sw::ActionPlatformerCombatEvent::_type>( listEvent, sw::ActionPlatformerCombatEventType::ParryStarted ) );
    SW_EXPECT_EQUAL( 1, sw::VectorUtil::countBy<&sw::ActionPlatformerCombatEvent::_type>( listEvent, sw::ActionPlatformerCombatEventType::ProjectileReflected ) );
    SW_EXPECT_EQUAL( 1, sw::VectorUtil::countBy<&sw::ActionPlatformerCombatEvent::_type>( listEvent, sw::ActionPlatformerCombatEventType::HitstopStarted ) );
    for ( const sw::ActionPlatformerCombatEvent& event : listEvent )
    {
        if ( event._type == sw::ActionPlatformerCombatEventType::ProjectileReflected )
            SW_EXPECT_EQUAL( static_cast<int32>( edgeID ), event._value );
    }

    // 다 풀어도 기술은 자기 히트스톱만큼 줄었고 프레임은 그대로다
    for ( int32 frame = 0; frame < 5; ++frame )
    {
        rig.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer );
    }
    SW_EXPECT_FALSE( rig.isFrozen() );
    SW_EXPECT_FALSE( rig.getTimeline().isInHitStop() );
    SW_EXPECT_EQUAL( 1, rig.getTimeline().getFrame() );
}

/**
 * @brief [ActionCombatSimulationTest] 패리 창이 닫힌 뒤에 들어온 탄은 되받아치지 못한다
 */
SW_TEST_CASE( ActionCombatSimulationTest, ParryWindowCloses )
{
    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kRigCatalogXML, "ActionCombatSimulationTest" ) );
    const sw::MoveCatalog                noMove{};
    sw::ActionPlatformerCombatSimulation rig{ catalog, noMove };
    SW_EXPECT_FALSE( rig.initialize( sw::hashed_string{} ) );
    rig.pressGuard();
    for ( int32 frame = 0; frame < 4; ++frame )
    {
        SW_EXPECT_TRUE( ActionCombatSimulationTestUtil::isParryActive( rig ) );
        rig.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer );
    }
    SW_EXPECT_FALSE( ActionCombatSimulationTestUtil::isParryActive( rig ) );
    (void)rig.spawnProjectile( ActionCombatSimulationTestUtil::makeShot( sw::float2{ 0.5f, 0.0f }, sw::float2{ 0.0f, 0.0f } ) );
    rig.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer );
    SW_EXPECT_TRUE( ActionCombatSimulationTestUtil::isTeam( rig.getProjectiles()[0], sw::kEnemyTeam ) );
}

/**
 * @brief [ActionCombatSimulationTest] 탄은 수명이 다하면 사라지고, 벽 칸에 들어서면 사라진다(벽이 먼 지형에서는 계속 난다)
 */
SW_TEST_CASE( ActionCombatSimulationTest, ProjectilesExpireAndHitWalls )
{
    sw::ActionPlatformerCatalog catalog;
    sw::MoveCatalog             moves;
    SW_REQUIRE_TRUE( ActionCombatSimulationTestUtil::loadRigData( catalog, moves ) );
    sw::ActionPlatformerCombatSimulation rig{ catalog, moves };
    (void)rig.spawnProjectile( ActionCombatSimulationTestUtil::makeShot( sw::float2{ 0.0f, 0.0f }, sw::float2{ 0.0f, 0.0f }, sw::kEnemyTeam, 1.0f,
                                                                         sw::Duration::fromSeconds( 1.5f * sw::ActionPlatformerCombatSimulation::kFrameTime ) ) );
    rig.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer );
    SW_EXPECT_EQUAL( size_t( 1 ), rig.getProjectiles().size() );
    rig.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer );
    SW_EXPECT_TRUE( rig.getProjectiles().empty() );

    sw::PlatformTileMap map;
    SW_REQUIRE_TRUE( map.loadFromDetachedText( "    \n  # \n    \n", 1.0f, sw::float2{ 0.0f, 0.0f } ) );
    const sw::float2                     start{ 1.5f, 1.5f };
    const sw::float2                     fast{ 60.0f, 0.0f }; // 한 프레임에 한 칸
    sw::ActionPlatformerCombatSimulation walled{ catalog, moves };
    (void)walled.spawnProjectile( ActionCombatSimulationTestUtil::makeShot( start, fast ) );
    walled.advanceFrame( map, kRigPlayer );
    SW_EXPECT_TRUE( walled.getProjectiles().empty() );

    sw::ActionPlatformerCombatSimulation open{ catalog, moves };
    (void)open.spawnProjectile( ActionCombatSimulationTestUtil::makeShot( start, fast ) );
    open.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer );
    SW_EXPECT_EQUAL( size_t( 1 ), open.getProjectiles().size() );
}

/**
 * @brief [ActionCombatSimulationTest] 결함: 선분 끝 칸만 봐 한 프레임에 두 칸을 나는 탄이 얇은 벽을 건너뛰었다. 지나는 칸을 차례로 밟아 처음 만난 벽 면에서 멈춘다
 */
SW_TEST_CASE( ActionCombatSimulationTest, FastShotStopsAtTheThinWall )
{
    sw::PlatformTileMap map;
    SW_REQUIRE_TRUE( map.loadFromDetachedText( "      \n  #   \n      \n", 1.0f, sw::float2{ 0.0f, 0.0f } ) );
    const sw::optional<sw::PlatformTileMap::Hit> right = map.findSolidOnSegment( sw::float2{ 0.5f, 1.5f }, sw::float2{ 5.5f, 1.5f } );
    SW_REQUIRE_TRUE( right.has_value() );
    SW_EXPECT_NEAR( 2.0f, right->_position._x, kRigTolerance );
    SW_EXPECT_NEAR( -1.0f, right->_normal._x, kRigTolerance );
    const sw::optional<sw::PlatformTileMap::Hit> down = map.findSolidOnSegment( sw::float2{ 2.5f, 2.5f }, sw::float2{ 2.5f, 0.5f } );
    SW_REQUIRE_TRUE( down.has_value() );
    SW_EXPECT_NEAR( 2.0f, down->_position._y, kRigTolerance );
    SW_EXPECT_NEAR( 1.0f, down->_normal._y, kRigTolerance );
    SW_EXPECT_FALSE( map.findSolidOnSegment( sw::float2{ 0.5f, 2.5f }, sw::float2{ 5.5f, 2.5f } ).has_value() );    // 벽 위를 지난다
    SW_EXPECT_FALSE( map.findSolidOnSegment( sw::float2{ 0.5f, 0.5f }, sw::float2{ 0.5f, -500.0f } ).has_value() ); // 아래쪽 밖은 구덩이다
    const sw::optional<sw::PlatformTileMap::Hit> inside = map.findSolidOnSegment( sw::float2{ 2.5f, 1.5f }, sw::float2{ 5.5f, 1.5f } );
    SW_REQUIRE_TRUE( inside.has_value() );
    SW_EXPECT_NEAR( 0.0f, inside->_normal.getLength(), kRigTolerance );

    sw::ActionPlatformerCatalog catalog;
    sw::MoveCatalog             moves;
    SW_REQUIRE_TRUE( ActionCombatSimulationTestUtil::loadRigData( catalog, moves ) );
    sw::ActionPlatformerCombatSimulation rig{ catalog, moves };
    (void)rig.spawnProjectile( ActionCombatSimulationTestUtil::makeShot( sw::float2{ 1.5f, 1.5f }, sw::float2{ 120.0f, 0.0f } ) ); // 한 프레임에 1.5 → 3.5
    rig.advanceFrame( map, kRigPlayer );
    SW_EXPECT_TRUE( rig.getProjectiles().empty() );
}

/**
 * @brief [ActionCombatSimulationTest] 결함: 탄의 끝 자리만 봐 한 프레임에 몸을 지나친 탄이 맞지 않았다. 지난 길이 몸에 닿으면 맞고, 몸을 지난 뒤 같은 프레임에 벽에서 끝난 탄도 맞으며 한 번만 맞는다
 */
SW_TEST_CASE( ActionCombatSimulationTest, FastShotHitsTheBodyItPassed )
{
    sw::ActionPlatformerCatalog catalog;
    sw::MoveCatalog             moves;
    SW_REQUIRE_TRUE( ActionCombatSimulationTestUtil::loadRigData( catalog, moves ) );
    sw::ActionPlatformerCombatSimulation rig{ catalog, moves };
    sw::vector<sw::ProjectileState>      listHit;
    (void)rig.spawnProjectile( ActionCombatSimulationTestUtil::makeShot( sw::float2{ 5.0f, 0.0f }, sw::float2{ -600.0f, 0.0f } ) ); // 한 프레임에 5 → -5
    rig.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer );
    SW_EXPECT_EQUAL( 0, rig.takeProjectileHits( sw::kEnemyTeam, sw::float2{ 0.0f, 1.0f }, 0.5f, listHit ) );
    SW_EXPECT_EQUAL( 1, rig.takeProjectileHits( sw::kEnemyTeam, kRigPlayer, 0.5f, listHit ) );
    SW_EXPECT_TRUE( rig.getProjectiles().empty() );

    sw::PlatformTileMap map;
    SW_REQUIRE_TRUE( map.loadFromDetachedText( "      \n    # \n      \n", 1.0f, sw::float2{ 0.0f, 0.0f } ) );
    const sw::float2 body{ 2.5f, 1.5f };
    (void)rig.spawnProjectile( ActionCombatSimulationTestUtil::makeShot( sw::float2{ 0.5f, 1.5f }, sw::float2{ 300.0f, 0.0f } ) ); // 한 프레임에 0.5 → 벽(4)
    rig.advanceFrame( map, kRigPlayer );
    SW_EXPECT_TRUE( rig.getProjectiles().empty() );
    SW_EXPECT_EQUAL( 1, rig.takeProjectileHits( sw::kEnemyTeam, body, 0.5f, listHit ) );
    SW_EXPECT_EQUAL( 0, rig.takeProjectileHits( sw::kEnemyTeam, body, 0.5f, listHit ) );
}

/**
 * @brief [ActionCombatSimulationTest] 결함: 쓰러진 뒤 다시 선 몸이 옛 휘두름을 이어 갔다. 동작을 끊으면 기술 · 기억한 공격 · 패리 · 히트스톱이 사라지고 날던 탄은 그대로다
 */
SW_TEST_CASE( ActionCombatSimulationTest, CancelActionsDropsTheSwingAndKeepsShots )
{
    sw::ActionPlatformerCatalog catalog;
    sw::MoveCatalog             moves;
    SW_REQUIRE_TRUE( ActionCombatSimulationTestUtil::loadRigData( catalog, moves ) );
    sw::ActionPlatformerCombatSimulation rig{ catalog, moves };
    SW_REQUIRE_TRUE( rig.initialize( kSword ) );
    (void)rig.spawnProjectile( ActionCombatSimulationTestUtil::makeShot( sw::float2{ 50.0f, 0.0f }, sw::float2{} ) );
    rig.pressAttack();
    rig.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer );
    rig.pressAttack();
    rig.pressGuard();
    rig.onMeleeContact( false );
    rig.cancelActions();
    SW_EXPECT_FALSE( rig.isFrozen() );
    SW_EXPECT_FALSE( ActionCombatSimulationTestUtil::isParryActive( rig ) );
    rig.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer );
    SW_EXPECT_FALSE( rig.getTimeline().isPlaying() );
    SW_EXPECT_EQUAL( size_t( 1 ), rig.getProjectiles().size() );
}

/**
 * @brief [ActionCombatSimulationTest] 맞은 탄 꺼내기는 그 편만, 반경 경계를 포함해 꺼내고 결과 목록을 먼저 비운다. 결함: 음수 반경이 제곱되어 양수처럼 맞았다
 */
SW_TEST_CASE( ActionCombatSimulationTest, TakeHitsFiltersTeamAndRadius )
{
    sw::ActionPlatformerCatalog catalog;
    sw::MoveCatalog             moves;
    SW_REQUIRE_TRUE( ActionCombatSimulationTestUtil::loadRigData( catalog, moves ) );
    sw::ActionPlatformerCombatSimulation rig{ catalog, moves };
    (void)rig.spawnProjectile( ActionCombatSimulationTestUtil::makeShot( sw::float2{ 3.0f, 4.0f }, sw::float2{ 0.0f, 0.0f } ) );                  // 거리 5
    (void)rig.spawnProjectile( ActionCombatSimulationTestUtil::makeShot( sw::float2{ 6.0f, 0.0f }, sw::float2{ 0.0f, 0.0f } ) );                  // 거리 6
    (void)rig.spawnProjectile( ActionCombatSimulationTestUtil::makeShot( sw::float2{ 1.0f, 0.0f }, sw::float2{ 0.0f, 0.0f }, sw::kPlayerTeam ) ); // 다른 편

    sw::vector<sw::ProjectileState> listHit;
    listHit.push_back( sw::ProjectileState{} );
    SW_EXPECT_EQUAL( 0, rig.takeProjectileHits( sw::kEnemyTeam, kRigPlayer, -10.0f, listHit ) );
    SW_EXPECT_TRUE( listHit.empty() );
    SW_EXPECT_EQUAL( size_t( 3 ), rig.getProjectiles().size() );

    SW_EXPECT_EQUAL( 1, rig.takeProjectileHits( sw::kEnemyTeam, kRigPlayer, 5.0f, listHit ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), listHit.size() );
    SW_EXPECT_NEAR( 3.0f, listHit[0]._position._x, kRigTolerance );
    SW_EXPECT_EQUAL( size_t( 2 ), rig.getProjectiles().size() );

    SW_EXPECT_EQUAL( 1, rig.takeProjectileHits( sw::kPlayerTeam, sw::float2{ 1.0f, 0.0f }, 0.0f, listHit ) ); // 반경 0 은 정확히 그 자리
    SW_EXPECT_TRUE( ActionCombatSimulationTestUtil::isTeam( listHit[0], sw::kPlayerTeam ) );
}

/**
 * @brief [ActionCombatSimulationTest] 총은 알마다 내 편 탄을 겨눈 쪽으로 내고(탄속 · 피해 · 사거리는 장전한 탄), 쿨다운 · 빈 탄창 · 미장비를 알린다. 길이 0 인 겨냥은 오른쪽이다. 광선 탄(속도 0)은 2D 총에 넣지 않는다
 */
SW_TEST_CASE( ActionCombatSimulationTest, GunSpawnsPelletsAndReportsWhyItCannot )
{
    sw::ActionPlatformerCatalog catalog;
    sw::MoveCatalog             moves;
    SW_REQUIRE_TRUE( ActionCombatSimulationTestUtil::loadRigData( catalog, moves ) );
    sw::ActionPlatformerCombatSimulation rig{ catalog, moves };
    SW_EXPECT_TRUE( rig.fireGun( sw::float2{ 1.0f, 2.0f }, sw::float2{ 0.0f, 5.0f }, true ) == sw::WeaponFireResult::OutOfAmmo );
    SW_EXPECT_TRUE( rig.getProjectiles().empty() );

    sw::ProjectileDef ray = ActionCombatSimulationTestUtil::makePellet();
    ray._speed            = 0.0f;
    SW_EXPECT_LOG( "ActionPlatformerCombatSimulation.GunNeedsFlyingProjectile" );
    SW_EXPECT_FALSE( rig.equipGun( ActionCombatSimulationTestUtil::makeShotgun(), ray, 0, sw::WorldSeed::makeFixed( 1u ) ) );

    SW_REQUIRE_TRUE( rig.equipGun( ActionCombatSimulationTestUtil::makeShotgun(), ActionCombatSimulationTestUtil::makePellet(), 0, sw::WorldSeed::makeFixed( 1u ) ) );
    SW_EXPECT_TRUE( rig.fireGun( sw::float2{ 1.0f, 2.0f }, sw::float2{ 0.0f, 5.0f }, true ) == sw::WeaponFireResult::Fired );
    const sw::vector<sw::ProjectileState>& listShot = rig.getProjectiles();
    SW_REQUIRE_EQUAL( size_t( 3 ), listShot.size() );
    SW_EXPECT_NEAR( 1.0f, listShot[0]._position._x, kRigTolerance );
    SW_EXPECT_NEAR( 0.0f, listShot[0]._velocity._x, kRigTolerance );
    SW_EXPECT_NEAR( 30.0f, listShot[0]._velocity._y, kRigTolerance );
    SW_EXPECT_NEAR( 7.0f, listShot[0]._damage, kRigTolerance );
    SW_EXPECT_NEAR( 60.0f, listShot[0]._range, kRigTolerance );
    SW_EXPECT_TRUE( ActionCombatSimulationTestUtil::isTeam( listShot[0], sw::kPlayerTeam ) );
    SW_EXPECT_NOT_EQUAL( listShot[0]._id, listShot[1]._id );

    SW_EXPECT_TRUE( rig.fireGun( sw::float2{}, sw::float2{ 1.0f, 0.0f }, true ) == sw::WeaponFireResult::Cooling );
    SW_EXPECT_EQUAL( size_t( 3 ), listShot.size() );

    for ( int32 frame = 0; frame < 7; ++frame ) // 간격 0.1 초 = 6 프레임 + 여유
    {
        rig.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer );
    }
    SW_EXPECT_TRUE( rig.fireGun( sw::float2{}, sw::float2{ 0.0f, 0.0f }, true ) == sw::WeaponFireResult::Fired );
    SW_REQUIRE_EQUAL( size_t( 6 ), listShot.size() );
    SW_EXPECT_NEAR( 30.0f, listShot[5]._velocity._x, kRigTolerance );

    for ( int32 frame = 0; frame < 7; ++frame )
    {
        rig.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer );
    }
    SW_EXPECT_TRUE( rig.fireGun( sw::float2{}, sw::float2{ 1.0f, 0.0f }, true ) == sw::WeaponFireResult::OutOfAmmo ); // 탄창 2 를 다 썼고 예비가 없다

    sw::vector<sw::ActionPlatformerCombatEvent> listEvent;
    rig.pollEvents( listEvent );
    SW_EXPECT_EQUAL( 2, sw::VectorUtil::countBy<&sw::ActionPlatformerCombatEvent::_type>( listEvent, sw::ActionPlatformerCombatEventType::GunFired ) );
}

/**
 * @brief [ActionCombatSimulationTest] 쓰고 읽은 판은 원본과 같이 굴러간다(기술 진행 · 탄 · 총). 초기화 전 · 모르는 콤보 · 총 장비가 다른 쪽은 거절한다
 */
SW_TEST_CASE( ActionCombatSimulationTest, StateRoundTripResumesIdentically )
{
    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kRigCatalogXML, "ActionCombatSimulationTest" ) );
    sw::MoveCatalog moves;
    SW_REQUIRE_TRUE( moves.loadFromDetachedText( kRigMoveXML, "ActionCombatSimulationTest" ) );

    sw::ActionPlatformerCombatSimulation original{ catalog, moves };
    SW_REQUIRE_TRUE( original.initialize( kSword ) );
    const sw::WeaponDef     gun    = ActionCombatSimulationTestUtil::makeShotgun();
    const sw::ProjectileDef pellet = ActionCombatSimulationTestUtil::makePellet();
    SW_REQUIRE_TRUE( original.equipGun( gun, pellet, 0, sw::WorldSeed::makeFixed( 1u ) ) );
    original.pressAttack();
    original.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer );
    original.pressGuard();
    SW_REQUIRE_TRUE( original.fireGun( sw::float2{}, sw::float2{ 1.0f, 0.0f }, true ) == sw::WeaponFireResult::Fired );

    sw::Archive written;
    original.writeState( written );

    static_assert( std::is_default_constructible_v<sw::ActionPlatformerCombatSimulation> == false, "ActionPlatformerCombatSimulation 은 카탈로그와 함께만 만든다" );
    sw::ActionPlatformerCombatSimulation noGun{ catalog, moves };
    SW_REQUIRE_TRUE( noGun.initialize( kSword ) );
    sw::Archive forNoGun( written.getData(), written.getSize() );
    SW_EXPECT_FALSE( noGun.readState( forNoGun ) );

    sw::MoveCatalog otherMoves; // 콤보 sword 가 없는 기술 표
    SW_REQUIRE_TRUE( otherMoves.loadFromDetachedText( R"(<MoveCatalog><Move id="slash1" startup="2" active="1" recovery="4"/></MoveCatalog>)", "ActionCombatSimulationTest" ) );
    sw::ActionPlatformerCombatSimulation otherCombo{ catalog, otherMoves };
    SW_EXPECT_FALSE( otherCombo.initialize( kSword ) );
    SW_REQUIRE_TRUE( otherCombo.equipGun( gun, pellet, 0, sw::WorldSeed::makeFixed( 1u ) ) );
    sw::Archive forOther( written.getData(), written.getSize() );
    SW_EXPECT_FALSE( otherCombo.readState( forOther ) );

    sw::ActionPlatformerCombatSimulation restored{ catalog, moves };
    SW_REQUIRE_TRUE( restored.initialize( kLong ) );
    SW_REQUIRE_TRUE( restored.equipGun( gun, pellet, 0, sw::WorldSeed::makeFixed( 1u ) ) );
    sw::Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );

    SW_EXPECT_EQUAL( ActionCombatSimulationTestUtil::getComboIndex( original ), ActionCombatSimulationTestUtil::getComboIndex( restored ) );
    SW_EXPECT_EQUAL( ActionCombatSimulationTestUtil::getGun( original ).getMagazineAmmo(), ActionCombatSimulationTestUtil::getGun( restored ).getMagazineAmmo() );
    for ( int32 frame = 0; frame < 4; ++frame )
    {
        original.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer );
        restored.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer );
        SW_EXPECT_EQUAL( original.getTimeline().getFrame(), restored.getTimeline().getFrame() );
        SW_EXPECT_TRUE( ActionCombatSimulationTestUtil::isParryActive( original ) == ActionCombatSimulationTestUtil::isParryActive( restored ) );
        SW_REQUIRE_EQUAL( original.getProjectiles().size(), restored.getProjectiles().size() );
        SW_EXPECT_NEAR( original.getProjectiles()[0]._position._x, restored.getProjectiles()[0]._position._x, kRigTolerance );
    }

    // 다음 탄 id 도 이어진다
    const uint32 nextOriginal = original.spawnProjectile( sw::ProjectileState{} );
    const uint32 nextRestored = restored.spawnProjectile( sw::ProjectileState{} );
    SW_EXPECT_EQUAL( nextOriginal, nextRestored );
}

/**
 * @brief [ActionCombatSimulationTest] 결함: 다음 id 이상인 탄 id(새 탄과 겹친다)와 NaN · 무한 수치의 탄을 받아들였다. 편 · 표시 범위와 잘린 바이트까지 거절하고 지금 상태를 그대로 둔다
 */
SW_TEST_CASE( ActionCombatSimulationTest, ReadRejectsBrokenProjectiles )
{
    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kRigCatalogXML, "ActionCombatSimulationTest" ) );
    sw::MoveCatalog moves;
    SW_REQUIRE_TRUE( moves.loadFromDetachedText( kRigMoveXML, "ActionCombatSimulationTest" ) );

    sw::ActionPlatformerCombatSimulation source{ catalog, moves };
    SW_REQUIRE_TRUE( source.initialize( kSword ) );
    (void)source.spawnProjectile( ActionCombatSimulationTestUtil::makeShot( sw::float2{ 1.0f, 1.0f }, sw::float2{ 1.0f, 0.0f } ) );
    sw::Archive written;
    source.writeState( written );

    // 투사체는 리플렉션 머리 바로 뒤 첫 칸이다: 다음 id(4) 수(4), 탄 한 줄(빈 정의 이름이라 `kStateOffsetNameLength` 바이트). 칸 자리는 탄 끝에서 잰 `kStateOffset*` 를 쓴다.
    using ProjectileAt         = sw::ProjectileSimulation;
    const size_t size          = static_cast<size_t>( written.getSize() );
    const size_t projectileEnd = sw::StateIO::kReflectedHeaderBytes + 4 + 4 + ProjectileAt::kStateOffsetNameLength;
    SW_REQUIRE_TRUE( size > projectileEnd );
    uint32 writtenID = 0;
    sw::Memory::copy( &writtenID, written.getData() + projectileEnd - ProjectileAt::kStateOffsetID, sizeof( writtenID ) );
    SW_REQUIRE_EQUAL( uint32( 1 ), writtenID ); // 자리 계산이 맞는지 본다 — 틀리면 아래 거절이 다른 까닭으로 거짓 통과한다

    sw::ActionPlatformerCombatSimulation target{ catalog, moves };
    SW_REQUIRE_TRUE( target.initialize( kSword ) );
    const auto expectRejected = [&]( size_t offsetFromEnd, const void* pValue, size_t valueSize )
    {
        sw::vector<uint8> listByte( written.getData(), written.getData() + size );
        sw::Memory::copy( listByte.data() + projectileEnd - offsetFromEnd, pValue, valueSize );
        sw::Archive reading( listByte.data(), listByte.size() );
        SW_EXPECT_FALSE( target.readState( reading ) );
        SW_EXPECT_TRUE( target.getProjectiles().empty() );
    };

    const uint32  idAtNext         = 2; // 다음 id 와 같다(원본의 탄은 1 번)
    const int32   badTeam          = 2;
    const uint8   badFlags         = 2; // 살아 있지 않다
    const float32 nan              = std::numeric_limits<float32>::quiet_NaN();
    const float32 infinity         = std::numeric_limits<float32>::infinity();
    const float32 depth            = 1.0f; // 화면 평면 밖
    const int64   negativeLifetime = -1;   // 나노초
    expectRejected( ProjectileAt::kStateOffsetID, &idAtNext, sizeof( idAtNext ) );
    expectRejected( ProjectileAt::kStateOffsetTeam, &badTeam, sizeof( badTeam ) );
    expectRejected( ProjectileAt::kStateOffsetFlags, &badFlags, sizeof( badFlags ) );
    expectRejected( ProjectileAt::kStateOffsetPosition, &nan, sizeof( nan ) );                           // 위치 X
    expectRejected( ProjectileAt::kStateOffsetPosition - 8, &depth, sizeof( depth ) );                   // 위치 Z
    expectRejected( ProjectileAt::kStateOffsetVelocity, &infinity, sizeof( infinity ) );                 // 속도 X
    expectRejected( ProjectileAt::kStateOffsetDamage, &nan, sizeof( nan ) );                             // 피해
    expectRejected( ProjectileAt::kStateOffsetLifetime, &negativeLifetime, sizeof( negativeLifetime ) ); // 수명

    sw::Archive truncated( written.getData(), written.getSize() - 1 );
    SW_EXPECT_FALSE( target.readState( truncated ) );
    SW_EXPECT_TRUE( target.getProjectiles().empty() );

    sw::Archive whole( written.getData(), written.getSize() );
    SW_EXPECT_TRUE( target.readState( whole ) );
    SW_EXPECT_EQUAL( size_t( 1 ), target.getProjectiles().size() );
}

/**
 * @brief [ActionCombatSimulationTest] 결정성: 콤보 · 패리 · 퍼지는 총 · 적 탄 · 맞은 탄 꺼내기를 걸음 번호로 넣으면 두 판의 상태 바이트가 같고, 중간 세이브를 읽어 이어 돌려도 같다
 */
SW_TEST_CASE( ActionCombatSimulationTest, CombatDeterminism )
{
    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kRigCatalogXML, "ActionCombatSimulationTest" ) );
    sw::MoveCatalog moves;
    SW_REQUIRE_TRUE( moves.loadFromDetachedText( kRigMoveXML, "ActionCombatSimulationTest" ) );
    sw::WeaponDef gun              = ActionCombatSimulationTestUtil::makeShotgun();
    gun._maxSpread                 = sw::Radians::fromRadians( 0.3f );
    gun._spreadPerShot             = sw::Radians::fromRadians( 0.1f );
    gun._maxReserveAmmo            = 40;
    const sw::ProjectileDef pellet = ActionCombatSimulationTestUtil::makePellet();

    const auto makeRig = [&]() -> sw::unique_ptr<sw::ActionPlatformerCombatSimulation>
    {
        sw::unique_ptr<sw::ActionPlatformerCombatSimulation> pRig = sw::make_unique<sw::ActionPlatformerCombatSimulation>( catalog, moves );
        const bool                                           bOk  = pRig->initialize( kSword ) && pRig->equipGun( gun, pellet, 40, sw::WorldSeed::makeFixed( 7u ) );
        return bOk ? std::move( pRig ) : nullptr;
    };
    const auto step = []( sw::ActionPlatformerCombatSimulation& rig, int32 stepIndex )
    {
        if ( stepIndex % 5 == 0 )
            rig.pressAttack();
        if ( stepIndex % 11 == 4 )
            rig.pressGuard();
        if ( stepIndex % 9 == 2 )
            (void)rig.fireGun( kRigPlayer, sw::float2{ 1.0f, static_cast<float32>( stepIndex % 3 ) - 1.0f }, true );
        if ( stepIndex % 13 == 6 )
            (void)rig.spawnProjectile( ActionCombatSimulationTestUtil::makeShot( sw::float2{ 1.5f, 0.0f }, sw::float2{ -3.0f, 0.0f } ) );
        if ( stepIndex % 7 == 3 )
        {
            sw::vector<sw::ProjectileState> listHit;
            (void)rig.takeProjectileHits( sw::kEnemyTeam, kRigPlayer, 0.5f, listHit );
        }
        rig.advanceFrame( ActionCombatSimulationTestUtil::getOpenMap(), kRigPlayer );
    };
    SW_EXPECT_TRUE( sw::StateBytesTestUtil::isDeterministicMade<sw::ActionPlatformerCombatSimulation>( makeRig, step, 180 ) );
}

SW_TEST_FILE_END()
