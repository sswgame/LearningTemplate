// LayoutFieldCodecTest — 고정 배치 코덱의 글자 필드: 상한 · 잘림 · 깨진 UTF-8 · NUL 을 읽기에서 막는다. 클라이언트 글자의 입구이다(nogpu).
#include "pch.h"

#include "Core/Serialization/BitWriter.h"

#include "Engine/Data/Serialization/Layout/LayoutSerializer.h"
#include "Engine/Data/Serialization/Layout/LayoutFieldCodec.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestLayoutFieldCodec )

using namespace sw;

namespace
{
    /** @brief 글자를 쓰고 그대로 읽습니다. */
    struct LayoutTextRoundTrip
    {
        static LayoutReadResult run( string_view text, uint32 writeMax, uint32 readMax, string& outText )
        {
            BitWriter writer;
            SW_EXPECT_TRUE( LayoutFieldCodec::writeString( writer, string( text ), writeMax ) );
            const vector<uint8> bytes = writer.getBytes();
            BitReader           reader( bytes.data(), static_cast<int32>( bytes.size() ) );
            return LayoutFieldCodec::readString( reader, readMax, outText );
        }
    };
} // namespace

/** @brief [LayoutFieldCodecTest] 올바른 글은 그대로 읽는다 — 빈 글 · 한글 · 줄바꿈 */
SW_TEST_CASE( LayoutFieldCodecTest, ValidTextRoundTrips )
{
    for ( const string_view text : { string_view( "" ), string_view( "plain" ), string_view( "한글 이름\n둘째 줄" ) } )
    {
        string read;
        SW_EXPECT_TRUE( LayoutTextRoundTrip::run( text, 64, 64, read ) == LayoutReadResult::Ok );
        SW_EXPECT_EQUAL( string( text ), read );
    }
}

/** @brief [LayoutFieldCodecTest] 깨진 UTF-8 · 끊긴 글자 · 가운데 NUL 은 InvalidText 다 — 저장되어 다른 사람에게 나가기 전에 막는다 */
SW_TEST_CASE( LayoutFieldCodecTest, BrokenTextIsRefused )
{
    string read;
    SW_EXPECT_TRUE( LayoutTextRoundTrip::run( "bad\xFFtext", 64, 64, read ) == LayoutReadResult::InvalidText );
    SW_EXPECT_TRUE( LayoutTextRoundTrip::run( "cut\xED\x95", 64, 64, read ) == LayoutReadResult::InvalidText );
    SW_EXPECT_TRUE( LayoutTextRoundTrip::run( string_view( "nul\0byte", 8 ), 64, 64, read ) == LayoutReadResult::InvalidText );
}

/** @brief [LayoutFieldCodecTest] 상한을 넘으면 OutOfRange, 남은 비트에 담기지 않는 길이는 글자를 읽기 전에 Truncated 다(글자 검사가 먼저 오판하지 않는다) */
SW_TEST_CASE( LayoutFieldCodecTest, BoundsComeBeforeText )
{
    string read;
    SW_EXPECT_TRUE( LayoutTextRoundTrip::run( "toolong", 7, 5, read ) == LayoutReadResult::OutOfRange );

    BitWriter writer;
    SW_REQUIRE_TRUE( LayoutFieldCodec::writeString( writer, "abcdefgh", 64 ) );
    const vector<uint8> bytes = writer.getBytes();
    BitReader           reader( bytes.data(), 2 ); // 글자 중간에서 끊겼다
    read = "kept";
    SW_EXPECT_TRUE( LayoutFieldCodec::readString( reader, 64, read ) == LayoutReadResult::Truncated );
    SW_EXPECT_EQUAL( string( "kept" ), read ); // 길이만큼 자리를 잡기 전에 멈췄다
}

/**
 * @brief [LayoutFieldCodecTest] 상한이 커도 위조된 개수는 남은 비트로 먼저 걸러 자리를 잡지 않는다. 원소가 0 비트일 수 있으면(최소 비트 0) 상한만 본다
 * @details 변이: 남은 비트 검사를 빼면 개수 1000000 이 Ok 로 나와 그만큼 자리를 잡는다.
 */
SW_TEST_CASE( LayoutFieldCodecTest, CraftedCountIsRefusedBeforeAllocation )
{
    constexpr uint32 kMaxCount = 1u << 20;
    BitWriter        writer;
    SW_REQUIRE_TRUE( LayoutFieldCodec::writeCount( writer, 1000000, kMaxCount ) );
    const vector<uint8> bytes = writer.getBytes();
    uint32              count = 0;
    {
        BitReader reader( bytes.data(), static_cast<int32>( bytes.size() ) );
        SW_EXPECT_TRUE( LayoutFieldCodec::readCount( reader, kMaxCount, 1, count ) == LayoutReadResult::Truncated );
        SW_EXPECT_EQUAL( 0u, count );
    }
    {
        BitReader reader( bytes.data(), static_cast<int32>( bytes.size() ) );
        SW_EXPECT_TRUE( LayoutFieldCodec::readCount( reader, kMaxCount, 0, count ) == LayoutReadResult::Ok );
        SW_EXPECT_EQUAL( 1000000u, count );
    }
}

/** @brief [LayoutFieldCodecTest] 한쪽 경계만 적은 실수 칸도 무한대 · NaN 을 거절한다(다른 쪽 경계가 무한대라 범위 비교만으로는 통과한다) */
SW_TEST_CASE( LayoutFieldCodecTest, OneSidedBoundRefusesInfinity )
{
    BitWriter rejected;
    SW_EXPECT_FALSE( LayoutFieldCodec::writeBoundedFloat32( rejected, std::numeric_limits<float32>::infinity(), 0.0, LayoutFieldCodec::kNoUpperFloatBound ) );
    SW_EXPECT_FALSE( LayoutFieldCodec::writeBoundedFloat64( rejected, std::numeric_limits<float64>::infinity(), 0.0, LayoutFieldCodec::kNoUpperFloatBound ) );
    SW_EXPECT_EQUAL( 0, rejected.getBitCount() );

    BitWriter writer;
    writer.writeFloat( std::numeric_limits<float32>::infinity() );
    const vector<uint8> bytes = writer.getBytes();
    BitReader           reader( bytes.data(), static_cast<int32>( bytes.size() ) );
    float32             value = 1.0f;
    SW_EXPECT_TRUE( LayoutFieldCodec::readBoundedFloat32( reader, 0.0, LayoutFieldCodec::kNoUpperFloatBound, value ) == LayoutReadResult::OutOfRange );
    SW_EXPECT_EQUAL( 1.0f, value );
}

/**
 * @brief [LayoutFieldCodecTest] 범위를 단 실수 칸은 NaN · 무한 · 범위 밖 비트를 OutOfRange 로 거절하고 값을 바꾸지 않는다
 * @details 캐릭터 · 탈것 복제는 방향을 사원수가 아니라 요 하나(±3.2)로 싣는다. 양자화하지 않는 탈것 요(`MountMoveState::_facingYaw`)는 이 칸을 지나고,
 *          간격을 단 캐릭터 요(`ShooterPawnNetState::_yaw`)는 칸 번호로 읽어 늘 범위 안이다.
 */
SW_TEST_CASE( LayoutFieldCodecTest, BoundedFloatRefusesNonFiniteAndOutOfRange )
{
    const float32 badArray[] = { std::numeric_limits<float32>::quiet_NaN(), std::numeric_limits<float32>::infinity(), 4.0f, -4.0f };
    for ( const float32 bad : badArray )
    {
        BitWriter writer;
        writer.writeFloat( bad );
        const vector<uint8> bytes = writer.getBytes();
        BitReader           reader( bytes.data(), static_cast<int32>( bytes.size() ) );
        float32             yaw = 1.0f;
        SW_EXPECT_TRUE( LayoutFieldCodec::readBoundedFloat32( reader, -3.2, 3.2, yaw ) == LayoutReadResult::OutOfRange );
        SW_EXPECT_EQUAL( 1.0f, yaw );
    }
    BitWriter writer;
    SW_REQUIRE_TRUE( LayoutFieldCodec::writeBoundedFloat32( writer, 3.0f, -3.2, 3.2 ) );
    const vector<uint8> bytes = writer.getBytes();
    BitReader           reader( bytes.data(), static_cast<int32>( bytes.size() ) );
    float32             yaw = 0.0f;
    SW_EXPECT_TRUE( LayoutFieldCodec::readBoundedFloat32( reader, -3.2, 3.2, yaw ) == LayoutReadResult::Ok );
    SW_EXPECT_EQUAL( 3.0f, yaw );
}

SW_TEST_FILE_END()
