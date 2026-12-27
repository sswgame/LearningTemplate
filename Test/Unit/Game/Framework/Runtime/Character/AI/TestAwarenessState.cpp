#include "pch.h"

#include "Game/Framework/Runtime/Character/AI/AwarenessState.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"

SW_TEST_FILE_BEGIN( TestAwarenessState )

// AwarenessStateTest — 의심 → 수색 → 발각 단계, 소리만으로는 수색까지, 놓친 뒤 수색을 거쳐 가라앉기.

using namespace sw;

namespace
{
    constexpr float32 kStep = 0.1f;

    void advance( AwarenessState& state, const AwarenessSettings& settings, const AwarenessInput& input, int32 stepCount )
    {
        for ( int32 step = 0; step < stepCount; ++step )
        {
            state.update( settings, input, kStep );
        }
    }
} // namespace

SW_TEST_CASE( AwarenessStateTest, SightRaisesAlertThenSearchCalmsDown )
{
    const AwarenessSettings settings;
    AwarenessState          state;
    AwarenessInput          seen;
    seen._bSeen      = SW_TRUE;
    seen._closeness  = 1.0f;
    seen._visibility = 1.0f;
    seen._position   = float3{ 1.0f, 0.0f, 2.0f };
    advance( state, settings, seen, 1 ); // 0.15 — 아직 모른다
    SW_EXPECT_TRUE( state._stage == AwarenessLevel::Unaware );
    advance( state, settings, seen, 10 );
    SW_EXPECT_TRUE( state._stage == AwarenessLevel::Alerted );

    const AwarenessInput nothing;
    advance( state, settings, nothing, 31 ); // 놓치고 3 초
    SW_EXPECT_TRUE( state._stage == AwarenessLevel::Searching );
    advance( state, settings, nothing, 81 ); // 수색 8 초
    SW_EXPECT_TRUE( state._stage == AwarenessLevel::Suspicious );
    advance( state, settings, nothing, 20 );
    SW_EXPECT_TRUE( state._stage == AwarenessLevel::Unaware );
    SW_EXPECT_TRUE( state._bCautious == SW_TRUE ); // 경계 태세는 남는다
}

SW_TEST_CASE( AwarenessStateTest, NoiseAloneNeverAlerts )
{
    const AwarenessSettings settings;
    AwarenessState          state;
    AwarenessInput          heard;
    heard._bHeard   = SW_TRUE;
    heard._position = float3{ 3.0f, 0.0f, 0.0f };
    advance( state, settings, heard, 3 ); // 0.3 — 의심
    SW_EXPECT_TRUE( state._stage == AwarenessLevel::Suspicious );
    advance( state, settings, heard, 100 );
    SW_EXPECT_TRUE( state._stage == AwarenessLevel::Searching );
}

SW_TEST_FILE_END()
