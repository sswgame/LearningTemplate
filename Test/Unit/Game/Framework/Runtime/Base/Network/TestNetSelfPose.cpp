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

/**
 * @brief [NetSelfPoseTest] uint32 끝에 가까운 확인 틱(악의적인 호스트)은 버리고 예측은 그대로 이어진다
 *        결함: 그 틱을 그대로 따라가, 기록이 uint32 끝에 닿은 동안 어긋난 자리를 받으면 다시 시뮬레이션이 멈췄다
 */
SW_TEST_CASE( NetSelfPoseTest, AckNearTheEndOfTheCounterIsRefused )
{
    NetSelfPose  self;
    const float2 track{ 0.0f, 0.0f };
    self.update( SelfPoseLink::kFrame, true, track, track, float2{ 1.0f, 0.0f }, &walk );
    const uint32 tick  = self.getTick();
    const float2 shown = self.computeShown( track );
    for ( const uint32 ack : { NetSelfPose::kMaxAck + 1u, 0xfffffffeu, 0xffffffffu } )
    {
        SW_EXPECT_TRUE( self.reconcile( ack, float2{ 9.0f, 9.0f }, &walk ) == PredictionReconcileResult::TickAhead );
        SW_EXPECT_EQUAL( tick, self.getTick() );
    }
    SW_EXPECT_NEAR( 0.0f, float2::getDistance( shown, self.computeShown( track ) ), 1.0e-5f );
}

/**
 * @brief [NetSelfPoseTest] 한 틱에 여러 번 보내도 보낸 차례의 기록은 128 틱을 덮고, 같은 틱의 차례는 모두 그 틱으로 찾는다
 *        결함: 차례마다 한 칸이라 500 fps 에서 0.26 초 뒤의 확인을 찾지 못했다(숨은 역할)
 */
SW_TEST_CASE( NetSelfPoseTest, SentInputLogCoversTicksNotFrames )
{
    constexpr uint32 kSendPerTick = 8; // 약 480 fps
    NetInputTickLog  sentLog;
    SW_EXPECT_FALSE( sentLog.findTick( 0 ).has_value() );
    uint32 sequence = 0;
    for ( uint32 tick = 0; tick < NetInputTickLog::kCapacity; ++tick )
    {
        for ( uint32 send = 0; send < kSendPerTick; ++send )
        {
            sentLog.record( ++sequence, tick );
        }
    }
    for ( const uint32 sent : { 1u, kSendPerTick, kSendPerTick + 1u, sequence } )
    {
        const optional<uint32> tick = sentLog.findTick( sent );
        SW_REQUIRE_TRUE( tick.has_value() );
        SW_EXPECT_EQUAL( ( sent - 1u ) / kSendPerTick, *tick );
    }
    SW_EXPECT_FALSE( sentLog.findTick( 0 ).has_value() );            // 서버가 아직 입력을 받지 않았다
    SW_EXPECT_FALSE( sentLog.findTick( sequence + 1u ).has_value() ); // 보낸 적 없는 차례
    sentLog.record( ++sequence, NetInputTickLog::kCapacity );
    SW_EXPECT_FALSE( sentLog.findTick( kSendPerTick ).has_value() ); // 가장 오래된 틱이 밀려났다
    SW_EXPECT_TRUE( sentLog.findTick( kSendPerTick + 1u ).has_value() );
    sentLog.record( 1, 500 ); // 새 세션이 차례를 다시 센다
    SW_EXPECT_FALSE( sentLog.findTick( sequence ).has_value() );
    SW_EXPECT_EQUAL( 500u, sentLog.findTick( 1 ).value_or( 0u ) );
}

/**
 * @brief [NetSelfPoseTest] 기록이 밀려난 차례의 확인을 받으면 예측을 끄고 호스트의 자리로 돌아가며, 다시 찾으면 호스트의 자리에서 예측을 잇는다
 *        결함: 확인을 건너뛰기만 하고 예측을 이어 어긋난 자리(환풍구 이동)에 계속 그렸다(숨은 역할)
 */
SW_TEST_CASE( NetSelfPoseTest, ForgottenInputFallsBackToTheHost )
{
    NetSelfPose     self;
    NetInputTickLog sentLog;
    const float2    served{ 1.5f, 0.0f }; // 호스트는 다른 곳으로 옮겼고 이쪽 예측은 모른다
    const float2    start{ 0.0f, 0.0f };
    uint32          sequence = 0;
    for ( uint32 frame = 0; frame < NetInputTickLog::kCapacity * 2; ++frame )
    {
        const uint32 fromTick = self.getTick();
        self.update( SelfPoseLink::kFrame, true, start, start, start, &walk );
        sentLog.record( ++sequence, fromTick );
    }
    SW_REQUIRE_TRUE( sentLog.findTick( 1 ).has_value() == false );
    for ( int32 frame = 0; frame < 60; ++frame )
    {
        self.update( SelfPoseLink::kFrame, sentLog.findTick( 1 ).has_value(), served, served, start, &walk );
    }
    SW_EXPECT_NEAR( 0.0f, float2::getDistance( served, self.computeShown( served ) ), 1.0e-2f );
    self.update( SelfPoseLink::kFrame, sentLog.findTick( sequence ).has_value(), served, served, start, &walk );
    SW_EXPECT_TRUE( self.isPredicted() );
    SW_EXPECT_NEAR( 0.0f, float2::getDistance( served, self.computeShown( served ) ), 1.0e-2f );
}

SW_TEST_FILE_END()
