#include "pch.h"

#include "Game/Framework/Runtime/Character/Combat/Damage/ElementChart.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileDef.h"
#include "Game/Framework/Runtime/Character/Combat/SquadBattle.h"
#include "Game/Framework/Runtime/Character/Combat/Weapon/WeaponCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Character/Combat/Damage/ElementChartTestAccess.h"

SW_TEST_FILE_BEGIN( TestSquadBattle )

// SquadBattleTest — 분대전 규칙(부위 파괴 · 엄폐 사격 · 교체 · 버스트 · 패배). 정의는 구조체로 직접 준다(nogpu).

using namespace sw;

namespace
{
    struct SquadBattleTestUtil
    {
        static constexpr float32 kStep     = 1.0f / 60.0f;
        static constexpr int32   kMaxSteps = 3600;

        WeaponCatalog     _weapons{};
        ProjectileCatalog _projectiles{};
        SquadBattleDef    _setup{};
        SquadBattle       _battle{};

        /** @brief 소총 한 종류와 분대원 @p memberCount 명(버스트 단계 1, 2, 3 …), 팔 하나와 코어를 가진 보스입니다. */
        [[nodiscard]] bool populate( int32 memberCount, int32 pelletCount = 1 )
        {
            ProjectileDef round;
            round._id     = hashed_string( "round" );
            round._damage = 10.0f;
            WeaponDef rifle;
            rifle._id             = hashed_string( "rifle" );
            rifle._projectileID   = CatalogKey<ProjectileDef>( hashed_string( "round" ) );
            rifle._fireInterval   = sw::Duration::fromSeconds( 0.1 );
            rifle._reloadTime     = sw::Duration::fromSeconds( 1 );
            rifle._magazineSize   = 30;
            rifle._maxReserveAmmo = 300;
            rifle._bAutomatic     = true;
            rifle._pelletCount    = pelletCount;
            if ( _projectiles.tryAdd( round ).has_value() == false || _weapons.tryAdd( rifle ).has_value() == false )
                return false;

            for ( int32 index = 0; index < memberCount; ++index )
            {
                SquadMemberDef member;
                member._id         = hashed_string( index == 0 ? "a" : ( index == 1 ? "b" : "c" ) );
                member._weaponID   = hashed_string( "rifle" );
                member._burstStage = index + 1;
                _setup._listMember.push_back( member );
            }
            SquadPartDef arm;
            arm._id          = hashed_string( "arm" );
            arm._hp          = 40;
            arm._attackShare = 0.5f;
            SquadPartDef core;
            core._id    = hashed_string( "core" );
            core._hp    = 200;
            core._bCore = true;
            _setup._listPart.push_back( arm );
            _setup._listPart.push_back( core );
            _setup._bossAttackInterval = sw::Duration::fromSeconds( 1000 );
            return true;
        }

        [[nodiscard]] bool start() { return _battle.start( _setup, _weapons, _projectiles, SquadBattle::Modifiers{}, 1u ); }

        void step( bool bFire ) { _battle.update( _setup, nullptr, bFire, GameSeconds{ kStep } ); }
    };
} // namespace

/**
 * @brief [SquadBattleTest] 팔을 부수면 보스 공격이 약해지고, 코어를 부수면 이긴다
 */
SW_TEST_CASE( SquadBattleTest, BreakingPartsWeakensBossAndCoreWins )
{
    SquadBattleTestUtil fight;
    SW_REQUIRE_TRUE( fight.populate( 3 ) );
    SW_REQUIRE_TRUE( fight.start() );
    SW_EXPECT_EQUAL( 15, fight._battle.computeBossAttack( fight._setup ) );

    for ( int32 stepIndex = 0; stepIndex < SquadBattleTestUtil::kMaxSteps && fight._battle.countBrokenParts() == 0; ++stepIndex )
    {
        fight.step( false );
    }
    SW_EXPECT_EQUAL( 0, fight._battle.getPartHP( 0 ) );
    SW_EXPECT_EQUAL( 10, fight._battle.computeBossAttack( fight._setup ) );

    for ( int32 stepIndex = 0; stepIndex < SquadBattleTestUtil::kMaxSteps && fight._battle.getResult() == MatchResult::Ongoing; ++stepIndex )
    {
        fight.step( false );
    }
    SW_EXPECT_TRUE( fight._battle.getResult() == MatchResult::Win );
}

/**
 * @brief [SquadBattleTest] 조종 분대원은 누르는 동안만 엄폐에서 나와 쏜다. 교체하면 다음 분대원이 조종을 받는다
 */
SW_TEST_CASE( SquadBattleTest, ControlledMemberFiresOnlyWhileHeld )
{
    SquadBattleTestUtil fight;
    SW_REQUIRE_TRUE( fight.populate( 1 ) );
    SW_REQUIRE_TRUE( fight.start() );

    fight.step( false );
    SW_EXPECT_EQUAL( 0, fight._battle.getTotalDamage() );
    fight.step( true );
    SW_EXPECT_TRUE( fight._battle.getTotalDamage() > 0 );
    SW_REQUIRE_TRUE( fight._battle.findMember( 0 ) != nullptr );
    SW_EXPECT_TRUE( fight._battle.findMember( 0 )->_cover._bFiring );
    fight.step( false );
    SW_EXPECT_FALSE( fight._battle.findMember( 0 )->_cover._bFiring );

    SquadBattleTestUtil squad;
    SW_REQUIRE_TRUE( squad.populate( 3 ) );
    SW_REQUIRE_TRUE( squad.start() );
    squad._battle.switchControlled();
    SW_EXPECT_EQUAL( 1, squad._battle.getControlled() );
}

/**
 * @brief [SquadBattleTest] 버스트는 1 → 2 → 3 단계로 이어지고 셋째에서 풀 버스트다
 */
SW_TEST_CASE( SquadBattleTest, BurstChainReachesFullBurst )
{
    SquadBattleTestUtil fight;
    SW_REQUIRE_TRUE( fight.populate( 3 ) );
    SW_REQUIRE_TRUE( fight.start() );
    SW_EXPECT_TRUE( fight._battle.burst( fight._setup ) );
    SW_EXPECT_TRUE( fight._battle.burst( fight._setup ) );
    SW_EXPECT_FALSE( fight._battle.isFullBurst() );
    SW_EXPECT_TRUE( fight._battle.burst( fight._setup ) );
    SW_EXPECT_TRUE( fight._battle.isFullBurst() );
}

/**
 * @brief [SquadBattleTest] 보스 공격으로 모두 쓰러지면 진다
 */
SW_TEST_CASE( SquadBattleTest, SquadWipeLoses )
{
    SquadBattleTestUtil fight;
    SW_REQUIRE_TRUE( fight.populate( 1 ) );
    fight._setup._bossAttack         = 1000;
    fight._setup._bossAttackInterval = sw::Duration::fromSeconds( 0.5 );
    SW_REQUIRE_TRUE( fight.start() );
    for ( int32 stepIndex = 0; stepIndex < SquadBattleTestUtil::kMaxSteps && fight._battle.getResult() == MatchResult::Ongoing; ++stepIndex )
    {
        fight.step( false );
    }
    SW_EXPECT_TRUE( fight._battle.getResult() == MatchResult::Lose );
}

/**
 * @brief [SquadBattleTest] 차지 무기는 다 모은 한 발이 일찍 뗀 한 발보다 세고, 재장전 · 교체는 모은 것을 버린다
 */
SW_TEST_CASE( SquadBattleTest, ChargeScalesAndIsDropped )
{
    int32 arrDamage[2]{};
    for ( int32 caseIndex = 0; caseIndex < 2; ++caseIndex )
    {
        SquadBattleTestUtil fight;
        SW_REQUIRE_TRUE( fight.populate( 1 ) );
        fight._setup._listMember[0]._chargeTime = sw::Duration::fromSeconds( 1 );
        SW_REQUIRE_TRUE( fight.start() );
        const int32 heldSteps = caseIndex == 0 ? 6 : 90; // 0.1 초에 뗌 / 다 모음
        for ( int32 stepIndex = 0; stepIndex < heldSteps && fight._battle.getTotalDamage() == 0; ++stepIndex )
        {
            fight.step( true );
        }
        if ( caseIndex == 0 )
            fight.step( false );
        arrDamage[caseIndex] = fight._battle.getTotalDamage();
    }
    SW_EXPECT_TRUE( arrDamage[0] > 0 );
    SW_EXPECT_TRUE( arrDamage[1] > arrDamage[0] );

    SquadBattleTestUtil reloading;
    SW_REQUIRE_TRUE( reloading.populate( 1 ) );
    reloading._setup._listMember[0]._chargeTime = sw::Duration::fromSeconds( 1 );
    SW_REQUIRE_TRUE( reloading.start() );
    reloading.step( true );
    reloading.step( false ); // 한 발을 써야 재장전이 받아들여진다
    for ( int32 stepIndex = 0; stepIndex < 3; ++stepIndex )
    {
        reloading.step( true );
    }
    SW_REQUIRE_TRUE( reloading._battle.findMember( 0 ) != nullptr );
    SW_EXPECT_TRUE( reloading._battle.findMember( 0 )->_charge > 0.0f );
    reloading._battle.reload();
    SW_EXPECT_EQUAL( 0.0f, reloading._battle.findMember( 0 )->_charge );

    SquadBattleTestUtil squad;
    SW_REQUIRE_TRUE( squad.populate( 2 ) );
    squad._setup._listMember[1]._chargeTime = sw::Duration::fromSeconds( 100 );
    SW_REQUIRE_TRUE( squad.start() );
    for ( int32 stepIndex = 0; stepIndex < 6; ++stepIndex )
    {
        squad.step( false ); // 둘째는 스스로 모은다
    }
    squad._battle.switchControlled();
    SW_REQUIRE_TRUE( squad._battle.findMember( 1 ) != nullptr );
    SW_EXPECT_EQUAL( 0.0f, squad._battle.findMember( 1 )->_charge );
}

/**
 * @brief [SquadBattleTest] 관통 · 폭발은 조준하지 않은 부위도 맞히고, 부위가 깨지면 추가 공격이 잇는다
 */
SW_TEST_CASE( SquadBattleTest, PierceBlastAndFollowUpReachOtherParts )
{
    for ( int32 caseIndex = 0; caseIndex < 2; ++caseIndex )
    {
        SquadBattleTestUtil fight;
        SW_REQUIRE_TRUE( fight.populate( 1 ) );
        if ( caseIndex == 0 )
            fight._setup._listMember[0]._pierceCount = 1;
        else
            fight._setup._listMember[0]._blastScale = 0.5f;
        SW_REQUIRE_TRUE( fight.start() );
        fight.step( true );
        SW_EXPECT_TRUE( fight._battle.getPartHP( 0 ) < 40 );
        SW_EXPECT_TRUE( fight._battle.getPartHP( 1 ) < 200 );
    }

    int32 arrCoreHP[2]{};
    for ( int32 caseIndex = 0; caseIndex < 2; ++caseIndex )
    {
        SquadBattleTestUtil fight;
        SW_REQUIRE_TRUE( fight.populate( 1 ) );
        fight._setup._listMember[0]._followUpScale = caseIndex == 0 ? 0.0f : 1.0f;
        SW_REQUIRE_TRUE( fight.start() );
        for ( int32 stepIndex = 0; stepIndex < SquadBattleTestUtil::kMaxSteps && fight._battle.countBrokenParts() == 0; ++stepIndex )
        {
            fight.step( true );
        }
        arrCoreHP[caseIndex] = fight._battle.getPartHP( 1 );
    }
    SW_EXPECT_TRUE( arrCoreHP[1] < arrCoreHP[0] );
}

/**
 * @brief [SquadBattleTest] 수동 조준은 자동 조준을 덮고, 축복 · 층의 배율은 부위 체력과 피해에 걸린다
 */
SW_TEST_CASE( SquadBattleTest, ManualAimAndModifiers )
{
    SquadBattleTestUtil fight;
    SW_REQUIRE_TRUE( fight.populate( 1 ) );
    SW_REQUIRE_TRUE( fight.start() );
    SW_EXPECT_EQUAL( 0, fight._battle.findAimedPart( fight._setup ).value_or( -1 ) );
    fight._battle.toggleAimMode();
    fight._battle.cycleAim( fight._setup );
    SW_EXPECT_EQUAL( 1, fight._battle.findAimedPart( fight._setup ).value_or( -1 ) );

    SquadBattleTestUtil plain;
    SW_REQUIRE_TRUE( plain.populate( 1 ) );
    SW_REQUIRE_TRUE( plain.start() );
    plain.step( true );

    SquadBattleTestUtil scaled;
    SW_REQUIRE_TRUE( scaled.populate( 1 ) );
    SquadBattle::Modifiers modifiers{};
    modifiers._damageScale = 2.0f;
    modifiers._bossHPScale = 3.0f;
    SW_REQUIRE_TRUE( scaled._battle.start( scaled._setup, scaled._weapons, scaled._projectiles, modifiers, 1u ) );
    SW_EXPECT_EQUAL( 120, scaled._battle.getPartHP( 0 ) );
    scaled.step( true );
    SW_EXPECT_EQUAL( plain._battle.getTotalDamage() * 2, scaled._battle.getTotalDamage() );
}

/**
 * @brief [SquadBattleTest] 산탄은 알마다 피해를 넣고, 부위에 붙은 속성에 다른 속성이 닿으면 원소 반응이 피해를 키운다
 */
SW_TEST_CASE( SquadBattleTest, PelletsAndElementReaction )
{
    SquadBattleTestUtil shotgun;
    SW_REQUIRE_TRUE( shotgun.populate( 1, 3 ) );
    SW_REQUIRE_TRUE( shotgun.start() );
    shotgun.step( true );
    SW_EXPECT_EQUAL( 30, shotgun._battle.getTotalDamage() );

    ElementChart          chart;
    ElementReactionParams melt;
    melt._aura       = hashed_string( "Frost" );
    melt._trigger    = hashed_string( "Fire" );
    melt._id         = hashed_string( "Melt" );
    melt._multiplier = 2.0f;
    ElementChartTestAccess::addReaction( chart, melt );
    SquadBattleTestUtil pair;
    SW_REQUIRE_TRUE( pair.populate( 2 ) );
    pair._setup._listMember[0]._element = hashed_string( "Frost" );
    pair._setup._listMember[1]._element = hashed_string( "Fire" );
    SW_REQUIRE_TRUE( pair.start() );
    pair._battle.update( pair._setup, &chart, true, GameSeconds{ SquadBattleTestUtil::kStep } );
    SW_EXPECT_EQUAL( 1, pair._battle.getReactionCount() );
    SW_EXPECT_EQUAL( 30, pair._battle.getTotalDamage() ); // 10 + 10 × 반응 2
}

SW_TEST_FILE_END()
