// HapticEffectTest — 진동 효과 데이터의 읽기 · 검사 · 보간과, 재생이 출력에 내는 값과 끝에서 멈추는 것(nogpu).
#include "pch.h"

#include "Engine/Platform/Input/Feedback/HapticEffectDef.h"
#include "Engine/Platform/Input/Feedback/HapticPlayback.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestHapticEffectDef )

using namespace sw;

namespace
{
    /** @brief 받은 값을 기록하는 출력입니다. */
    class RecordingFeedbackDevice final : public IInputFeedbackDevice
    {
    public:
        float32 _low{ 0.0f };
        float32 _high{ 0.0f };
        uint32  _setCount{ 0 };
        uint32  _stopCount{ 0 };

    public:
        bool setVibration( float32 lowFrequency, float32 highFrequency ) override
        {
            _low  = lowFrequency;
            _high = highFrequency;
            ++_setCount;
            return true;
        }
        void stopVibration() override
        {
            _low  = 0.0f;
            _high = 0.0f;
            ++_stopCount;
        }
    };

    constexpr const utf8* kRampXML = R"(<HapticEffectDef>
    <_listKey>
        <HapticKeyDef _time="0" _low="1" _high="0" />
        <HapticKeyDef _time="0.5" _low="0" _high="1" />
    </_listKey>
</HapticEffectDef>)";
} // namespace

SW_TEST_CASE( HapticEffectTest, InterpolatesBetweenKeysAndHoldsTheEnd )
{
    HapticEffectDef effect;
    SW_EXPECT_TRUE( effect.loadFromDetachedText( kRampXML ) );
    SW_EXPECT_NEAR( effect.getDuration().toSecondsFloat32(), 0.5f, 1.0e-6f );
    const float2 middle = effect.evaluate( 0.25f );
    SW_EXPECT_NEAR( middle._x, 0.5f, 1.0e-5f );
    SW_EXPECT_NEAR( middle._y, 0.5f, 1.0e-5f );
    const float2 after = effect.evaluate( 2.0f );
    SW_EXPECT_NEAR( after._x, 0.0f, 1.0e-6f );
    SW_EXPECT_NEAR( after._y, 1.0f, 1.0e-6f );
}

SW_TEST_CASE( HapticEffectTest, LoopWrapsAndPingPongReadsBackFromTheEnd )
{
    HapticEffectDef effect;
    SW_REQUIRE_TRUE( effect.loadFromDetachedText( kRampXML ) );
    effect._loopMode = LoopMode::Loop;
    SW_EXPECT_NEAR( effect.evaluate( 0.6f )._x, 0.8f, 1.0e-5f ); // 0.1 초로 감았다
    effect._loopMode = LoopMode::PingPong;
    SW_EXPECT_NEAR( effect.evaluate( 0.6f )._x, 0.2f, 1.0e-5f ); // 끝에서 0.1 초 되짚었다(0.4 초의 값)
    SW_EXPECT_NEAR( effect.evaluate( 1.1f )._x, 0.8f, 1.0e-5f ); // 두 길이 한 바퀴 뒤 0.1 초
}

SW_TEST_CASE( HapticEffectTest, RejectsKeysThatDoNotStartAtZeroOrGoBackInTime )
{
    SW_EXPECT_LOG( "HapticEffect.FirstKeyNotZero" );
    SW_EXPECT_LOG( "HapticEffect.BadKey" );
    SW_EXPECT_LOG( "HapticEffect.LoopWithoutLength" );
    HapticEffectDef effect;
    SW_EXPECT_FALSE( effect.loadFromDetachedText( R"(<HapticEffectDef><_listKey><HapticKeyDef _time="0.1" _low="1" _high="1" /></_listKey></HapticEffectDef>)" ) );
    SW_EXPECT_FALSE( effect.loadFromDetachedText( R"(<HapticEffectDef><_listKey><HapticKeyDef _time="0" _low="1" _high="1" /><HapticKeyDef _time="0" _low="0" _high="0" /></_listKey></HapticEffectDef>)" ) );
    SW_EXPECT_FALSE( effect.loadFromDetachedText( R"(<HapticEffectDef _loopMode="Loop"><_listKey><HapticKeyDef _time="0" _low="1" _high="1" /></_listKey></HapticEffectDef>)" ) );
}

SW_TEST_CASE( HapticEffectTest, PlaybackSendsScaledValuesAndStopsAtTheEnd )
{
    shared_ptr<HapticEffectDef> pEffect = make_shared<HapticEffectDef>();
    SW_EXPECT_TRUE( pEffect->loadFromDetachedText( kRampXML ) );

    RecordingFeedbackDevice output;
    HapticPlayback          playback;
    SW_EXPECT_TRUE( playback.start( pEffect, 0.5f, output ) );
    SW_EXPECT_NEAR( output._low, 0.5f, 1.0e-5f );
    SW_EXPECT_NEAR( output._high, 0.0f, 1.0e-5f );

    playback.advance( 0.25f, output );
    SW_EXPECT_NEAR( output._low, 0.25f, 1.0e-5f );
    SW_EXPECT_NEAR( output._high, 0.25f, 1.0e-5f );
    SW_EXPECT_TRUE( playback.isPlaying() );

    playback.advance( 0.5f, output );
    SW_EXPECT_FALSE( playback.isPlaying() );
    SW_EXPECT_EQUAL( output._stopCount, 1u );
}

SW_TEST_CASE( HapticEffectTest, ConstantEffectIsSentOnce )
{
    RecordingFeedbackDevice output;
    HapticPlayback          playback;
    SW_EXPECT_TRUE( playback.start( HapticEffectDef::createConstant( 0.3f, 0.7f, Duration::fromSeconds( 1 ) ), 1.0f, output ) );
    playback.advance( 0.1f, output );
    playback.advance( 0.1f, output );
    SW_EXPECT_EQUAL( output._setCount, 1u );
    SW_EXPECT_LOG( "HapticPlayback.NoEffect" );
    SW_EXPECT_FALSE( playback.start( nullptr, 1.0f, output ) );
}

SW_TEST_CASE( HapticEffectTest, OverlappingEffectsCombineByMaximumPerMotor )
{
    RecordingFeedbackDevice output;
    HapticPlayback          playback;
    SW_EXPECT_TRUE( playback.start( HapticEffectDef::createConstant( 0.3f, 0.9f, Duration::fromSeconds( 1 ) ), 1.0f, output ) );
    SW_EXPECT_TRUE( playback.start( HapticEffectDef::createConstant( 0.8f, 0.2f, Duration::fromSeconds( 0.2 ) ), 1.0f, output ) );
    SW_EXPECT_EQUAL( playback.getActiveCount(), 2u );
    SW_EXPECT_NEAR( output._low, 0.8f, 1.0e-6f ); // 모터마다 큰 값
    SW_EXPECT_NEAR( output._high, 0.9f, 1.0e-6f );

    playback.advance( 0.3f, output ); // 짧은 효과만 끝났다 — 긴 효과가 이어지고 출력은 멈추지 않는다
    SW_EXPECT_EQUAL( playback.getActiveCount(), 1u );
    SW_EXPECT_NEAR( output._low, 0.3f, 1.0e-6f );
    SW_EXPECT_NEAR( output._high, 0.9f, 1.0e-6f );
    SW_EXPECT_EQUAL( output._stopCount, 0u );

    playback.advance( 0.8f, output );
    SW_EXPECT_FALSE( playback.isPlaying() );
    SW_EXPECT_EQUAL( output._stopCount, 1u );
}

/** @brief [HapticEffectTest] 효과 하나를 멈추면 겹친 다른 효과는 남고, 마지막 효과를 멈추면 출력도 멈춘다 */
SW_TEST_CASE( HapticEffectTest, StoppingOneEffectKeepsTheOthers )
{
    const shared_ptr<const HapticEffectDef> pStrong = HapticEffectDef::createConstant( 0.8f, 0.2f, Duration::fromSeconds( 1 ) );
    const shared_ptr<const HapticEffectDef> pWeak   = HapticEffectDef::createConstant( 0.3f, 0.1f, Duration::fromSeconds( 1 ) );
    RecordingFeedbackDevice                 output;
    HapticPlayback                          playback;
    SW_EXPECT_TRUE( playback.start( pStrong, 1.0f, output ) );
    SW_EXPECT_TRUE( playback.start( pWeak, 1.0f, output ) );

    playback.stop( *pStrong, output );
    SW_EXPECT_EQUAL( playback.getActiveCount(), 1u );
    SW_EXPECT_NEAR( output._low, 0.3f, 1.0e-6f );
    playback.stop( *pStrong, output ); // 이미 멈춘 효과는 아무것도 바꾸지 않는다
    SW_EXPECT_EQUAL( output._stopCount, 0u );

    playback.stop( *pWeak, output );
    SW_EXPECT_FALSE( playback.isPlaying() );
    SW_EXPECT_EQUAL( output._stopCount, 1u );
}

SW_TEST_CASE( HapticEffectTest, ActiveEffectsAreCappedByDroppingTheOldest )
{
    RecordingFeedbackDevice output;
    HapticPlayback          playback;
    for ( uint32 index = 0; index < HapticPlayback::kMaxActiveEffects + 3; ++index )
    {
        SW_EXPECT_TRUE( playback.start( HapticEffectDef::createConstant( 0.1f, 0.1f, Duration::fromSeconds( 1 ) ), 1.0f, output ) );
    }
    SW_EXPECT_EQUAL( playback.getActiveCount(), HapticPlayback::kMaxActiveEffects );
}

SW_TEST_FILE_END()
