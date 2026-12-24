#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionHook.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestActionHook )

// ActionHookTest — 사슬 팔: 눈앞의 가장 가까운 대상, 끌어오기, 조준 감속의 남은 양. 키트 Game_ActionPlatformer(nogpu).

namespace
{
    constexpr float32 kHookTolerance = 1.0e-3f;

    struct ActionHookTestUtil
    {
        static sw::ActionHookDef makeDef()
        {
            sw::ActionHookDef def;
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
    const sw::ActionHookDef      def = ActionHookTestUtil::makeDef();
    const sw::vector<sw::float2> listPosition{ sw::float2{ -1.0f, 0.0f }, sw::float2{ 5.0f, 0.0f }, sw::float2{ 3.0f, 0.0f }, sw::float2{ 2.0f, 4.0f }, sw::float2{ 9.0f, 0.0f } };
    const sw::optional<int32>    picked = sw::ActionHook::findTarget( sw::float2{ 0.0f, 0.0f }, 1, def, listPosition );
    SW_ASSERT_TRUE( picked.has_value() );
    SW_EXPECT_EQ( 2, *picked );
    SW_EXPECT_FALSE( sw::ActionHook::findTarget( sw::float2{ 0.0f, 0.0f }, -1, def, { sw::float2{ 3.0f, 0.0f } } ).has_value() );
}

/** @brief [ActionHookTest] 건 적은 눈앞 자리까지 끌려온다 */
SW_TEST_CASE( ActionHookTest, PullsTheTargetInFrontOfThePlayer )
{
    const sw::ActionHookDef def = ActionHookTestUtil::makeDef();
    sw::ActionHook          hook;
    hook.attachEnemy( 3, sw::float2{ 6.0f, 0.0f } );
    SW_EXPECT_FALSE( hook.pull( sw::float2{ 0.0f, 0.0f }, 1, def, 0.1f ) );
    SW_EXPECT_NEAR( 5.0f, hook.getPosition()._x, kHookTolerance );
    SW_EXPECT_TRUE( hook.pull( sw::float2{ 0.0f, 0.0f }, 1, def, 1.0f ) );
    SW_EXPECT_NEAR( 1.0f, hook.getPosition()._x, kHookTolerance );
    hook.release();
    SW_EXPECT_TRUE( hook.getTarget() == sw::ActionHookTarget::None );
}

/** @brief [ActionHookTest] 조준 감속은 남은 양이 있을 동안만 걸리고, 조준하지 않으면 다시 찬다 */
SW_TEST_CASE( ActionHookTest, AimSlowRunsOutAndRecovers )
{
    const sw::ActionHookDef def = ActionHookTestUtil::makeDef();
    sw::ActionHook          hook;
    hook.reset( def );
    SW_EXPECT_NEAR( 0.25f, hook.updateAim( true, def, 0.6f ), kHookTolerance );
    SW_EXPECT_NEAR( 0.25f, hook.updateAim( true, def, 0.6f ), kHookTolerance );
    SW_EXPECT_NEAR( 1.0f, hook.updateAim( true, def, 0.1f ), kHookTolerance );
    SW_EXPECT_NEAR( 1.0f, hook.updateAim( false, def, 1.0f ), kHookTolerance );
    SW_EXPECT_NEAR( 0.5f, hook.getAimLeft(), kHookTolerance );
}

SW_TEST_FILE_END()
