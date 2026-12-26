// ReadLimits · WriteLimits · narrowLength — 위조 개수, NaN · 무한대, 길이 · 비트 수 넘침을 거르는지.
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Serialization/ReadLimits.h"

#include "Framework/TestCaseRegistration.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestReadLimits )

using namespace sw;

/**
 * @brief [ReadLimitsTest] 위조된 개수는 상한이나 남은 크기에서 걸린다. 개수 검사는 나눗셈이라 넘친 곱이 통과하지 않는다
 */
SW_TEST_CASE( ReadLimitsTest, CraftedCountsAreRefused )
{
    SW_EXPECT_TRUE( ReadLimits::canHoldCount( 3, 4, 12 ) );
    SW_EXPECT_FALSE( ReadLimits::canHoldCount( 4, 4, 12 ) );
    SW_EXPECT_FALSE( ReadLimits::canHoldCount( uint64{ 1 } << 62, 8, 16 ) ); // 곱하면 2^65 가 넘쳐 0 이 되어 통과할 값
    SW_EXPECT_TRUE( ReadLimits::canHoldCount( 16, 0, 16 ) );                 // 크기 0 은 1 로 본다
    SW_EXPECT_FALSE( ReadLimits::canHoldCount( 17, 0, 16 ) );

    constexpr ReadLimits kLimits{ 100, 4096, 8 };
    SW_EXPECT_TRUE( kLimits.allowsCounted( 100 ) && ReadLimits::canHoldCount( 100, 1, 1000 ) );
    SW_EXPECT_TRUE( ReadLimits::canHoldCount( 101, 1, 1000 ) ); // 남은 크기는 되지만
    SW_EXPECT_FALSE( kLimits.allowsCounted( 101 ) );            // 상한을 넘는다
    SW_EXPECT_TRUE( kLimits.allowsCounted( 50 ) );
    SW_EXPECT_FALSE( ReadLimits::canHoldCount( 50, 4, 100 ) ); // 상한 안이지만 남은 바이트에 담기지 않는다
    SW_EXPECT_FALSE( kLimits.allowsCounted( 0xFFFFFFFFu ) );   // 위조 개수
    SW_EXPECT_TRUE( kLimits.allowsCounted( 100 ) );
    SW_EXPECT_FALSE( kLimits.allowsCounted( 101 ) );
    SW_EXPECT_TRUE( kLimits.allowsByteCount( 4096 ) );
    SW_EXPECT_FALSE( kLimits.allowsByteCount( 4097 ) );
    SW_EXPECT_TRUE( kLimits.allowsAppendedBytes( 4092, 4 ) );
    SW_EXPECT_FALSE( kLimits.allowsAppendedBytes( 4092, 5 ) );
    SW_EXPECT_FALSE( kLimits.allowsAppendedBytes( 4097, 0 ) );
    SW_EXPECT_FALSE( kLimits.allowsAppendedBytes( 16, ~uint64{ 0 } - 8 ) ); // 더하면 넘쳐 작은 수가 될 값
    SW_EXPECT_TRUE( kLimits.allowsDepth( 8 ) );
    SW_EXPECT_FALSE( kLimits.allowsDepth( 9 ) );
}

/**
 * @brief [ReadLimitsTest] NaN · 무한대는 유한하지 않다. 가장 큰 유한값 · 비정규 수 · 음의 0 은 유한하다
 */
SW_TEST_CASE( ReadLimitsTest, NonFiniteFloatsAreRefused )
{
    SW_EXPECT_FALSE( MathUtil::isFinite( std::numeric_limits<float32>::quiet_NaN() ) );
    SW_EXPECT_FALSE( MathUtil::isFinite( std::numeric_limits<float32>::infinity() ) );
    SW_EXPECT_FALSE( MathUtil::isFinite( -std::numeric_limits<float32>::infinity() ) );
    SW_EXPECT_FALSE( MathUtil::isFinite( BitUtil::bitsToFloat( 0x7F800001u ) ) ); // 신호 NaN
    SW_EXPECT_TRUE( MathUtil::isFinite( std::numeric_limits<float32>::max() ) );
    SW_EXPECT_TRUE( MathUtil::isFinite( std::numeric_limits<float32>::denorm_min() ) );
    SW_EXPECT_TRUE( MathUtil::isFinite( -0.0f ) );

    SW_EXPECT_FALSE( MathUtil::isFinite( std::numeric_limits<float64>::quiet_NaN() ) );
    SW_EXPECT_FALSE( MathUtil::isFinite( -std::numeric_limits<float64>::infinity() ) );
    SW_EXPECT_TRUE( MathUtil::isFinite( std::numeric_limits<float64>::max() ) );
    SW_EXPECT_TRUE( MathUtil::isFinite( std::numeric_limits<float64>::denorm_min() ) );
}

/**
 * @brief [ReadLimitsTest] 좁은 접두에 담기지 않는 길이는 nullopt 이고, 비트 스트림에 더할 비트가 상한을 넘으면 false 다(int32 로 더하면 넘쳐 음수가 될 값)
 */
SW_TEST_CASE( ReadLimitsTest, OverflowingLengthsAreRefused )
{
    const optional<uint32> fits = WriteLimits::narrowLength<uint32>( uint64{ 0xFFFFFFFFu } );
    SW_REQUIRE_TRUE( fits.has_value() );
    SW_EXPECT_EQUAL( 0xFFFFFFFFu, *fits );
    SW_EXPECT_FALSE( WriteLimits::narrowLength<uint32>( uint64{ 0x100000000ull } ).has_value() ); // 잘라 쓰면 0 이 될 길이
    SW_EXPECT_FALSE( WriteLimits::narrowLength<uint16>( size_t{ 65536 } ).has_value() );
    SW_EXPECT_TRUE( WriteLimits::narrowLength<uint64>( uint32{ 7 } ).has_value() );

    SW_EXPECT_TRUE( WriteLimits::canAppendBits( 0, WriteLimits::kMaxBitStreamBitCount ) );
    SW_EXPECT_FALSE( WriteLimits::canAppendBits( 1, WriteLimits::kMaxBitStreamBitCount ) );
    SW_EXPECT_FALSE( WriteLimits::canAppendBits( WriteLimits::kMaxBitStreamBitCount - 7, 8 ) );
    SW_EXPECT_FALSE( WriteLimits::canAppendBits( 0, -1 ) );
    SW_EXPECT_FALSE( WriteLimits::canAppendBits( 0, int64{ std::numeric_limits<int32>::max() } * 8 ) ); // 바이트 수 × 8 이 int32 를 넘는 값
    // 쓰는 쪽 상한은 읽는 쪽이 받는 바이트 수 안이다.
    static_assert( WriteLimits::kMaxBitStreamBitCount / 8 <= ReadLimits::kMaxBitStreamByteCount, "a written bit stream must fit the reader's byte limit" );
}

SW_TEST_FILE_END()
