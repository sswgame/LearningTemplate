// NetPoseTrackTest — 호스트가 간격을 두고 보낸 여러 몸의 자세를 서버 시계 위에서 잇는 규칙(nogpu).
#include "pch.h"

#include "Core/Time/Duration.h"
#include "Core/Math/MathUtil.h"

#include "Game/Framework/Runtime/Base/Network/NetPoseTrack.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestNetPoseTrack )

using namespace sw;

namespace
{
    struct NetPoseTrackTestInternal
    {
        static constexpr Duration kInterval  = Duration::fromMilliseconds( 100 );
        static constexpr float32  kMoveSpeed = 6.0f;
        static constexpr float32  kTolerance = MathUtil::kLooseEpsilon;

        static void observe( NetPoseTrack& track, uint32 serverTick, float32 z )
        {
            SW_EXPECT_TRUE( track.beginSample( serverTick, kInterval ) );
            track.observe( 0, float3{ 0.0f, 0.0f, z }, 0.0f, kMoveSpeed );
        }
    };
} // namespace

/**
 * @brief [NetPoseTrackTest] 0.1 초마다 온 자세를 60 Hz 로 그리면 프레임마다 같은 거리를 간다.
 *        결함: 받은 자리에 바로 놓아 다섯 프레임을 서고 한 프레임에 여섯 프레임치를 뛰었다(항해 · 보스 레이드 · 숨은 역할의 클라이언트)
 */
SW_TEST_CASE( NetPoseTrackTest, SnapshotsBecomeEvenSteps )
{
    using Internal = NetPoseTrackTestInternal;
    NetClock clock;
    clock.reset( NetPeerRole::Client );
    NetPoseTrack track;
    SW_EXPECT_FALSE( track.findPose( 0 ).has_value() );

    float32 previousZ = 0.0f;
    for ( uint32 frame = 0; frame < 120; ++frame )
    {
        if ( frame % 6 == 0 )
            Internal::observe( track, frame, Internal::kMoveSpeed * NetClock::kTickStep * static_cast<float32>( frame ) );
        else
            SW_EXPECT_FALSE( track.beginSample( frame - frame % 6, Internal::kInterval ) ); // 마지막 판을 프레임마다 다시 넣는 디렉터가 있다
        track.follow( clock );
        const optional<NetPoseTrack::TrackPose> pose = track.findPose( 0 );
        SW_REQUIRE_TRUE( pose.has_value() );
        if ( frame > 30 )
            SW_EXPECT_NEAR( Internal::kMoveSpeed * NetClock::kTickStep, pose->_position._z - previousZ, 2.0e-3f );
        SW_EXPECT_NEAR( NetClock::kTickStep * static_cast<float32>( frame % 6 ), track.getSecondsSinceSample(), 2.0e-3f );
        previousZ = pose->_position._z;
        clock.advance( GameSeconds{ NetClock::kTickStep } );
    }
}

/**
 * @brief [NetPoseTrackTest] 낼 수 없는 거리는 잇지 않고 뒤 표본의 시각에 옮기며, 서버 틱이 줄면(새 월드) 새 표본만 쓴다
 */
SW_TEST_CASE( NetPoseTrackTest, JumpsAndNewWorldsAreNotBlended )
{
    using Internal = NetPoseTrackTestInternal;
    NetClock clock;
    clock.reset( NetPeerRole::Client );
    NetPoseTrack track;
    Internal::observe( track, 100, 0.0f );
    Internal::observe( track, 106, 300.0f );
    clock.observe( 115 ); // 그리는 시각은 12 틱 뒤인 103 이다
    track.follow( clock );
    SW_EXPECT_NEAR( 0.0f, track.findPose( 0 )->_position._z, Internal::kTolerance );
    clock.observe( 118 );
    track.follow( clock );
    SW_EXPECT_NEAR( 300.0f, track.findPose( 0 )->_position._z, Internal::kTolerance );

    clock.reset( NetPeerRole::Client );
    track.follow( clock ); // 새 월드의 첫 판이 오기 전 프레임이다 — 이미 알린 옛 틱을 되감은 시계에 다시 넣지 않는다
    SW_EXPECT_FALSE( clock.hasServerTick() );
    Internal::observe( track, 6, 20.0f );
    track.follow( clock );
    SW_EXPECT_NEAR( 6.0, clock.getServerTick(), 1.0e-6 );
    SW_EXPECT_NEAR( 20.0f, track.findPose( 0 )->_position._z, Internal::kTolerance );
}

/**
 * @brief [NetPoseTrackTest] 바로 앞 표본에 없던 몸(시야 밖에 있다 다시 보인 사람)은 옛 자리에서 이어 오지 않고 새 자리에서 시작한다
 */
SW_TEST_CASE( NetPoseTrackTest, ReturningBodyStartsWhereItReappears )
{
    using Internal = NetPoseTrackTestInternal;
    NetClock clock;
    clock.reset( NetPeerRole::Client );
    NetPoseTrack track;
    Internal::observe( track, 100, 0.0f );
    SW_REQUIRE_TRUE( track.beginSample( 106, Internal::kInterval ) ); // 이 표본에는 몸이 없다
    Internal::observe( track, 112, 1.0f );                            // 걸어갈 수 있는 거리라 거리만으로는 못 가른다
    clock.observe( 118 );                                             // 그리는 시각 106 은 두 자리의 가운데다
    track.follow( clock );
    SW_EXPECT_NEAR( 1.0f, track.findPose( 0 )->_position._z, Internal::kTolerance );
    SW_EXPECT_FALSE( track.findPose( 1 ).has_value() );
}

SW_TEST_FILE_END()
