// AnimationNotifyCrossingTest — 클립 커서의 알림 문턱(공용 구간 `PlaybackSegment` 규칙): 반복 경계 · 끝 시각 · 큰 dt 에서 알림이 지날 때마다 한 번(nogpu).
#include "pch.h"

#include "Core/Container/vector.h"

#include "Engine/Animation/Core/IAnimationPlayable.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAnimationNotifyCrossing )

using namespace sw;

namespace
{
    struct AnimationNotifyCrossingTestUtil
    {
        /** @brief 0 · 0.5 · 1(끝) 초에 알림이 있는 1 초 클립의 트랙입니다. */
        static AnimationNotifyTrack makeTrack()
        {
            AnimationNotifyTrack track;
            for ( const float32 time : { 0.0f, 0.5f, 1.0f } )
            {
                AnimationNotifyEvent event{};
                event._name = hashed_string( time == 0.0f ? "Start" : ( time == 0.5f ? "Middle" : "End" ) );
                event._time = time;
                track.addEvent( event );
            }
            return track;
        }

        static uint32 countNamed( const vector<AnimationFiredNotify>& firedList, const utf8* pName )
        {
            uint32 count = 0;
            for ( const AnimationFiredNotify& fired : firedList )
            {
                count += fired._name == hashed_string( pName ) ? 1u : 0u;
            }
            return count;
        }
    };
} // namespace

/** @brief [AnimationNotifyCrossingTest] 60 Hz 로 2.83 초 반복 재생하면 처음 알림은 시작 + 바퀴마다, 가운데는 지날 때마다, 끝 알림은 되감을 때마다 한 번이다(누적 시각이 경계 위 · 아래여도) */
SW_TEST_CASE( AnimationNotifyCrossingTest, LoopFiresEachNotifyOncePerPass )
{
    using Util                       = AnimationNotifyCrossingTestUtil;
    const AnimationNotifyTrack track = Util::makeTrack();
    AnimationClipCursor        cursor;
    cursor.reset();
    vector<AnimationFiredNotify> firedList;
    for ( int32 stepIndex = 0; stepIndex < 170; ++stepIndex )
    {
        track.collectFired( cursor.advance( 1.0f / 60.0f, 1.0f, LoopMode::Loop ), 1.0f, 1.0f, nullptr, firedList );
    }
    SW_EXPECT_EQUAL( 3u, Util::countNamed( firedList, "Start" ) );
    SW_EXPECT_EQUAL( 3u, Util::countNamed( firedList, "Middle" ) );
    SW_EXPECT_EQUAL( 2u, Util::countNamed( firedList, "End" ) );
}

/** @brief [AnimationNotifyCrossingTest] 반복하지 않는 재생은 끝 알림을 끝에 닿는 걸음에 한 번 쏘고, 끝에 선 뒤의 걸음은 아무것도 지나지 않는다 */
SW_TEST_CASE( AnimationNotifyCrossingTest, NonLoopingEndFiresOnce )
{
    using Util                       = AnimationNotifyCrossingTestUtil;
    const AnimationNotifyTrack track = Util::makeTrack();
    AnimationClipCursor        cursor;
    cursor.reset();
    vector<AnimationFiredNotify> firedList;
    for ( int32 stepIndex = 0; stepIndex < 90; ++stepIndex )
    {
        track.collectFired( cursor.advance( 1.0f / 60.0f, 1.0f, LoopMode::Once ), 1.0f, 1.0f, nullptr, firedList );
    }
    SW_EXPECT_EQUAL( 1u, Util::countNamed( firedList, "Start" ) );
    SW_EXPECT_EQUAL( 1u, Util::countNamed( firedList, "Middle" ) );
    SW_EXPECT_EQUAL( 1u, Util::countNamed( firedList, "End" ) );
}

/** @brief [AnimationNotifyCrossingTest] 큰 dt 한 걸음이 두 바퀴를 넘으면 지난 바퀴마다 센다 — 가운데 알림은 0.25 → 2.75 초 동안 세 번 지났다 */
SW_TEST_CASE( AnimationNotifyCrossingTest, LargeStepCountsEveryPassedLoop )
{
    using Util                       = AnimationNotifyCrossingTestUtil;
    const AnimationNotifyTrack track = Util::makeTrack();
    AnimationClipCursor        cursor;
    cursor.reset( 0.25f );
    vector<AnimationFiredNotify> firedList;
    track.collectFired( cursor.advance( 0.0f, 1.0f, LoopMode::Loop ), 1.0f, 1.0f, nullptr, firedList ); // 첫 걸음(시작 시각 포함) — 0.25 에는 알림이 없다
    SW_EXPECT_TRUE( firedList.empty() );
    track.collectFired( cursor.advance( 2.5f, 1.0f, LoopMode::Loop ), 1.0f, 1.0f, nullptr, firedList );
    SW_EXPECT_EQUAL( 3u, Util::countNamed( firedList, "Middle" ) );
    SW_EXPECT_EQUAL( 2u, Util::countNamed( firedList, "End" ) );
    SW_EXPECT_EQUAL( 2u, Util::countNamed( firedList, "Start" ) );
}

/** @brief [AnimationNotifyCrossingTest] 아주 짧은 클립에 큰 걸음 · NaN · 무한 걸음이 와도 감김 횟수는 상한에서 멈추고 시각은 한 바퀴 안에 남는다(float → uint32 직캐스트를 하지 않는다) */
SW_TEST_CASE( AnimationNotifyCrossingTest, HugeStepWrapCountIsCapped )
{
    AnimationClipCursor cursor;
    cursor.reset();
    const AnimationTimeStep huge = cursor.advance( 1.0e9f, 1.0e-6f, LoopMode::Loop );
    SW_EXPECT_EQUAL( AnimationTimeStep::kMaxWrapCount, huge._wrapCount );
    SW_EXPECT_TRUE( cursor.getTime() >= 0.0f && cursor.getTime() < 1.0e-6f );
    for ( const float32 delta : { std::numeric_limits<float32>::quiet_NaN(), std::numeric_limits<float32>::infinity() } )
    {
        const AnimationTimeStep step = cursor.advance( delta, 1.0f, LoopMode::Loop );
        SW_EXPECT_EQUAL( 0u, step._wrapCount );
        SW_EXPECT_TRUE( cursor.getTime() >= 0.0f && cursor.getTime() < 1.0f );
    }
}

/** @brief [AnimationNotifyCrossingTest] 저장 값으로 되돌릴 때 NaN · 음수 시각은 거절하고 커서를 그대로 둔다 */
SW_TEST_CASE( AnimationNotifyCrossingTest, RestoreRefusesNonFiniteOrNegativeTime )
{
    AnimationClipCursor cursor;
    SW_REQUIRE_TRUE( cursor.restore( 0.5f, false ) );
    SW_EXPECT_FALSE( cursor.restore( std::numeric_limits<float32>::quiet_NaN(), true ) );
    SW_EXPECT_FALSE( cursor.restore( -1.0f, true ) );
    SW_EXPECT_NEAR( 0.5f, cursor.getTime(), 0.0f );
    SW_EXPECT_FALSE( cursor.isFresh() );
}

SW_TEST_FILE_END()
