// NetSelfPoseTest — 내 몸을 입력한 프레임에 움직여 그리고 호스트의 자리와 맞추는 규칙(nogpu, 연결 없음 — 늦게 닿는 두 줄을 흉내 낸다).
#include "pch.h"

#include "Core/Container/vector.h"

#include "Game/Framework/Runtime/Base/Network/NetSelfPose.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestNetSelfPose )

using namespace sw;

namespace
{
    constexpr float32 kWalkSpeed = 5.0f;

    float2 walk( const float2& position, const float2& move, float32 seconds )
    {
        return position + move * ( kWalkSpeed * seconds );
    }

    /** @brief 호스트와 클라이언트가 같은 60 Hz 프레임으로 돌고, 입력과 자리가 저마다 @p _delay 프레임 늦게 닿는 판입니다. */
    struct SelfPoseLink
    {
        struct Input
        {
            uint32 _arrival{ 0 };
            uint32 _tick{ 0 };
            float2 _move{ 0.0f, 0.0f };
        };
        struct Sample
        {
            uint32 _arrival{ 0 };
            uint32 _ack{ 0 };
            float2 _position{ 0.0f, 0.0f };
        };

        static constexpr uint32      kSampleInterval = 6;
        static constexpr GameSeconds kFrame{ NetClock::kTickStep };

        NetSelfPose    _self{};
        NetInputAck    _ack{};
        vector<Input>  _listInput{};
        vector<Sample> _listSample{};
        float2         _hostPosition{ 0.0f, 0.0f };
        float2         _hostMove{ 0.0f, 0.0f };
        float2         _served{ 0.0f, 0.0f };
        float2         _sentMove{ 0.0f, 0.0f };
        uint32         _frame{ 0 };
        uint32         _delay{ 0 };
        bool           _bServed{ false };

        void send( const float2& move )
        {
            _sentMove = move;
            _listInput.push_back( Input{ _frame + _delay, _self.getTick(), move } );
        }

        void stepClient()
        {
            for ( const Sample& sample : _listSample )
            {
                if ( sample._arrival != _frame || sample._ack == 0 )
                    continue;
                _served  = sample._position;
                _bServed = true;
                (void)_self.reconcile( sample._ack, sample._position, &walk );
            }
            _self.update( kFrame, _bServed, _served, _served, _sentMove, &walk );
        }

        void stepHost()
        {
            for ( const Input& input : _listInput )
            {
                if ( input._arrival != _frame )
                    continue;
                _ack.receive( input._tick );
                _hostMove = input._move;
            }
            _hostPosition = walk( _hostPosition, _hostMove, NetClock::kTickStep );
            _ack.advance( kFrame );
            if ( _frame % kSampleInterval == 0 )
                _listSample.push_back( Sample{ _frame + _delay, _ack.computeTick(), _hostPosition } );
        }

        void run( uint32 frameCount )
        {
            for ( uint32 index = 0; index < frameCount; ++index )
            {
                stepClient();
                stepHost();
                ++_frame;
            }
        }
    };
} // namespace

/** @brief [NetSelfPoseTest] 입력을 받지 않은 자리(호스트 · 동료 판단이 모는 몸)는 시간이 흘러도 확인 틱이 0 이고, 떠난 사람의 것은 다음 사람에게 남지 않는다 */
SW_TEST_CASE( NetSelfPoseTest, AckCountsOnlyAfterAnInput )
{
    NetInputAck ack;
    ack.advance( GameSeconds{ 1.0f } );
    SW_EXPECT_EQUAL( 0u, ack.computeTick() );
    ack.receive( 40 );
    ack.advance( GameSeconds{ NetClock::kTickStep * 3.0f } );
    SW_EXPECT_EQUAL( 43u, ack.computeTick() );
    ack.reset();
    ack.advance( GameSeconds{ 1.0f } );
    SW_EXPECT_EQUAL( 0u, ack.computeTick() );
}

/**
 * @brief [NetSelfPoseTest] 이동을 보낸 프레임에 그리는 자리가 움직인다. 고정 틱이 차지 않는 짧은 프레임에도 그렇다
 *        결함: 자기 몸도 표본 두 간격 뒤를 그려 누른 뒤 0.13~0.2 초를 서 있었다(항해 · 보스 레이드 · 숨은 역할의 클라이언트)
 */
SW_TEST_CASE( NetSelfPoseTest, BodyMovesInTheFrameOfTheInput )
{
    for ( const float32 frameSeconds : { NetClock::kTickStep, NetClock::kTickStep * 0.4f } )
    {
        NetSelfPose  self;
        const float2 start{ 1.0f, 2.0f };
        self.update( GameSeconds{ frameSeconds }, true, start, start, float2{ 0.0f, 0.0f }, &walk );
        const float2 before = self.computeShown( start );
        SW_EXPECT_NEAR( 0.0f, float2::getDistance( start, before ), 1.0e-5f );
        self.update( GameSeconds{ frameSeconds }, true, start, start, float2{ 1.0f, 0.0f }, &walk );
        SW_EXPECT_TRUE( self.computeShown( start )._x > before._x + kWalkSpeed * frameSeconds * 0.5f );
    }
}

/**
 * @brief [NetSelfPoseTest] 드물게 보낸 입력으로 늦은 회선에서 일정하게 걸으면 보정이 없다 — 호스트가 돌려주는 틱이 그 자리의 틱이다
 */
SW_TEST_CASE( NetSelfPoseTest, SteadyWalkUnderDelayNeedsNoCorrection )
{
    SelfPoseLink link;
    link._delay = 9;
    link.send( float2{ 0.0f, 0.0f } );
    link.run( 60 );
    SW_REQUIRE_TRUE( link._self.isPredicted() );
    link.send( float2{ 1.0f, 0.0f } );
    link.run( 90 );
    link.send( float2{ 0.0f, 1.0f } );
    link.run( 90 );
    link.send( float2{ 0.0f, 0.0f } );
    link.run( 60 );
    SW_EXPECT_EQUAL( 0u, link._self.getCorrectionCount() );
    SW_EXPECT_NEAR( 7.5f, link._hostPosition._x, 1.0e-3f );
    SW_EXPECT_NEAR( 0.0f, float2::getDistance( link._hostPosition, link._self.computeShown( link._served ) ), 1.0e-3f );
}

/**
 * @brief [NetSelfPoseTest] 호스트의 자리가 예측과 다르면(밀려났다) 호스트의 자리로 맞춰지고, 그 차이는 한 프레임에 뛰지 않고 녹는다
 */
SW_TEST_CASE( NetSelfPoseTest, WrongPredictionIsPulledToTheHost )
{
    SelfPoseLink link;
    link._delay = 3;
    link.send( float2{ 0.0f, 0.0f } );
    link.run( 30 );
    link._hostPosition = float2{ 0.0f, 1.0f };
    float32 previousY  = link._self.computeShown( link._served )._y;
    float32 largestY   = 0.0f;
    for ( int32 frame = 0; frame < 60; ++frame )
    {
        link.run( 1 );
        const float32 shownY = link._self.computeShown( link._served )._y;
        largestY             = MathUtil::max( largestY, shownY - previousY );
        previousY            = shownY;
    }
    SW_EXPECT_EQUAL( 1u, link._self.getCorrectionCount() );
    SW_EXPECT_NEAR( 1.0f, previousY, 1.0e-2f );
    SW_EXPECT_TRUE( largestY < 0.5f );
}

/**
 * @brief [NetSelfPoseTest] 클라이언트가 멈춘 동안 호스트는 유지한 입력으로 더 걸었다. 확인 틱이 앞서면 틱을 다시 맞추고, 다시 보낸 입력 뒤에는 자리가 같다
 */
SW_TEST_CASE( NetSelfPoseTest, LostClientTimeIsCountedAgain )
{
    SelfPoseLink link;
    link._delay = 2;
    link.send( float2{ 0.0f, 0.0f } );
    link.run( 30 );
    link.send( float2{ 1.0f, 0.0f } );
    link.run( 30 );
    for ( int32 frame = 0; frame < 30; ++frame )
    {
        link.stepHost(); // 이쪽 프레임은 돌지 않았다
        ++link._frame;
    }
    link.run( 30 );
    link.send( float2{ 1.0f, 0.0f } );
    link.run( 30 );
    link.send( float2{ 0.0f, 0.0f } );
    link.run( 60 );
    SW_EXPECT_NEAR( 0.0f, float2::getDistance( link._hostPosition, link._self.computeShown( link._served ) ), NetSelfPose::kTolerance + 1.0e-2f );
}

/**
 * @brief [NetSelfPoseTest] 예측을 끄면(쓰러짐 · 자동 플레이) 표본을 이은 자리로 돌아가되 한 프레임에 뛰지 않는다
 */
SW_TEST_CASE( NetSelfPoseTest, TurningPredictionOffBlendsBackToTheTrack )
{
    NetSelfPose  self;
    const float2 track{ 0.0f, 0.0f };
    for ( int32 frame = 0; frame < 12; ++frame )
    {
        self.update( SelfPoseLink::kFrame, true, track, track, float2{ 1.0f, 0.0f }, &walk );
    }
    const float32 predicted = self.computeShown( track )._x;
    SW_REQUIRE_TRUE( predicted > 0.9f );
    self.update( SelfPoseLink::kFrame, false, track, track, float2{ 1.0f, 0.0f }, &walk );
    SW_EXPECT_TRUE( self.computeShown( track )._x > predicted * 0.5f );
    for ( int32 frame = 0; frame < 60; ++frame )
    {
        self.update( SelfPoseLink::kFrame, false, track, track, float2{ 1.0f, 0.0f }, &walk );
    }
    SW_EXPECT_NEAR( 0.0f, self.computeShown( track )._x, 1.0e-3f );
}

/**
 * @brief [NetSelfPoseTest] 자리의 기준이 바뀌면(다른 갑판) 앞 자리와의 차이를 녹이지 않고 새 자리에서 시작하며, 틱은 이어 센다
 */
SW_TEST_CASE( NetSelfPoseTest, ClearedPredictionStartsAtTheNewPlace )
{
    NetSelfPose  self;
    const float2 first{ 0.0f, 0.0f };
    const float2 second{ 4.0f, 0.0f };
    self.update( SelfPoseLink::kFrame, true, first, first, float2{ 1.0f, 0.0f }, &walk );
    const uint32 tick = self.getTick();
    self.clearPrediction();
    SW_EXPECT_EQUAL( tick, self.getTick() );
    self.update( SelfPoseLink::kFrame, true, second, second, float2{ 0.0f, 0.0f }, &walk );
    SW_EXPECT_NEAR( 0.0f, float2::getDistance( second, self.computeShown( second ) ), 1.0e-4f );
}

SW_TEST_FILE_END()
