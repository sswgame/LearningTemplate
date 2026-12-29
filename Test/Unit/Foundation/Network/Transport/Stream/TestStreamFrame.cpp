#include "pch.h"

#include "Core/Container/vector.h"

#include "Foundation/Network/Transport/Stream/StreamFrameDecoder.h"
#include "Foundation/Network/Transport/Stream/StreamParseResult.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

#include <initializer_list>

SW_TEST_FILE_BEGIN( TestStreamFrame )

// 길이 접두 프레임: 한 바이트씩 들어와도 같은 프레임, 상한을 넘는 길이는 몸이 오기 전에 거절, 모르는 종류 · 깃발 거절

using namespace sw;

namespace
{
    /** @brief 해독기의 개발 구성 칸(`PROPERTY( NoSave )`)을 읽는 테스트 창구입니다. */
    struct StreamFrameDecoderTestAccess
    {
        static constexpr const utf8* kBytesField = "_bytes";

        /** @brief 아직 프레임으로 꺼내지 않은 바이트 수입니다. */
        static int32 getBufferedBytes( const StreamFrameDecoder& decoder )
        {
            return static_cast<int32>( test::ReflectedFieldRead::readReference<SecretReceiveBuffer>( decoder, kBytesField ).getUnreadSize() );
        }
    };
} // namespace

SW_TEST_CASE( StreamFrameTest, FramesSurviveByteByByteDelivery )
{
    vector<uint8> wire;
    const uint8   arrBody[3] = { 7, 8, 9 };
    SW_REQUIRE_TRUE( StreamFrameView::appendFrame( wire, StreamFrameType::Message, 0, arrBody, 3 ) );
    SW_REQUIRE_TRUE( StreamFrameView::appendFrame( wire, StreamFrameType::Request, 0, nullptr, 0 ) );
    StreamFrameDecoder decoder( 1024 );
    StreamFrameView    frame;
    int32              frameCount = 0;
    for ( const uint8 byte : wire )
    {
        decoder.append( &byte, 1 );
        while ( decoder.next( frame ) == StreamParseResult::Complete )
        {
            if ( frameCount == 0 )
                SW_EXPECT_TRUE( frame._type == StreamFrameType::Message && frame._bodySize == 3 && frame._pBody[2] == 9 );
            else
                SW_EXPECT_TRUE( frame._type == StreamFrameType::Request && frame._bodySize == 0 );
            ++frameCount;
        }
    }
    SW_EXPECT_EQUAL( 2, frameCount );
    SW_EXPECT_EQUAL( 0, StreamFrameDecoderTestAccess::getBufferedBytes( decoder ) );
}

/**
 * @brief [StreamFrameTest] 큰 프레임을 다 꺼낸 뒤 잘려 온 프레임(머리만 · 몸의 앞부분만)은 나머지가 올 때까지 기다리고, 다 오면 몸이 그대로다
 * @details 해독기 버퍼는 큰 프레임을 꺼낸 다음 받기에서 큰 블록을 놓는다(`SecretReceiveBuffer`). 블록을 놓은 뒤 이어 받은 조각이 섞이거나 사라지지 않는지 본다.
 */
SW_TEST_CASE( StreamFrameTest, TruncatedFrameAfterALargeFrameWaitsThenDecodes )
{
    constexpr int32     kLargeBodySize = 200 * 1024;
    const vector<uint8> largeBody( static_cast<size_t>( kLargeBodySize ), uint8{ 0x33 } );
    const uint8         arrBody[5] = { 10, 20, 30, 40, 50 };
    vector<uint8>       large;
    vector<uint8>       small;
    SW_REQUIRE_TRUE( StreamFrameView::appendFrame( large, StreamFrameType::Message, 0, largeBody.data(), kLargeBodySize ) );
    SW_REQUIRE_TRUE( StreamFrameView::appendFrame( small, StreamFrameType::Request, 0, arrBody, 5 ) );

    StreamFrameDecoder decoder;
    StreamFrameView    frame;
    decoder.append( large.data(), static_cast<int32>( large.size() ) );
    SW_REQUIRE_TRUE( decoder.next( frame ) == StreamParseResult::Complete );
    SW_EXPECT_TRUE( frame._bodySize == kLargeBodySize && frame._pBody[kLargeBodySize - 1] == 0x33 );
    SW_EXPECT_TRUE( decoder.next( frame ) == StreamParseResult::NeedMore );

    // 작은 프레임을 모든 자리에서 잘라 본다 — 앞 조각만 온 동안은 프레임이 아니고, 나머지가 오면 같은 프레임이다.
    for ( size_t cut = 1; cut < small.size(); ++cut )
    {
        decoder.append( small.data(), static_cast<int32>( cut ) );
        SW_EXPECT_TRUE( decoder.next( frame ) == StreamParseResult::NeedMore );
        decoder.append( small.data() + cut, static_cast<int32>( small.size() - cut ) );
        SW_REQUIRE_TRUE( decoder.next( frame ) == StreamParseResult::Complete );
        SW_EXPECT_TRUE( frame._type == StreamFrameType::Request && frame._bodySize == 5 );
        SW_EXPECT_TRUE( Memory::compare( frame._pBody, arrBody, 5 ) == 0 );
        SW_EXPECT_TRUE( decoder.next( frame ) == StreamParseResult::NeedMore );
    }
    SW_EXPECT_EQUAL( 0, StreamFrameDecoderTestAccess::getBufferedBytes( decoder ) );
}

SW_TEST_CASE( StreamFrameTest, OversizeLengthIsRejectedBeforeTheBodyArrives )
{
    StreamFrameDecoder decoder( 1024 );
    const uint8        arrHeader[4] = { 0x03, 0x04, 0x00, 0x00 }; // 길이 1027 = 몸 1025 > 1024 — 몸은 한 바이트도 오지 않았다
    decoder.append( arrHeader, 4 );
    StreamFrameView frame;
    SW_EXPECT_TRUE( decoder.next( frame ) == StreamParseResult::Failed );

    StreamFrameDecoder exact( 1024 );
    const uint8        arrExact[4] = { 0x02, 0x04, 0x00, 0x00 }; // 몸 1024 — 상한과 같으면 기다린다
    exact.append( arrExact, 4 );
    SW_EXPECT_TRUE( exact.next( frame ) == StreamParseResult::NeedMore );

    vector<uint8> wire;
    SW_EXPECT_FALSE( StreamFrameView::appendFrame( wire, StreamFrameType::Message, 0, wire.data(), 1025, 1024 ) ); // 쓰는 쪽도 같은 상한
    SW_EXPECT_TRUE( wire.empty() );
}

SW_TEST_CASE( StreamFrameTest, UnknownTypeFlagOrShortLengthIsMalformed )
{
    const uint8 arrUnknownType[6] = { 0x02, 0x00, 0x00, 0x00, 0x7F, 0x00 };
    const uint8 arrUnknownFlag[6] = { 0x02, 0x00, 0x00, 0x00, 0x00, 0x80 };
    const uint8 arrShort[6]   = { 0x01, 0x00, 0x00, 0x00, 0x00, 0x00 }; // 종류 · 깃발도 못 담는 길이
    for ( const uint8* pWire : { arrUnknownType, arrUnknownFlag, arrShort } )
    {
        StreamFrameDecoder decoder( 1024 );
        decoder.append( pWire, 6 );
        StreamFrameView frame;
        SW_EXPECT_TRUE( decoder.next( frame ) == StreamParseResult::Failed );
    }
}

SW_TEST_FILE_END()
