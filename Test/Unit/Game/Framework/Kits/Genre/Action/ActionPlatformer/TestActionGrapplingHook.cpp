#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionGrapplingHook.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Kits/Genre/Action/ActionBase/PlatformTileMapTestAccess.h"

SW_TEST_FILE_BEGIN( TestActionGrapplingHook )

// ActionHookTest — 사슬 팔: 눈앞의 가장 가까운 대상, 끌어오기, 조준 감속의 남은 양. 키트 Game_ActionPlatformer(nogpu).

namespace
{
    constexpr float32 kHookTolerance = sw::MathUtil::kCoarseEpsilon;

    struct ActionHookTestUtil
    {
        static sw::ActionGrapplingHookDef makeDef()
        {
            sw::ActionGrapplingHookDef def;
            def._range        = 7.0f;
            def._pullSpeed    = 10.0f;
            def._holdDistance = 1.0f;
            def._aimScale     = 0.25f;
            def._aimTime      = sw::Duration::fromSeconds( 1.0 );
            def._aimRecover   = 0.5f;
            return def;
        }
    };
} // namespace

/** @brief [ActionHookTest] 뒤 · 범위 밖 · 높이 차가 큰 대상은 걸지 않고, 눈앞에서 가장 가까운 것을 고른다 */
SW_TEST_CASE( ActionHookTest, PicksTheNearestTargetAhead )
{
    const sw::ActionGrapplingHookDef      def = ActionHookTestUtil::makeDef();
    const sw::vector<sw::float2> listPosition{ sw::float2{ -1.0f, 0.0f }, sw::float2{ 5.0f, 0.0f }, sw::float2{ 3.0f, 0.0f }, sw::float2{ 2.0f, 4.0f }, sw::float2{ 9.0f, 0.0f } };
    const sw::optional<int32>    picked = sw::ActionGrapplingHook::findTarget( sw::float2{ 0.0f, 0.0f }, sw::float2{ 1.0f, 0.0f }, def._range, def._height, false, listPosition );
    SW_REQUIRE_TRUE( picked.has_value() );
    SW_EXPECT_EQUAL( 2, *picked );
    SW_EXPECT_FALSE( sw::ActionGrapplingHook::findTarget( sw::float2{ 0.0f, 0.0f }, sw::float2{ -1.0f, 0.0f }, def._range, def._height, false, { sw::float2{ 3.0f, 0.0f } } ).has_value() );
    // 위로 겨누면 머리 위의 것을 고른다
    const sw::optional<int32> above = sw::ActionGrapplingHook::findTarget( sw::float2{ 2.0f, 0.0f }, sw::float2{ 0.0f, 1.0f }, def._range, 0.5f, false, listPosition );
    SW_REQUIRE_TRUE( above.has_value() );
    SW_EXPECT_EQUAL( 3, *above );
    // 바로 옆은 Bolt 만 눈앞으로 친다
    SW_EXPECT_FALSE( sw::ActionGrapplingHook::findTarget( sw::float2{ 0.0f, 0.0f }, sw::float2{ 1.0f, 0.0f }, def._range, def._height, false, { sw::float2{ 0.0f, 1.0f } } ).has_value() );
    SW_EXPECT_TRUE( sw::ActionGrapplingHook::findTarget( sw::float2{ 0.0f, 0.0f }, sw::float2{ 1.0f, 0.0f }, def._range, def._height, true, { sw::float2{ 0.0f, 1.0f } } ).has_value() );
}

/** @brief [ActionHookTest] 건 적은 눈앞 자리까지 끌려온다 */
SW_TEST_CASE( ActionHookTest, PullsTheTargetInFrontOfThePlayer )
{
    const sw::ActionGrapplingHookDef def = ActionHookTestUtil::makeDef();
    sw::ActionGrapplingHook          hook;
    hook.attachEnemy( 3, sw::float2{ 6.0f, 0.0f } );
    SW_EXPECT_FALSE( hook.pull( sw::float2{ 0.0f, 0.0f }, 1, def, 0.1f ) );
    SW_EXPECT_NEAR( 5.0f, hook.getPosition()._x, kHookTolerance );
    SW_EXPECT_TRUE( hook.pull( sw::float2{ 0.0f, 0.0f }, 1, def, 1.0f ) );
    SW_EXPECT_NEAR( 1.0f, hook.getPosition()._x, kHookTolerance );
    hook.release();
    SW_EXPECT_TRUE( hook.getTarget() == sw::ActionGrapplingHookTarget::None );
}

/** @brief [ActionHookTest] 조준 감속은 남은 양이 있을 동안만 걸리고, 조준하지 않으면 다시 찬다 */
SW_TEST_CASE( ActionHookTest, AimSlowRunsOutAndRecovers )
{
    const sw::ActionGrapplingHookDef def = ActionHookTestUtil::makeDef();
    sw::ActionGrapplingHook          hook;
    hook.reset( def );
    SW_EXPECT_NEAR( 0.25f, hook.updateAim( true, def, 0.6f ), kHookTolerance );
    SW_EXPECT_NEAR( 0.25f, hook.updateAim( true, def, 0.6f ), kHookTolerance );
    SW_EXPECT_NEAR( 1.0f, hook.updateAim( true, def, 0.1f ), kHookTolerance );
    SW_EXPECT_NEAR( 1.0f, hook.updateAim( false, def, 1.0f ), kHookTolerance );
    SW_EXPECT_NEAR( 0.5f, hook.getAimLeft(), kHookTolerance );
}

/** @brief [ActionHookTest] 돌진은 적 바로 앞에 서고, 던진 적은 다른 적 · 벽 · 거리에서 멈춘다 */
SW_TEST_CASE( ActionHookTest, DashStopsShortAndThrownBodyEndsOnHitWallOrRange )
{
    const sw::ActionGrapplingHookDef def = ActionHookTestUtil::makeDef();
    SW_EXPECT_NEAR( 4.5f, sw::ActionGrapplingHook::computeDashPosition( sw::float2{ 5.0f, 1.0f }, 1, def )._x, kHookTolerance );

    sw::PlatformTileMap map;
    SW_REQUIRE_TRUE( sw::PlatformTileMapTestAccess::initialize( map, 10, 3, 1.0f, sw::float2{ 0.0f, 0.0f } ) );
    map.setTile( 5, 1, sw::PlatformTile::Solid );

    const sw::ActionGrapplingHook::ThrowStep flying = sw::ActionGrapplingHook::stepThrow( sw::float2{ 1.5f, 1.5f }, 0.5f, 10.0f, 0.4f, {}, map );
    SW_EXPECT_FALSE( flying._bEnded );
    SW_EXPECT_NEAR( 2.0f, flying._position._x, kHookTolerance );

    const sw::ActionGrapplingHook::ThrowStep hit = sw::ActionGrapplingHook::stepThrow( sw::float2{
                                                                                           1.5f, 1.5f
    },
                                                                                       0.5f, 10.0f, 0.4f, { sw::float2{ 2.5f, 1.5f } }, map );
    SW_REQUIRE_TRUE( hit._hitIndex.has_value() );
    SW_EXPECT_TRUE( hit._bEnded );

    const sw::ActionGrapplingHook::ThrowStep wall = sw::ActionGrapplingHook::stepThrow( sw::float2{ 4.4f, 1.5f }, 0.5f, 10.0f, 0.4f, {}, map );
    SW_EXPECT_TRUE( wall._bEnded );
    SW_EXPECT_NEAR( 4.4f, wall._position._x, kHookTolerance );

    SW_EXPECT_TRUE( sw::ActionGrapplingHook::stepThrow( sw::float2{ 1.5f, 1.5f }, 0.5f, 0.4f, 0.4f, {}, map )._bEnded );
}

SW_TEST_FILE_END()
