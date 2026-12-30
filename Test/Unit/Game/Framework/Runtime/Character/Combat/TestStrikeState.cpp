// StrikeStateTest — 공용 타격 판정: 방향 · 부위 배율, 카운터 창, 절단 · 파괴 · 상처, 갈무리, 일격 처치, 실드 수 · 강타 붕괴 게이지, 낮은 체력의 게이지 회복(nogpu).
#include "pch.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Game/Framework/Runtime/Character/Combat/Health/HealthStateMachine.h"
#include "Game/Framework/Runtime/Character/Combat/StrikeState.h"

#include "Foundation/Reflection/ReflectionValidation.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestStrikeState )

using namespace sw;

namespace
{
    constexpr const utf8* kStrikeXML = R"(<Strike backDamageScale="2" backPoiseScale="3" counterWindow="0.25" counterPoiseScale="4" executionMarks="2">
  <Part name="head" zone="High" damageScale="1.5" breakHealth="30" woundHealth="20" woundDamageScale="2"/>
  <Part name="tail" zone="Back" severHealth="20" carveTable="tail" carveCount="1"/>
</Strike>)";

    [[nodiscard]] bool loadStrike( StrikeRules& rules, const utf8* pXML )
    {
        XMLDocument       document;
        ValidationContext context( "StrikeStateTest" );
        return document.parse( pXML ) && XMLFields::overlayProperties( document.getRoot( "Strike" ), rules, context );
    }

    [[nodiscard]] bool makeHealth( HealthStateMachine& health, float32 poise )
    {
        HealthRules rules;
        rules._poiseMax = poise;
        return health.initialize( rules );
    }

    StrikeState::Attack makeAttack( float32 damage, HitZone zone = HitZone::Front )
    {
        StrikeState::Attack attack;
        attack._damage      = damage;
        attack._poiseDamage = 10.0f;
        attack._zone        = zone;
        attack._bBack       = zone == HitZone::Back ? SW_TRUE : SW_FALSE;
        attack._type        = StrikeType::Slash;
        return attack;
    }
} // namespace

/** @brief [StrikeStateTest] 등 뒤와 카운터는 배율이 붙고, 카운터 창은 정면의 마지막 구간만이다 */
SW_TEST_CASE( StrikeStateTest, DirectionAndCounterScales )
{
    StrikeRules rules;
    SW_REQUIRE_TRUE( loadStrike( rules, kStrikeXML ) );
    HealthStateMachine health;
    SW_REQUIRE_TRUE( makeHealth( health, 100.0f ) );
    StrikeState state;
    state.reset( rules );

    const StrikeState::Result back = state.plan( rules, health, makeAttack( 10.0f, HitZone::Back ) );
    SW_EXPECT_NEAR( 20.0f, back._damage, 0.001f );
    SW_EXPECT_NEAR( 30.0f, back._poiseDamage, 0.001f );

    StrikeState::Attack counter = makeAttack( 10.0f );
    counter._bCounter    = SW_TRUE;
    SW_EXPECT_NEAR( 40.0f, state.plan( rules, health, counter )._poiseDamage, 0.001f );
    SW_EXPECT_TRUE( StrikeState::isCounter( rules, 0.2f, true ) );
    SW_EXPECT_FALSE( StrikeState::isCounter( rules, 0.3f, true ) );
    SW_EXPECT_FALSE( StrikeState::isCounter( rules, 0.2f, false ) );
}

/** @brief [StrikeStateTest] 부위는 쌓인 피해로 상처 · 파괴되고, 베기로 잘린 부위만 살아 있는 상대에게서 갈무리한다 */
SW_TEST_CASE( StrikeStateTest, PartsWoundBreakSeverAndCarve )
{
    StrikeRules rules;
    SW_REQUIRE_TRUE( loadStrike( rules, kStrikeXML ) );
    HealthStateMachine health;
    SW_REQUIRE_TRUE( makeHealth( health, 100.0f ) );
    StrikeState state;
    state.reset( rules );

    const StrikeState::Attack head = makeAttack( 20.0f, HitZone::High );
    StrikeState::Result       hit  = state.plan( rules, health, head );
    SW_EXPECT_NEAR( 30.0f, hit._damage, 0.001f );
    SW_EXPECT_FALSE( state.isZoneBroken( rules, HitZone::High ) );
    const StrikeState::PartEvent first = state.record( rules, hit, head, hit._damage );
    SW_EXPECT_TRUE( first._bBroken == SW_TRUE );
    SW_EXPECT_TRUE( first._bWounded == SW_TRUE );
    SW_EXPECT_TRUE( state.isZoneBroken( rules, HitZone::High ) ); // 부서진 것도 잘린 것도 모습이 바뀐다
    SW_EXPECT_FALSE( state.isZoneBroken( rules, HitZone::Back ) );

    StrikeState::Attack heavy = head;
    heavy._bHeavy      = SW_TRUE;
    hit                = state.plan( rules, health, heavy );
    SW_EXPECT_NEAR( 60.0f, hit._damage, 0.001f ); // 20 × 1.5 × 2
    (void)state.record( rules, hit, heavy, hit._damage );
    SW_EXPECT_NEAR( 30.0f, state.plan( rules, health, heavy )._damage, 0.001f ); // 상처는 한 번

    SW_EXPECT_FALSE( state.findCarvePart( rules, false ).has_value() );
    StrikeState::Attack blunt = makeAttack( 30.0f, HitZone::Back );
    blunt._type        = StrikeType::Blunt;
    hit                = state.plan( rules, health, blunt );
    SW_EXPECT_TRUE( state.record( rules, hit, blunt, hit._damage )._bSevered == SW_FALSE );
    const StrikeState::Attack cut = makeAttack( 30.0f, HitZone::Back );
    hit                    = state.plan( rules, health, cut );
    SW_EXPECT_TRUE( state.record( rules, hit, cut, hit._damage )._bSevered == SW_TRUE );
    SW_EXPECT_TRUE( state.isZoneBroken( rules, HitZone::Back ) );
    SW_EXPECT_FALSE( state.plan( rules, health, cut )._partIndex.has_value() ); // 잘린 부위는 다시 맞지 않는다

    const optional<int32> carve = state.findCarvePart( rules, false );
    SW_REQUIRE_TRUE( carve.has_value() );
    SW_EXPECT_EQUAL( 1, *carve ); // 잘린 꼬리
    state.consumeCarve( *carve );
    SW_EXPECT_FALSE( state.findCarvePart( rules, false ).has_value() );
}

/** @brief [StrikeStateTest] 무너진 동안의 일격 처치는 남은 표시만큼 다시 일어서고 마지막에 죽는다 */
SW_TEST_CASE( StrikeStateTest, ExecutionMarks )
{
    StrikeRules rules;
    SW_REQUIRE_TRUE( loadStrike( rules, kStrikeXML ) );
    HealthStateMachine health;
    SW_REQUIRE_TRUE( makeHealth( health, 10.0f ) );
    StrikeState state;
    state.reset( rules );

    SW_EXPECT_FALSE( state.tryExecute( rules, health, nullopt ) );
    (void)health.applyDamage( 1.0f, 10.0f );
    SW_EXPECT_TRUE( state.tryExecute( rules, health, nullopt ) );
    SW_EXPECT_TRUE( health.isAlive() );
    SW_EXPECT_NEAR( 100.0f, health.getHealth(), 0.001f );
    SW_EXPECT_FALSE( health.isPoiseBroken() );
    (void)health.applyDamage( 1.0f, 10.0f );
    SW_EXPECT_TRUE( state.tryExecute( rules, health, nullopt ) );
    SW_EXPECT_TRUE( health.isDead() );
}

/** @brief [StrikeStateTest] 강타만 붕괴시키는 게이지는 1 에서 멈춘다. 모르는 원소는 거절한다 */
SW_TEST_CASE( StrikeStateTest, HeavyBreakAndUnknownElement )
{
    HealthStateMachine health;
    SW_REQUIRE_TRUE( makeHealth( health, 2.0f ) );
    StrikeState  state;
    StrikeState::Attack attack = makeAttack( 1.0f );
    StrikeRules  heavyOnly;
    SW_REQUIRE_TRUE( loadStrike( heavyOnly, R"(<Strike breakNeedsHeavy="true"/>)" ) );
    SW_EXPECT_NEAR( 1.0f, state.plan( heavyOnly, health, attack )._poiseDamage, 0.001f ); // 2 남은 게이지를 1 까지만
    attack._bHeavy = SW_TRUE;
    SW_EXPECT_NEAR( 10.0f, state.plan( heavyOnly, health, attack )._poiseDamage, 0.001f );

    XMLDocument document;
    SW_REQUIRE_TRUE( document.parse( R"(<Strike><Parts/></Strike>)" ) );
    ValidationContext context( "StrikeStateTest" );
    StrikeRules       broken;
    SW_EXPECT_FALSE( XMLFields::overlayProperties( document.getRoot( "Strike" ), broken, context ) );
}

/** @brief [StrikeStateTest] 체력이 낮으면 게이지 회복이 느리다 */
SW_TEST_CASE( StrikeStateTest, LowHealthSlowsPoiseRecovery )
{
    HealthRules rules;
    rules._poiseMax                 = 100.0f;
    rules._poiseRegenDelay          = Duration::zero();
    rules._poiseRegenRate           = 40.0f;
    rules._poiseRegenLowHealthScale = 0.0f;
    HealthStateMachine health;
    SW_REQUIRE_TRUE( health.initialize( rules ) );
    (void)health.applyDamage( 50.0f, 60.0f ); // 체력 절반 → 회복도 절반
    health.update( GameSeconds{ 1.0f } );
    SW_EXPECT_NEAR( 60.0f, health.getPoise(), 0.001f );
}

SW_TEST_FILE_END()
