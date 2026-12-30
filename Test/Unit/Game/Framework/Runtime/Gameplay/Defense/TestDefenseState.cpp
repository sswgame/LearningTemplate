// DefenseStateTest — 공용 방어 판정: 패리 · 저스트 가드 창, 위험 공격 되받기, 정면 각, 가드 불가, 높이와 자세, 가드 게이지와 브레이크, 반격 한 번, 투사체 반사, 장비 · 성장 배율, 읽기(nogpu).
#include "pch.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Game/Framework/Runtime/Character/Combat/Health/RegenGauge.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileSimulation.h"
#include "Game/Framework/Runtime/Gameplay/Defense/DefenseState.h"

#include "Foundation/Reflection/ReflectionValidation.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ValidationContextTestAccess.h"

SW_TEST_FILE_BEGIN( TestDefenseState )

using namespace sw;

namespace
{
    // 시간은 2 의 거듭제곱 분수라 float 오차가 없다. 패리 창 0.125, 저스트 가드 창 0.25.
    constexpr const utf8* kDefenseXML = R"(<Defense guardArc="180" guardCost="2" guardChip="0.25" guardPoise="0.5" guardBreakTime="1" justGuardChip="0" riposteMultiplier="3" riposteTime="0.5" reflectRadius="2" reflectTime="0.25" reflectSpeed="2" reflectDamage="3">
  <Parry><Window grade="Perfect" early="0.125" late="0"/></Parry>
  <JustGuard><Window grade="Just" early="0.25" late="0"/></JustGuard>
  <Cue type="Parried" hitstop="0.125" sound="Parry"/>
</Defense>)";

    [[nodiscard]] bool loadDefense( DefenseRules& rules, const utf8* pXML )
    {
        XMLDocument       document;
        ValidationContext context( "DefenseStateTest" );
        if ( document.parse( pXML ) == false )
            return false;
        auto [read, bRead] = XMLFields::readProperties<DefenseRules>( document.getRoot( "Defense" ), context );
        rules              = std::move( read );
        return bRead;
    }

    DefenseState::Attack makeAttack( float32 damage, AttackHeight height = AttackHeight::Mid )
    {
        DefenseState::Attack attack;
        attack._damage = damage;
        attack._height = height;
        return attack;
    }
} // namespace

/** @brief [DefenseStateTest] 패리 창 안 누름은 피해 없이 반격 창을 열고 한 번만 쓰며, 패리 창을 지나면 저스트 가드, 그것도 지나면 그냥 가드다 */
SW_TEST_CASE( DefenseStateTest, PressAgePicksParryThenJustGuardThenGuard )
{
    DefenseRules rules;
    SW_REQUIRE_TRUE( loadDefense( rules, kDefenseXML ) );
    SW_REQUIRE_NOT_NULL( rules.findCue( DefenseType::Parried ) );
    DefenseState defense;
    defense.setStance( DefenseStance::Standing );

    defense.pressGuard( rules );
    defense.update( rules, GameSeconds{ 0.125f } );
    const DefenseResult parried = defense.resolve( rules, makeAttack( 8.0f ), nullptr );
    SW_EXPECT_TRUE( parried._type == DefenseType::Parried );
    SW_EXPECT_EQUAL( hashed_string( "Perfect" ), parried._grade );
    SW_EXPECT_NEAR( 0.0f, parried._damageScale, 0.0001f );
    SW_EXPECT_NEAR( 3.0f, defense.takeRiposte( rules ), 0.0001f );
    SW_EXPECT_NEAR( 1.0f, defense.takeRiposte( rules ), 0.0001f );
    SW_EXPECT_TRUE( defense.resolve( rules, makeAttack( 8.0f ), nullptr )._type == DefenseType::Blocked ); // 누름은 한 번만

    defense.pressGuard( rules );
    defense.update( rules, GameSeconds{ 0.25f } );
    SW_EXPECT_TRUE( defense.resolve( rules, makeAttack( 8.0f ), nullptr )._type == DefenseType::JustBlocked );

    defense.pressGuard( rules );
    defense.update( rules, GameSeconds{ 0.5f } );
    const DefenseResult blocked = defense.resolve( rules, makeAttack( 8.0f ), nullptr );
    SW_EXPECT_TRUE( blocked._type == DefenseType::Blocked );
    SW_EXPECT_NEAR( 0.25f, blocked._damageScale, 0.0001f );
    SW_EXPECT_NEAR( 0.5f, blocked._poiseScale, 0.0001f );
}

/** @brief [DefenseStateTest] 등 뒤와 가드 불가는 막지 못하고, 앉으면 상단을 피하며 하단을 막는다 */
SW_TEST_CASE( DefenseStateTest, FacingUnblockableAndHeight )
{
    DefenseRules rules;
    SW_REQUIRE_TRUE( loadDefense( rules, kDefenseXML ) );
    DefenseState defense;
    defense.setStance( DefenseStance::Standing );

    DefenseState::Attack behind = makeAttack( 1.0f );
    behind._facingDot    = -1.0f;
    defense.pressGuard( rules );
    SW_EXPECT_TRUE( defense.resolve( rules, behind, nullptr )._type == DefenseType::Hit );

    DefenseState::Attack unblockable = makeAttack( 1.0f );
    unblockable._bUnblockable = SW_TRUE;
    DefenseState guarding;
    guarding.setStance( DefenseStance::Standing );
    SW_EXPECT_TRUE( guarding.resolve( rules, unblockable, nullptr )._type == DefenseType::Hit );
    SW_EXPECT_TRUE( guarding.resolve( rules, makeAttack( 1.0f, AttackHeight::Low ), nullptr )._type == DefenseType::Hit );
    guarding.setStance( DefenseStance::Crouching );
    SW_EXPECT_TRUE( guarding.resolve( rules, makeAttack( 1.0f, AttackHeight::Low ), nullptr )._type == DefenseType::Blocked );
    SW_EXPECT_TRUE( guarding.resolve( rules, makeAttack( 1.0f, AttackHeight::High ), nullptr )._type == DefenseType::Evaded );
}

/** @brief [DefenseStateTest] 위험 공격은 정해진 움직임으로만 되받고, 되받으면 피해 없이 반격 창이 열린다. 평범한 공격은 움직임으로 되받지 못한다 */
SW_TEST_CASE( DefenseStateTest, PerilousAttackNeedsItsOwnCounterMove )
{
    DefenseRules rules;
    SW_REQUIRE_TRUE( loadDefense( rules, kDefenseXML ) );
    DefenseState defense;
    defense.setStance( DefenseStance::Standing );

    DefenseState::Attack thrust = makeAttack( 8.0f );
    thrust._bUnblockable = SW_TRUE;
    thrust._counter      = CounterMove::StepIn;
    SW_EXPECT_TRUE( defense.resolve( rules, thrust, nullptr )._type == DefenseType::Hit );
    thrust._move = CounterMove::Jump;
    SW_EXPECT_TRUE( defense.resolve( rules, thrust, nullptr )._type == DefenseType::Hit );
    SW_EXPECT_FALSE( defense.isRiposteReady() );
    thrust._move                  = CounterMove::StepIn;
    const DefenseResult countered = defense.resolve( rules, thrust, nullptr );
    SW_EXPECT_TRUE( countered._type == DefenseType::Countered );
    SW_EXPECT_NEAR( 0.0f, countered._damageScale, 0.0001f );
    SW_EXPECT_NEAR( 3.0f, defense.takeRiposte( rules ), 0.0001f );

    DefenseState::Attack plain = makeAttack( 8.0f );
    plain._move         = CounterMove::StepIn;
    SW_EXPECT_TRUE( defense.resolve( rules, plain, nullptr )._type == DefenseType::Blocked );
}

/** @brief [DefenseStateTest] 게이지가 모자라면 가드가 깨져 남은 것을 비우고, 깨진 시간 동안은 막지 못한다. 비용 배율은 장비 · 성장의 입구다 */
SW_TEST_CASE( DefenseStateTest, GuardGaugeBreaks )
{
    DefenseRules rules;
    SW_REQUIRE_TRUE( loadDefense( rules, kDefenseXML ) );
    RegenGauge   gauge; // 최대 100
    DefenseState defense;
    defense.setStance( DefenseStance::Standing );

    SW_EXPECT_TRUE( defense.resolve( rules, makeAttack( 30.0f ), &gauge )._type == DefenseType::Blocked );
    SW_EXPECT_NEAR( 40.0f, gauge.getValue(), 0.001f ); // 30 × 2
    defense.setModifiers( 1.0f, 0.5f );
    SW_EXPECT_TRUE( defense.resolve( rules, makeAttack( 30.0f ), &gauge )._type == DefenseType::Blocked );
    SW_EXPECT_NEAR( 10.0f, gauge.getValue(), 0.001f ); // 30 × 2 × 0.5
    SW_EXPECT_TRUE( defense.resolve( rules, makeAttack( 30.0f ), &gauge )._type == DefenseType::GuardBroken );
    SW_EXPECT_NEAR( 0.0f, gauge.getValue(), 0.001f );
    SW_EXPECT_TRUE( defense.isGuardBroken() );
    SW_EXPECT_TRUE( defense.resolve( rules, makeAttack( 1.0f ), &gauge )._type == DefenseType::Hit );
    defense.update( rules, GameSeconds{ 1.0f } );
    SW_EXPECT_FALSE( defense.isGuardBroken() );
}

/** @brief [DefenseStateTest] 반사 창 동안 반경 안의 탄만 편을 바꿔 되받아친다. 창 배율은 창을 늘린다 */
SW_TEST_CASE( DefenseStateTest, ReflectAndWindowScale )
{
    DefenseRules rules;
    SW_REQUIRE_TRUE( loadDefense( rules, kDefenseXML ) );
    DefenseState    defense;
    ProjectileState projectile;
    projectile._velocity = float3{ 4.0f, 0.0f, 0.0f };
    projectile._damage   = 2.0f;
    projectile._position = float3{ 5.0f, 0.0f, 0.0f };

    defense.pressGuard( rules );
    SW_EXPECT_FALSE( defense.tryReflect( rules, projectile, float3{}, 7 ) ); // 반경 밖
    projectile._position = float3{ 1.0f, 0.0f, 0.0f };
    SW_EXPECT_TRUE( defense.tryReflect( rules, projectile, float3{}, 7 ) );
    SW_EXPECT_EQUAL( 7, projectile._team );
    SW_EXPECT_NEAR( -8.0f, projectile._velocity._x, 0.001f );
    SW_EXPECT_NEAR( 6.0f, projectile._damage, 0.001f );
    defense.update( rules, GameSeconds{ 0.25f } );
    SW_EXPECT_FALSE( defense.tryReflect( rules, projectile, float3{}, 7 ) );

    DefenseState wide;
    wide.setModifiers( 2.0f, 1.0f );
    wide.pressGuard( rules );
    wide.update( rules, GameSeconds{ 0.25f } ); // 패리 창 0.125 × 2
    SW_EXPECT_TRUE( wide.resolve( rules, makeAttack( 1.0f ), nullptr )._type == DefenseType::Parried );
}

/** @brief [DefenseStateTest] 턴제 타이밍 방어: 가드 자세 없이도 저스트 가드이고, 방어 중이면 두 비율이 곱해진다. 모르는 원소는 거절한다 */
SW_TEST_CASE( DefenseStateTest, TimedGuardWithoutStanceAndUnknownElement )
{
    DefenseRules rules;
    SW_REQUIRE_TRUE( loadDefense( rules, R"(<Defense guardChip="0.5" justGuardChip="0.5" justGuardNeedsGuard="false"><JustGuard><Window grade="Just" early="0.25" late="0.25"/></JustGuard></Defense>)" ) );
    DefenseState alone;
    alone.pressGuard( rules, -0.125f ); // 닿은 뒤에 누름
    SW_EXPECT_NEAR( 0.5f, alone.resolve( rules, makeAttack( 1.0f ), nullptr )._damageScale, 0.0001f );
    DefenseState both;
    both.setStance( DefenseStance::Standing );
    both.pressGuard( rules );
    SW_EXPECT_NEAR( 0.25f, both.resolve( rules, makeAttack( 1.0f ), nullptr )._damageScale, 0.0001f );

    XMLDocument document;
    SW_REQUIRE_TRUE( document.parse( R"(<Defense><Parri/></Defense>)" ) );
    ValidationContext context( "DefenseStateTest" );
    SW_EXPECT_FALSE( XMLFields::readProperties<DefenseRules>( document.getRoot( "Defense" ), context )._bValid );
    SW_EXPECT_EQUAL( uint32{ 1 }, ValidationContextTestAccess::countWithLogID( context, "Xml.UnknownElement" ) );
}

/** @brief [DefenseStateTest] 방향 방어는 가드 방향이 다르면 패리 · 저스트 가드 · 가드가 모두 안 되고, 방향 없는 공격은 그대로 받는다 */
SW_TEST_CASE( DefenseStateTest, DirectionalGuardNeedsTheSameSide )
{
    DefenseRules rules;
    SW_REQUIRE_TRUE( loadDefense( rules, R"(<Defense directionalGuard="true" guardChip="0.25"><Parry><Window grade="Perfect" early="0.125" late="0"/></Parry></Defense>)" ) );
    DefenseState defense;
    defense.setStance( DefenseStance::Standing );
    defense.setGuardDirection( AttackDirection::Left );

    DefenseState::Attack attack = makeAttack( 4.0f );
    attack._direction    = AttackDirection::Right;
    defense.pressGuard( rules );
    SW_EXPECT_TRUE( defense.resolve( rules, attack, nullptr )._type == DefenseType::Hit );

    attack._direction = AttackDirection::Left;
    defense.pressGuard( rules );
    SW_EXPECT_TRUE( defense.resolve( rules, attack, nullptr )._type == DefenseType::Parried );
    SW_EXPECT_TRUE( defense.resolve( rules, attack, nullptr )._type == DefenseType::Blocked );
    attack._direction = AttackDirection::None;
    SW_EXPECT_TRUE( defense.resolve( rules, attack, nullptr )._type == DefenseType::Blocked );
}

SW_TEST_FILE_END()
