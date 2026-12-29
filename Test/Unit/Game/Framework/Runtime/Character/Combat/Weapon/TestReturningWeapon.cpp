#include "pch.h"

#include "Game/Framework/Runtime/Character/Combat/Weapon/ReturningWeapon.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestReturningWeapon )

using namespace sw;

namespace
{
    constexpr float32 kFrame = 1.0f / 60.0f;

    /** @brief 손(원점) 앞 4 m 와 8 m 에 대상 둘을 두고 @p frames 걸음을 돌립니다. */
    vector<ReturningWeapon::Hit> run( ReturningWeapon& weapon, const ReturningWeaponRules& rules, int32 frames )
    {
        const vector<ReturningWeapon::Target> listTarget{
            {float3{ 4.0f, 0.0f, 0.0f }, 0.5f, 1},
            {float3{ 8.0f, 0.0f, 0.0f }, 0.5f, 2}
        };
        vector<ReturningWeapon::Hit> listHit;
        for ( int32 frame = 0; frame < frames; ++frame )
        {
            weapon.step( rules, GameSeconds{ kFrame }, float3{}, listTarget, listHit );
        }
        return listHit;
    }
} // namespace

SW_TEST_CASE( ReturningWeaponTest, SticksInFirstTargetAndHitsEachOnceOnTheWayBack )
{
    const ReturningWeaponRules rules{};
    ReturningWeapon            weapon;
    SW_EXPECT_TRUE( weapon.throwFrom( float3{}, float3{ 1.0f, 0.0f, 0.0f } ) );
    const vector<ReturningWeapon::Hit> listOut = run( weapon, rules, 60 );
    SW_EXPECT_EQUAL( size_t{ 1 }, listOut.size() );
    SW_EXPECT_TRUE( weapon.getPhase() == ReturningWeaponPhase::Stuck );
    SW_EXPECT_FALSE( weapon.throwFrom( float3{}, float3{ 1.0f, 0.0f, 0.0f } ) );

    SW_EXPECT_TRUE( weapon.recall( rules, float3{} ) );
    const vector<ReturningWeapon::Hit> listBack = run( weapon, rules, 60 );
    SW_EXPECT_EQUAL( size_t{ 1 }, listBack.size() );
    SW_EXPECT_TRUE( listBack[0]._bReturning );
    SW_EXPECT_NEAR( rules._returnDamage, listBack[0]._damage, 0.001f );
    SW_EXPECT_TRUE( weapon.getPhase() == ReturningWeaponPhase::Held );
    SW_EXPECT_FALSE( weapon.isCharged() );
}

SW_TEST_CASE( ReturningWeaponTest, PerfectCatchChargesTheNextThrow )
{
    const ReturningWeaponRules rules{};
    ReturningWeapon            weapon;
    SW_EXPECT_TRUE( weapon.throwFrom( float3{}, float3{ 0.0f, 0.0f, 1.0f } ) ); // 대상이 없는 쪽: 끝(12 m)에서 멈춘다
    (void)run( weapon, rules, 60 );
    SW_EXPECT_TRUE( weapon.recall( rules, float3{} ) );
    SW_EXPECT_FALSE( weapon.recall( rules, float3{} ) ); // 아직 멀어 받기 창 밖이다
    while ( weapon.getPosition()._z > 3.0f )
    {
        (void)run( weapon, rules, 1 );
    }
    SW_EXPECT_TRUE( weapon.recall( rules, float3{} ) );
    (void)run( weapon, rules, 30 );
    SW_EXPECT_TRUE( weapon.isCharged() );
    SW_EXPECT_TRUE( weapon.throwFrom( float3{}, float3{ 1.0f, 0.0f, 0.0f } ) );
    const vector<ReturningWeapon::Hit> listHit = run( weapon, rules, 30 );
    SW_EXPECT_EQUAL( size_t{ 1 }, listHit.size() );
    SW_EXPECT_NEAR( rules._throwDamage * rules._perfectCatchScale, listHit[0]._damage, 0.001f );
}

SW_TEST_FILE_END()
