#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Match/HeroRoster.h"
#include "Game/Framework/Runtime/Gameplay/Match/PublicEvent.h"
#include "Game/Framework/Runtime/Gameplay/Party/PauseOrders.h"
#include "Game/Framework/Runtime/Gameplay/Party/StrangerBond.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PeriodicProgress.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestHeroShooterRules )

// HeroShooterRulesTest — 영웅 교체 · 역할 제한 · 궁극기, 공동 이벤트, 낯선 플레이어 동행, 전술 명령, 시즌 등급(nogpu).

namespace
{
    sw::HeroDef makeHero( const utf8* pID, const utf8* pRole )
    {
        sw::HeroDef hero;
        hero._id                        = sw::hashed_string( pID );
        hero._role                      = sw::hashed_string( pRole );
        hero._ultimate._capacity        = 100.0f;
        hero._ultimate._gainPerHitDealt = 25.0f;
        hero._ultimate._gainPerSecond   = 10.0f;
        return hero;
    }
} // namespace

/**
 * @brief [HeroShooterRulesTest] 역할 상한 · 중복 금지를 지키고, 교체는 스폰에서만 하며 궁극기 게이지의 일부만 남는다
 */
SW_TEST_CASE( HeroShooterRulesTest, SwapsHeroesWithinRoleLimits )
{
    sw::HeroRosterRules rules;
    rules._listHero.push_back( makeHero( "anvil", "tank" ) );
    rules._listHero.push_back( makeHero( "bastion", "tank" ) );
    rules._listHero.push_back( makeHero( "medic", "support" ) );
    sw::HeroRoleLimit limit;
    limit._role = sw::hashed_string( "tank" );
    rules._listRoleLimit.push_back( limit );

    sw::HeroRoster roster;
    const int32    first  = roster.addSeat( 0 );
    const int32    second = roster.addSeat( 0 );
    SW_EXPECT_TRUE( roster.pick( rules, first, sw::hashed_string( "anvil" ), true ) == sw::HeroPickResult::Ok );
    SW_EXPECT_TRUE( roster.pick( rules, second, sw::hashed_string( "bastion" ), true ) == sw::HeroPickResult::RoleFull );
    SW_EXPECT_TRUE( roster.pick( rules, second, sw::hashed_string( "medic" ), true ) == sw::HeroPickResult::Ok );
    SW_EXPECT_TRUE( roster.pick( rules, first, sw::hashed_string( "bastion" ), false ) == sw::HeroPickResult::NotInSpawn );

    roster.addHits( rules, first, 4 );
    SW_EXPECT_NEAR( 1.0f, roster.getUltimateFill( rules, first ), 0.001f );
    SW_EXPECT_TRUE( roster.pick( rules, first, sw::hashed_string( "bastion" ), true ) == sw::HeroPickResult::Ok );
    SW_EXPECT_NEAR( 0.3f, roster.getUltimateFill( rules, first ), 0.001f );
    SW_EXPECT_FALSE( roster.tryUseUltimate( rules, first ) );
    roster.update( rules, sw::GameSeconds{ 8.0f } );
    SW_EXPECT_TRUE( roster.tryUseUltimate( rules, first ) );
    SW_EXPECT_NEAR( 0.0f, roster.getUltimateFill( rules, first ), 0.001f );
}

/**
 * @brief [HeroShooterRulesTest] 역할 상성은 상대 팀에게만, 적은 짝에만 배율을 곱한다. 역할은 고른 영웅을 따라 바뀐다
 */
SW_TEST_CASE( HeroShooterRulesTest, RoleDamageScaleAppliesBetweenTeams )
{
    sw::HeroRosterRules rules;
    rules._listHero.push_back( makeHero( "anvil", "tank" ) );
    rules._listHero.push_back( makeHero( "medic", "support" ) );
    sw::HeroRoleDamage roleDamage;
    roleDamage._role        = sw::hashed_string( "tank" );
    roleDamage._targetRole  = sw::hashed_string( "support" );
    roleDamage._damageScale = 1.5f;
    rules._listRoleDamage.push_back( roleDamage );

    sw::HeroRoster roster;
    const int32    mine  = roster.addSeat( 0 );
    const int32    ally  = roster.addSeat( 0 );
    const int32    enemy = roster.addSeat( 1 );
    SW_REQUIRE_TRUE( roster.pick( rules, mine, sw::hashed_string( "anvil" ), true ) == sw::HeroPickResult::Ok );
    SW_REQUIRE_TRUE( roster.pick( rules, ally, sw::hashed_string( "medic" ), true ) == sw::HeroPickResult::Ok );
    SW_EXPECT_FALSE( roster.findDamageScale( rules, mine, enemy ).has_value() ); // 상대가 아직 영웅을 고르지 않았다
    SW_REQUIRE_TRUE( roster.pick( rules, enemy, sw::hashed_string( "medic" ), true ) == sw::HeroPickResult::Ok );
    SW_EXPECT_NEAR( 1.5f, roster.findDamageScale( rules, mine, enemy ).value_or( 0.0f ), 0.001f );
    SW_EXPECT_NEAR( 1.0f, roster.findDamageScale( rules, enemy, mine ).value_or( 0.0f ), 0.001f ); // 적지 않은 짝
    SW_EXPECT_FALSE( roster.findDamageScale( rules, mine, ally ).has_value() );                    // 같은 팀
    SW_EXPECT_FALSE( roster.findDamageScale( rules, mine, 7 ).has_value() );
    SW_REQUIRE_TRUE( roster.pick( rules, enemy, sw::hashed_string( "anvil" ), true ) == sw::HeroPickResult::Ok );
    SW_EXPECT_NEAR( 1.0f, roster.findDamageScale( rules, mine, enemy ).value_or( 0.0f ), 0.001f );
}

/**
 * @brief [HeroShooterRulesTest] 공동 이벤트는 기여로 등급을 주고, 숨은 조건을 채우면 한 단계를 더 준다. 시간이 다 되면 실패다
 */
SW_TEST_CASE( HeroShooterRulesTest, RewardsPublicEventByContribution )
{
    sw::PublicEventRules rules;
    rules._goal              = 10;
    rules._bonusGoal         = 2;
    rules._listTierContribution = { 1, 5 };

    sw::PublicEvent publicEvent;
    publicEvent.start( rules );
    publicEvent.contribute( rules, 0, 7 );
    publicEvent.advanceBonus( rules, 2 );
    publicEvent.contribute( rules, 1, 3 );
    SW_EXPECT_TRUE( publicEvent.getPhase() == sw::RunState::Succeeded );
    SW_EXPECT_EQUAL( 3, publicEvent.computeRewardTier( rules, 0 ) );
    SW_EXPECT_EQUAL( 2, publicEvent.computeRewardTier( rules, 1 ) );
    SW_EXPECT_EQUAL( 0, publicEvent.computeRewardTier( rules, 2 ) );

    publicEvent.start( rules );
    publicEvent.update( sw::GameSeconds{ 1000.0f } );
    SW_EXPECT_TRUE( publicEvent.getPhase() == sw::RunState::Failed );
}

/**
 * @brief [HeroShooterRulesTest] 가까이 있으면 기력이 차고, 짝은 거리 안에서 가장 가까운 사람이다. 명령은 대원마다 마지막 것만 남는다
 */
SW_TEST_CASE( HeroShooterRulesTest, SharesEnergyWithStrangerAndKeepsLastOrder )
{
    const sw::StrangerBondRules  rules;
    const sw::vector<sw::float3> listPosition{
        sw::float3{20.0f, 0.0f, 0.0f},
        sw::float3{ 2.0f, 0.0f, 0.0f}
    };
    const sw::optional<int32> partner = sw::StrangerBond::findPartner( rules, sw::float3{}, listPosition );
    SW_REQUIRE_TRUE( partner.has_value() );
    SW_EXPECT_EQUAL( 1, *partner );

    sw::StrangerBond bond;
    bond.update( rules, 100.0f, sw::GameSeconds{ 1.0f } );
    SW_EXPECT_NEAR( 0.0f, bond.getEnergy( 0 ), 0.001f );
    bond.update( rules, 2.0f, sw::GameSeconds{ 1.0f } );
    SW_EXPECT_NEAR( 20.0f, bond.getEnergy( 0 ), 0.001f );
    bond.ping( rules, 0, 2.0f );
    SW_EXPECT_NEAR( 30.0f, bond.getEnergy( 1 ), 0.001f );
    SW_EXPECT_EQUAL( 1, bond.getPingCount() );

    sw::PauseOrders orders;
    orders.issue( 1, sw::hashed_string( "hold" ), -1 );
    orders.issue( 1, sw::hashed_string( "attack" ), 3 );
    orders.issue( 2, sw::hashed_string( "hold" ), -1 );
    sw::vector<sw::PauseOrder> listOrder;
    orders.takeAll( listOrder );
    SW_REQUIRE_EQUAL( 2, static_cast<int32>( listOrder.size() ) );
    SW_EXPECT_TRUE( listOrder[0]._action == sw::hashed_string( "attack" ) );
    SW_EXPECT_EQUAL( 0, orders.getCount() );
}

/**
 * @brief [HeroShooterRulesTest] 접속자 짝은 거리 안의 남과만 맺고, 신호는 보낸 사람의 짝에게만 가며(연타 거절), 상대가 나가면 풀린다
 */
SW_TEST_CASE( HeroShooterRulesTest, PairsConnectedStrangersAndDropsThePairWhenOneLeaves )
{
    const sw::StrangerBondRules       rules;
    sw::StrangerPairSet               pairSet;
    sw::vector<sw::StrangerCandidate>        listCandidate{
        sw::StrangerCandidate{ sw::float3{}, 4 }
    };
    pairSet.update( rules, listCandidate, sw::GameSeconds{ 1.0f } );
    SW_EXPECT_FALSE( pairSet.describe( 4 )._bPaired ); // 자기 자신과는 맺지 않는다

    listCandidate.push_back( sw::StrangerCandidate{
        sw::float3{ 100.0f, 0.0f, 0.0f },
        7
    } );
    pairSet.update( rules, listCandidate, sw::GameSeconds{ 1.0f } );
    SW_EXPECT_FALSE( pairSet.describe( 4 )._bPaired ); // 짝 거리 밖
    SW_EXPECT_FALSE( pairSet.ping( rules, 4 ) );

    listCandidate[1]._position = sw::float3{ 10.0f, 0.0f, 0.0f };
    pairSet.update( rules, listCandidate, sw::GameSeconds{ 1.0f } );
    SW_REQUIRE_TRUE( pairSet.describe( 4 )._bPaired );
    SW_EXPECT_TRUE( pairSet.describe( 7 )._bPaired );

    listCandidate[1]._position = sw::float3{ 2.0f, 0.0f, 0.0f };
    pairSet.update( rules, listCandidate, sw::GameSeconds{ 1.0f } );
    SW_EXPECT_TRUE( pairSet.ping( rules, 7 ) );
    SW_EXPECT_FALSE( pairSet.ping( rules, 7 ) ); // 간격이 지나기 전
    SW_EXPECT_EQUAL( 30, pairSet.describe( 4 )._myEnergy );
    SW_EXPECT_EQUAL( 20, pairSet.describe( 4 )._partnerEnergy );
    SW_EXPECT_EQUAL( 20, pairSet.describe( 7 )._myEnergy );
    SW_EXPECT_EQUAL( 30, pairSet.describe( 7 )._partnerEnergy );
    SW_EXPECT_EQUAL( 1, pairSet.describe( 4 )._pingCount );
    SW_EXPECT_FALSE( pairSet.describe( 9 )._bPaired );

    listCandidate.pop_back();
    pairSet.update( rules, listCandidate, sw::GameSeconds{ 1.0f } );
    SW_EXPECT_TRUE( pairSet.describe( 4 ) == sw::StrangerPartnerView{} );
}

/**
 * @brief [HeroShooterRulesTest] 시즌 점수로 등급 보상을 차례로 받고, 시즌이 바뀌면 처음부터다
 */
SW_TEST_CASE( HeroShooterRulesTest, ResetsSeasonRankWithTheSeason )
{
    sw::PeriodicProgressRules rules;
    rules._seasonDays          = 10;
    rules._seasonPointsPerRank = 100;
    rules._listSeasonReward    = { sw::hashed_string( "banner" ), sw::hashed_string( "emote" ) };

    sw::PeriodicProgress progress;
    progress.advanceDay( rules, 3 );
    progress.addSeasonPoints( rules, 250 );
    SW_EXPECT_EQUAL( 2, progress.getSeasonRank( rules ) );
    const sw::optional<sw::hashed_string> firstReward = progress.tryClaimSeasonReward( rules );
    SW_REQUIRE_TRUE( firstReward.has_value() );
    SW_EXPECT_TRUE( *firstReward == sw::hashed_string( "banner" ) );
    SW_EXPECT_TRUE( progress.tryClaimSeasonReward( rules ).has_value() );
    SW_EXPECT_FALSE( progress.tryClaimSeasonReward( rules ).has_value() );

    progress.advanceDay( rules, 12 );
    SW_EXPECT_TRUE( progress.getSeason() == 1 );
    SW_EXPECT_EQUAL( 0, progress.getSeasonRank( rules ) );
}

SW_TEST_FILE_END()
