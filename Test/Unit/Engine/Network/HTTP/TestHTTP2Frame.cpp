#include "pch.h"

#include "Core/Container/SecretBuffer.h"

#include "Engine/Network/HTTP/HTTP2FrameHeader.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestHTTP2Frame )

// HTTP2FrameTest — HTTP/2 프레임 머리 · SETTINGS · WINDOW_UPDATE · GOAWAY 의 쓰기와 읽기, 범위 밖 값 거절(RFC 9113 4.1 · 6)(nogpu).

/**
 * @brief [HTTP2FrameTest] 머리는 9 바이트로 왕복하고, 읽을 때 스트림 id 의 예약 비트를 버리며, 24 · 31 비트를 넘으면 쓰지 않는다
 */
SW_TEST_CASE( HTTP2FrameTest, HeaderRoundTripsAndKeepsBitLimits )
{
    const sw::HTTP2FrameHeader header{ 0x123456u, 0x7FFFFFFFu, 0x1, sw::HTTP2FrameHeader::kFlagEndStream };
    sw::SecretBuffer           written;
    SW_REQUIRE_TRUE( sw::HTTP2FrameHeader::writeHeader( header, written ) );
    SW_REQUIRE_EQUAL( sw::HTTP2FrameHeader::kHeaderSize, written.size() );

    sw::vector<uint8> bytes( written.data(), written.data() + written.size() );
    bytes[5] |= 0x80; // 예약 비트를 켠다 — 받는 쪽은 버린다
    sw::HTTP2FrameHeader read;
    SW_REQUIRE_TRUE( sw::HTTP2FrameHeader::readHeader( bytes.data(), bytes.size(), read ) );
    SW_EXPECT_EQUAL( header._length, read._length );
    SW_EXPECT_EQUAL( header._streamID, read._streamID );
    SW_EXPECT_EQUAL( header._type, read._type );
    SW_EXPECT_EQUAL( header._flags, read._flags );
    SW_EXPECT_FALSE( sw::HTTP2FrameHeader::readHeader( bytes.data(), 8, read ) ); // 아직 다 오지 않았다

    sw::SecretBuffer refused;
    SW_EXPECT_FALSE( sw::HTTP2FrameHeader::writeHeader( sw::HTTP2FrameHeader{ 0x1000000u, 1, 0, 0 }, refused ) );
    SW_EXPECT_FALSE( sw::HTTP2FrameHeader::writeHeader( sw::HTTP2FrameHeader{ 1, 0x80000000u, 0, 0 }, refused ) );
    SW_EXPECT_TRUE( refused.empty() );
}

/**
 * @brief [HTTP2FrameTest] SETTINGS 는 6 바이트 항목으로 왕복하고, 6 의 배수가 아닌 본문은 거절한다. WINDOW_UPDATE 0 · GOAWAY 짧은 본문 · 상한 넘는 DATA 도 거절한다
 */
SW_TEST_CASE( HTTP2FrameTest, BodiesRoundTripAndRefuseBadSizes )
{
    const sw::vector<sw::HTTP2FrameHeader::Setting> listSetting{
        {sw::HTTP2FrameHeader::kSettingsMaxFrameSize, 32768u},
        {  sw::HTTP2FrameHeader::kSettingsEnablePush,     0u}
    };
    sw::SecretBuffer bytes;
    SW_REQUIRE_TRUE( sw::HTTP2FrameHeader::writeSettings( listSetting, false, bytes ) );
    sw::vector<sw::HTTP2FrameHeader::Setting> listRead;
    SW_REQUIRE_TRUE( sw::HTTP2FrameHeader::readSettings( bytes.data() + sw::HTTP2FrameHeader::kHeaderSize, bytes.size() - sw::HTTP2FrameHeader::kHeaderSize, listRead ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), listRead.size() );
    SW_EXPECT_EQUAL( uint32( 32768 ), listRead[0]._value );
    SW_EXPECT_FALSE( sw::HTTP2FrameHeader::readSettings( bytes.data() + sw::HTTP2FrameHeader::kHeaderSize, 7, listRead ) );

    sw::SecretBuffer window;
    SW_EXPECT_FALSE( sw::HTTP2FrameHeader::writeWindowUpdate( 1, 0, window ) );
    SW_EXPECT_FALSE( sw::HTTP2FrameHeader::writeWindowUpdate( 1, 0x80000000u, window ) );
    SW_EXPECT_TRUE( sw::HTTP2FrameHeader::writeWindowUpdate( 0, 65535, window ) );

    const uint8     arrGoAway[8] = { 0, 0, 0, 7, 0, 0, 0, 2 };
    sw::HTTP2GoAway goAway;
    SW_REQUIRE_TRUE( sw::HTTP2FrameHeader::readGoAway( arrGoAway, 8, goAway ) );
    SW_EXPECT_EQUAL( uint32( 7 ), goAway._lastStreamID );
    SW_EXPECT_EQUAL( uint32( 2 ), goAway._errorCode );
    SW_EXPECT_FALSE( sw::HTTP2FrameHeader::readGoAway( arrGoAway, 7, goAway ) );

    const uint8      arrData[4] = { 1, 2, 3, 4 };
    sw::SecretBuffer data;
    SW_EXPECT_FALSE( sw::HTTP2FrameHeader::writeData( 1, arrData, 4, true, 3, data ) );
    SW_EXPECT_TRUE( sw::HTTP2FrameHeader::writeData( 1, arrData, 4, true, 4, data ) );
}

SW_TEST_FILE_END()
