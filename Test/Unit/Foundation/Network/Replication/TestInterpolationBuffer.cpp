#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Foundation/Network/Replication/InterpolationBuffer.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

namespace sw
{
    /** @struct InterpolationBufferTestAccess @brief `InterpolationBuffer` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct InterpolationBufferTestAccess
    {
        template <typename Object, typename... Args>
        static decltype( auto ) getCount( Object& self, Args&&... args )
        {
            return self.getCount( std::forward<Args>( args )... );
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestInterpolationBuffer )

// 보간 표본 줄: 틱 순 끼우기(같은 틱은 바꾸기 인자로), 상한, 구간 넷(빔 · 첫 것 앞 · 사이 · 끝 뒤, 내다보지 않는다), 다 쓴 표본 버리기, 비율 식.

using namespace sw;

namespace
{
    /** @struct NetSampleRatioTestAccess @brief `NetSampleRatio` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct NetSampleRatioTestAccess
    {
        static constexpr const utf8* kGetBlend = "getBlend";

        static float32 interpolate( const NetSampleRatio& self, float32 from, float32 to ) { return MathUtil::lerpDelta( from, to, test::ReflectedMethod<float32()>::call( self, kGetBlend ) ); }
    };

    using IntSample = InterpolationBuffer<int32>::Sample;
} // namespace

/**
 * @brief [InterpolationBufferTest] 늦게 온 옛 표본도 제자리에 들고, 같은 틱은 바꾸기 인자일 때만 바뀌고, 상한을 넘으면 가장 오래된 것을 버린다
 */
SW_TEST_CASE( InterpolationBufferTest, SamplesStayInTickOrderWithinCapacity )
{
    InterpolationBuffer<int32> buffer;
    buffer.initialize( 3 );
    buffer.insert( 10, 1, false );
    buffer.insert( 4, 2, false ); // 앞질러 온 옛 것 — 앞에 끼운다
    buffer.insert( 7, 3, false );
    buffer.insert( 7, 4, false ); // 같은 틱 — 바꾸지 않는다
    SW_EXPECT_EQUAL( 3, InterpolationBufferTestAccess::getCount( buffer ) );
    const IntSample* pFrom = nullptr;
    const IntSample* pTo   = nullptr;
    NetSampleRatio   ratio = NetSampleRatio::makeHeld();
    SW_EXPECT_TRUE( InterpolationBracketType::Between == buffer.findBracket( 8.5f, pFrom, pTo, ratio ) );
    SW_REQUIRE_NOT_NULL( pFrom );
    SW_REQUIRE_NOT_NULL( pTo );
    SW_EXPECT_EQUAL( 3, pFrom->_value );
    SW_EXPECT_EQUAL( 10u, pTo->_tick );
    SW_EXPECT_NEAR( 0.5f, NetSampleRatioTestAccess::interpolate( ratio, 0.0f, 1.0f ), 1.0e-6f );
    buffer.insert( 7, 5, true ); // 같은 틱 — 바꾼다(멈춤 확정)
    SW_EXPECT_TRUE( InterpolationBracketType::Between == buffer.findBracket( 7.0f, pFrom, pTo, ratio ) );
    SW_EXPECT_EQUAL( 5, pFrom->_value );
    SW_EXPECT_NEAR( 0.0f, NetSampleRatioTestAccess::interpolate( ratio, 0.0f, 1.0f ), 1.0e-6f );
    buffer.insert( 12, 6, false ); // 상한 3 — 가장 오래된 4 를 버린다
    SW_EXPECT_EQUAL( 3, InterpolationBufferTestAccess::getCount( buffer ) );
    SW_EXPECT_TRUE( InterpolationBracketType::BeforeFirst == buffer.findBracket( 5.0f, pFrom, pTo, ratio ) );
    SW_EXPECT_EQUAL( 7u, pFrom->_tick );
    SW_EXPECT_TRUE( pFrom == pTo );
}

/**
 * @brief [InterpolationBufferTest] 구간은 비었다 · 첫 것 앞 · 사이 · 끝 뒤 넷이고, 끝 뒤는 마지막 표본에 멈춘다(외삽하지 않는다)
 */
SW_TEST_CASE( InterpolationBufferTest, BracketHoldsTheEndsAndDoesNotExtrapolate )
{
    InterpolationBuffer<int32> buffer;
    buffer.initialize( 8 );
    const IntSample* pFrom = nullptr;
    const IntSample* pTo   = nullptr;
    NetSampleRatio   ratio = NetSampleRatio::makeHeld();
    SW_EXPECT_TRUE( InterpolationBracketType::Empty == buffer.findBracket( 1.0f, pFrom, pTo, ratio ) );
    SW_EXPECT_NULL( pFrom );
    SW_EXPECT_NULL( pTo );
    buffer.insert( 10, 1, false );
    buffer.insert( 20, 2, false );
    SW_EXPECT_TRUE( InterpolationBracketType::BeforeFirst == buffer.findBracket( 9.0f, pFrom, pTo, ratio ) );
    SW_EXPECT_EQUAL( 1, pFrom->_value );
    SW_EXPECT_TRUE( InterpolationBracketType::Between == buffer.findBracket( 15.0f, pFrom, pTo, ratio ) );
    SW_EXPECT_NEAR( 0.5f, NetSampleRatioTestAccess::interpolate( ratio, 0.0f, 1.0f ), 1.0e-6f );
    SW_EXPECT_TRUE( InterpolationBracketType::AfterLast == buffer.findBracket( 20.0f, pFrom, pTo, ratio ) );
    SW_EXPECT_EQUAL( 2, pFrom->_value );
    SW_EXPECT_TRUE( pFrom == pTo );
    SW_EXPECT_TRUE( InterpolationBracketType::AfterLast == buffer.findBracket( 25.0f, pFrom, pTo, ratio ) );
    SW_EXPECT_NEAR( 0.0f, NetSampleRatioTestAccess::interpolate( ratio, 0.0f, 1.0f ), 1.0e-6f );
}

/** @brief [InterpolationBufferTest] 칸마다의 규칙은 비율 형식이 정한다 — 잇는 칸은 사이 값, 이산 칸 · 있고 없음은 뒤 표본의 시각이 되어야 바뀐다 */
SW_TEST_CASE( InterpolationBufferTest, RatioDecidesHowEachFieldChanges )
{
    const NetSampleRatio middle = NetSampleRatio::make( 10, 14, 12.0 );
    SW_EXPECT_NEAR( 3.0f, NetSampleRatioTestAccess::interpolate( middle, 2.0f, 4.0f ), 1.0e-6f );
    SW_EXPECT_NEAR( 0.5f, NetSampleRatioTestAccess::interpolate( NetSampleRatio::make( 1u << 24, ( 1u << 24 ) + 2u, 16777217.0 ), 0.0f, 1.0f ), 1.0e-6f ); // 큰 틱에서도 비율을 잃지 않는다
    SW_EXPECT_EQUAL( 1, middle.choose( 1, 2 ) );                                                                                // 쓰러짐 · 무기는 아직이다
    SW_EXPECT_TRUE( middle.isPresent( true, false ) );                                                                          // 사라지는 몸은 그때까지 있다
    SW_EXPECT_FALSE( middle.isPresent( false, true ) );                                                                         // 생겨나는 몸은 그때부터 있다
    const NetSampleRatio end = NetSampleRatio::make( 10, 14, 99.0 );                                                            // 끝으로 자른다
    SW_EXPECT_EQUAL( 2, end.choose( 1, 2 ) );
    SW_EXPECT_TRUE( end.isPresent( false, true ) );
    SW_EXPECT_NEAR( 0.0f, NetSampleRatioTestAccess::interpolate( NetSampleRatio::make( 5, 5, 7.0 ), 0.0f, 1.0f ), 1.0e-6f ); // 뒤가 앞보다 크지 않다

    // 속도는 두 표본에서 낸다(4 틱에 8 m, 틱 0.1 초).
    const float3 from{ 0.0f, 0.0f, 0.0f };
    const float3 to{ 8.0f, 0.0f, 0.0f };
    SW_EXPECT_NEAR( 20.0f, middle.computeVelocity( from, to, Duration::fromSeconds( 0.1 ) )._x, 1.0e-4f );
    SW_EXPECT_NEAR( 0.0f, NetSampleRatio::makeHeld().computeVelocity( from, to, Duration::fromSeconds( 0.1 ) )._x, 1.0e-6f );

    // 순간 이동은 잇지 않고 속도가 0 이다.
    NetSampleRatio broken = middle;
    broken.breakAt( 3, 4 );
    SW_EXPECT_NEAR( 0.0f, broken.interpolate( from, to )._x, 1.0e-6f );
    SW_EXPECT_NEAR( 0.0f, broken.computeVelocity( from, to, Duration::fromSeconds( 0.1 ) )._x, 1.0e-6f );
}

/** @brief [InterpolationBufferTest] 각도는 짧은 쪽으로 잇는다 — 170 도와 -170 도의 가운데는 0 도가 아니라 180 도다(두 방향 모두) */
SW_TEST_CASE( InterpolationBufferTest, AnglesTakeTheShortWayAround )
{
    constexpr float32    kNearHalfTurn = 170.0f * MathUtil::kDegreeToRadian;
    const NetSampleRatio middle        = NetSampleRatio::make( 10, 14, 12.0 );
    SW_EXPECT_NEAR( MathUtil::kPi, MathUtil::abs( middle.interpolateAngle( kNearHalfTurn, -kNearHalfTurn ) ), 1.0e-4f ); // 180 도와 -180 도는 같은 각이다
    SW_EXPECT_NEAR( MathUtil::kPi, MathUtil::abs( middle.interpolateAngle( -kNearHalfTurn, kNearHalfTurn ) ), 1.0e-4f );
    const NetSampleRatio quarter = NetSampleRatio::make( 10, 14, 11.0 );
    SW_EXPECT_NEAR( 175.0f * MathUtil::kDegreeToRadian, quarter.interpolateAngle( kNearHalfTurn, -kNearHalfTurn ), 1.0e-4f );
}

/**
 * @brief [InterpolationBufferTest] 사건 뒤 흐른 시간 칸은 표본 사이에서 시간만큼 늘고, 사이에 사건이 있었으면 그 시각부터 다시 센다 — 받는 쪽이 사건을 세지 않는다
 * @details 남의 몸의 사격 반동이 이 값을 읽는다. 이산 칸(`choose`)으로 읽으면 사건이 뒤 표본의 시각까지 밀리고, 잇는 칸(`interpolate`)으로 읽으면 쏘기 전부터 값이 0 으로 줄어든다.
 */
SW_TEST_CASE( InterpolationBufferTest, ElapsedTimeRestartsAtTheEventBetweenSamples )
{
    const Duration       tick      = Duration::fromSeconds( 0.1 );
    constexpr float32    kNear     = 1.0e-5f;
    const NetSampleRatio quarter   = NetSampleRatio::make( 10, 12, 10.5 ); // 두 틱(0.2 초) 구간의 1/4 — 앞 표본 뒤 0.05 초
    const NetSampleRatio threeFour = NetSampleRatio::make( 10, 12, 11.5 ); // 앞 표본 뒤 0.15 초
    // 사건 없음: 앞 0.30 → 뒤 0.50 을 그대로 잇는다.
    SW_EXPECT_NEAR( 0.35f, quarter.interpolateElapsed( 0.30f, 0.50f, tick ), kNear );
    SW_EXPECT_NEAR( 0.45f, threeFour.interpolateElapsed( 0.30f, 0.50f, tick ), kNear );
    // 뒤 표본 0.08 초 앞(앞 표본 뒤 0.12 초)에 사건: 그 전에는 앞에서 이어 세고, 그 뒤에는 사건부터 센다.
    SW_EXPECT_NEAR( 0.35f, quarter.interpolateElapsed( 0.30f, 0.08f, tick ), kNear );
    SW_EXPECT_NEAR( 0.03f, threeFour.interpolateElapsed( 0.30f, 0.08f, tick ), kNear );
    // 상한에서 멈춘 칸(앞뒤가 같다)은 그 값 그대로다 — 쏜 적 없는 몸이 구간 안에서 막 쏜 것처럼 읽히지 않는다.
    SW_EXPECT_NEAR( 1.0f, quarter.interpolateElapsed( 1.0f, 1.0f, tick ), kNear );
    SW_EXPECT_NEAR( 1.0f, threeFour.interpolateElapsed( 0.95f, 1.0f, tick ), kNear ); // 구간 안에서 상한에 닿았다
    // 표본 하나(뒤가 없다)는 그 값이다.
    SW_EXPECT_NEAR( 0.02f, NetSampleRatio::makeHeld().interpolateElapsed( 0.02f, 0.02f, tick ), kNear );
}

/**
 * @brief [InterpolationBufferTest] 다 쓴 표본은 렌더 틱 이하의 마지막 하나(보간의 앞)만 남기고, 둘보다 적게는 줄이지 않는다
 */
SW_TEST_CASE( InterpolationBufferTest, ConsumedSamplesKeepOneBehindTheRenderTick )
{
    InterpolationBuffer<int32> buffer;
    buffer.initialize( 8 );
    for ( uint32 tick = 0; tick <= 18; tick += 6 )
    {
        buffer.insert( tick, static_cast<int32>( tick ), false );
    }
    buffer.removeConsumed( 13.0f ); // 0 · 6 을 버리고 12 · 18 이 남는다
    SW_EXPECT_EQUAL( 2, InterpolationBufferTestAccess::getCount( buffer ) );
    const IntSample* pFrom = nullptr;
    const IntSample* pTo   = nullptr;
    NetSampleRatio   ratio = NetSampleRatio::makeHeld();
    SW_EXPECT_TRUE( InterpolationBracketType::Between == buffer.findBracket( 13.0f, pFrom, pTo, ratio ) );
    SW_EXPECT_EQUAL( 12u, pFrom->_tick );
    buffer.removeConsumed( 100.0f ); // 둘 — 더 줄이지 않는다
    SW_EXPECT_EQUAL( 2, InterpolationBufferTestAccess::getCount( buffer ) );
    buffer.clear();
    SW_EXPECT_TRUE( buffer.isEmpty() );
}

SW_TEST_FILE_END()
