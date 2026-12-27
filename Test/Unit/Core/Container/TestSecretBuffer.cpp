// SecretBufferTest — 비밀이 지나가는 바이트 버퍼: 늘리기 · 앞 덜기 · 옮기기 · 비우기가 담긴 바이트를 잃거나 사본을 남기지 않는다(nogpu).
// 놓은 블록 · 크기 밖 용량을 읽는 것은 정의되지 않은 동작이고 ASan 의 컨테이너 넘침 검사가 막으므로, 지우기는 형식의 길(모든 변경이 이 형식을 지난다)로 보장하고 여기서는 값을 본다.
#include "pch.h"

#include "Core/Container/SecretBuffer.h"

#include "Framework/TestCaseRegistration.h"

namespace sw
{
    /** @struct SecretReceiveBufferTestAccess @brief 받기 버퍼가 쥔 블록의 용량을 테스트에 엽니다. */
    struct SecretReceiveBufferTestAccess
    {
        static size_t getCapacity( const SecretReceiveBuffer& buffer ) { return buffer._bytes.capacity(); }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestSecretBuffer )

using namespace sw;

/** @brief [SecretBufferTest] 여러 번 늘려도 앞에 쓴 바이트가 그대로이고, 앞을 덜면 남은 줄이 앞으로 온다(디버그 채널이 줄마다 덜어 낸다) */
SW_TEST_CASE( SecretBufferTest, GrowsAndConsumesLines )
{
    SecretBuffer buffer;
    string       expected;
    for ( int32 index = 0; index < 64; ++index )
    {
        buffer.append( "token-line\n" );
        expected += "token-line\n";
    }
    SW_EXPECT_EQUAL( expected, string( buffer.view() ) );

    buffer.secureZero();
    buffer.append( "first line\nsecond" );
    const size_t lineEnd = buffer.view().find( '\n' );
    buffer.consumeFront( lineEnd + 1 );
    SW_EXPECT_EQUAL( string( "second" ), string( buffer.view() ) );
    buffer.append( " line\n" );
    SW_EXPECT_EQUAL( string( "second line\n" ), string( buffer.view() ) );
    buffer.consumeFront( 1000 ); // 크기보다 크면 전부 덜어 낸다
    SW_EXPECT_TRUE( buffer.empty() );
}

/** @brief [SecretBufferTest] 옮기면 원본은 비고(같은 블록을 두 곳이 들지 않는다), 옮겨 받는 쪽의 앞 값은 지워진 뒤 바뀐다 */
SW_TEST_CASE( SecretBufferTest, MoveLeavesTheSourceEmpty )
{
    SecretBuffer source;
    source.append( "abc" );
    SecretBuffer target{ std::move( source ) };
    SW_EXPECT_TRUE( source.empty() );
    SW_EXPECT_EQUAL( string( "abc" ), string( target.view() ) );

    SecretBuffer other;
    other.append( "xyz" );
    target = std::move( other );
    SW_EXPECT_TRUE( other.empty() );
    SW_EXPECT_EQUAL( string( "xyz" ), string( target.view() ) );
    static_assert( std::is_copy_constructible_v<SecretBuffer> == false, "a copy would hold the secret without the duty to wipe it" );
}

/** @brief [SecretBufferTest] 바꿔 담기는 앞 값을 남기지 않고, 한 바이트 덧붙이기는 프레임 머리처럼 이어 쓴다(HTTP/2 프레임 · HPACK 이 쓴다) */
SW_TEST_CASE( SecretBufferTest, AssignReplacesAndBytesAppend )
{
    SecretBuffer buffer;
    buffer.append( "a longer secret" );
    buffer.assign( "short", 5 );
    SW_EXPECT_EQUAL( string( "short" ), string( buffer.view() ) );
    buffer.appendByte( '!' );
    SW_EXPECT_EQUAL( string( "short!" ), string( buffer.view() ) );
    buffer.consumeFront( 0 ); // 프레임이 덜 왔을 때 — 그대로 둔다
    SW_EXPECT_EQUAL( string( "short!" ), string( buffer.view() ) );
    buffer.assign( nullptr, 0 );
    SW_EXPECT_TRUE( buffer.empty() );
}

/** @brief [SecretBufferTest] 바깥 코덱이 쓸 자리는 앞 값 없이 0 으로 채워져 나오고, 다 쓴 뒤 남는 꼬리를 잘라 낸다(압축 봉투가 쓴다) */
SW_TEST_CASE( SecretBufferTest, WriteInPlaceThenTruncate )
{
    SecretBuffer buffer;
    buffer.append( "previous" );
    uint8* const pOut = buffer.resetForWrite( 16 );
    SW_REQUIRE_EQUAL( size_t( 16 ), buffer.size() );
    SW_EXPECT_EQUAL( uint8( 0 ), pOut[0] );
    pOut[0] = 'o';
    pOut[1] = 'k';
    buffer.truncate( 2 );
    SW_EXPECT_EQUAL( string( "ok" ), string( buffer.view() ) );
    buffer.truncate( 10 ); // 크기보다 크면 그대로
    SW_EXPECT_EQUAL( size_t( 2 ), buffer.size() );
}

/**
 * @brief [SecretBufferTest] 쓰기용 `data` 로 크기 안을 제자리에서 고친 바이트가 앞 덜기 · 잘라 내기를 지나도 그대로이고, 비우기는 용량을 두며 빈 버퍼를 옮겨 담으면 블록을 놓는다
 *        (WebSocket 해독기가 가리개를 벗기고, 연결의 보내기 버퍼가 64 KiB 를 넘으면 놓는다)
 */
SW_TEST_CASE( SecretBufferTest, WritableDataSurvivesConsumeAndTruncate )
{
    SecretBuffer buffer;
    buffer.append( "HEADxyz!tail" );
    uint8* const pBytes = buffer.data();
    for ( size_t index = 4; index < 7; ++index )
    {
        pBytes[index] = static_cast<uint8>( pBytes[index] - 'a' + 'A' );
    }
    buffer.consumeFront( 4 );
    SW_EXPECT_EQUAL( string( "XYZ!tail" ), string( buffer.view() ) );
    buffer.truncate( 3 );
    SW_EXPECT_EQUAL( string( "XYZ" ), string( buffer.view() ) );

    const size_t capacity = buffer.capacity();
    SW_EXPECT_TRUE( capacity >= 12 );
    buffer.secureZero();
    SW_EXPECT_EQUAL( capacity, buffer.capacity() );
    buffer = SecretBuffer{};
    SW_EXPECT_EQUAL( size_t( 0 ), buffer.capacity() );
}

/**
 * @brief [SecretBufferTest] 받기 버퍼는 읽은 앞부분이 절반 이상일 때만 덜어 내고, 덜어 낸 뒤에도 안 읽은 바이트 · 제자리에서 고친 바이트가 그대로다
 *        (`StreamFrameDecoder` · `WebSocketFrameDecoder` 가 함께 쓴다)
 */
SW_TEST_CASE( SecretBufferTest, ReceiveBufferCompactsAfterHalfIsRead )
{
    SecretReceiveBuffer buffer;
    const uint8         firstArray[] = { 'a', 'b', 'c', 'd', 'e', 'f' };
    buffer.append( firstArray, sizeof( firstArray ) );
    buffer.consume( 2 );
    buffer.getUnreadData()[0] = 'C'; // 제자리 쓰기(가리개 벗기기)
    const uint8 seconds[]   = { 'g' };
    buffer.append( seconds, 1 ); // 읽은 2 < 6 의 절반 — 덜지 않는다
    SW_REQUIRE_EQUAL( size_t( 5 ), buffer.getUnreadSize() );
    SW_EXPECT_TRUE( Memory::compare( buffer.getUnreadData(), "Cdefg", 5 ) == 0 );

    buffer.consume( 3 );
    buffer.append( seconds, 1 ); // 읽은 5 ≥ 7 의 절반 — 덜고 남은 "fg" 를 앞으로 민다
    SW_REQUIRE_EQUAL( size_t( 3 ), buffer.getUnreadSize() );
    SW_EXPECT_TRUE( Memory::compare( buffer.getUnreadData(), "fgg", 3 ) == 0 );

    buffer.consume( 100 ); // 남은 것보다 크면 남은 것 전부
    SW_EXPECT_EQUAL( size_t( 0 ), buffer.getUnreadSize() );
}

/**
 * @brief [SecretBufferTest] 받기 버퍼는 다 읽은 큰 블록을 다음 받기에서 놓는다 — 한 바이트라도 남아 있으면 놓지 않고, 놓은 뒤에도 새로 받은 바이트는 그대로다
 * @details 고치기 전에는 큰 프레임 한 번을 받은 연결이 그 용량을 닫힐 때까지 쥐었다(연결 수 × 가장 큰 프레임). 마지막 단언의 용량이 200 KiB 그대로였다.
 */
SW_TEST_CASE( SecretBufferTest, ReceiveBufferReleasesAnOversizedBlockOnceDrained )
{
    constexpr size_t    kLargeSize = size_t{ 200 } * 1024;
    constexpr size_t    kIdleLimit = size_t{ 64 } * 1024;
    const vector<uint8> large( kLargeSize, uint8{ 0x5A } );
    const uint8         smallArray[] = { 1, 2, 3 };
    SecretReceiveBuffer buffer;
    buffer.append( large.data(), large.size() );
    SW_EXPECT_TRUE( SecretReceiveBufferTestAccess::getCapacity( buffer ) >= kLargeSize );

    buffer.consume( kLargeSize - 1 ); // 잘린 프레임의 앞 한 바이트가 남았다 — 덜어 내기만 하고 블록은 든다
    buffer.append( smallArray, sizeof( smallArray ) );
    SW_REQUIRE_EQUAL( size_t( 4 ), buffer.getUnreadSize() );
    SW_EXPECT_TRUE( buffer.getUnreadData()[0] == 0x5A && buffer.getUnreadData()[3] == 3 );
    SW_EXPECT_TRUE( SecretReceiveBufferTestAccess::getCapacity( buffer ) >= kLargeSize );

    buffer.consume( 4 ); // 다 읽었다 — 다음 받기가 블록을 놓고 작은 블록에 받는다
    buffer.append( smallArray, sizeof( smallArray ) );
    SW_REQUIRE_EQUAL( size_t( 3 ), buffer.getUnreadSize() );
    SW_EXPECT_TRUE( Memory::compare( buffer.getUnreadData(), smallArray, sizeof( smallArray ) ) == 0 );
    SW_EXPECT_TRUE( SecretReceiveBufferTestAccess::getCapacity( buffer ) <= kIdleLimit );
}

/** @brief [SecretBufferTest] 맞바꾸기는 블록만 바꿔 든다. 받는 아레나와 꺼내는 아레나가 번갈아 용량을 다시 쓴다(게임 서비스 엔드포인트의 받은 프레임) */
SW_TEST_CASE( SecretBufferTest, SwapExchangesBlocksWithoutCopies )
{
    SecretBuffer inbox;
    inbox.append( "frame-a" );
    const uint8* const pInboxBlock = inbox.data();
    SecretBuffer       polling;
    polling.append( "old" );
    polling.secureZero();
    polling.swap( inbox );
    SW_EXPECT_EQUAL( string( "frame-a" ), string( polling.view() ) );
    SW_EXPECT_TRUE( polling.data() == pInboxBlock ); // 사본이 아니라 같은 블록이다
    SW_EXPECT_TRUE( inbox.empty() );
    inbox.append( "frame-b" );
    SW_EXPECT_EQUAL( string( "frame-b" ), string( inbox.view() ) );
}

/**
 * @brief [SecretBufferTest] 자기 바이트를 원본으로 준 덧붙이기 · 바꾸기도 값이 맞다. 늘리기 · 지우기가 원본을 먼저 지우기 전에 자리를 다시 잡는다
 * @details 늘리기는 옛 블록을 지우고 놓으므로 옛 주소를 그대로 읽으면 해제된 메모리다(ASan 이 멈춘다). 바꾸기는 먼저 지우면 지운 바이트를 읽는다.
 */
SW_TEST_CASE( SecretBufferTest, SelfSourceAppendAndAssignKeepValues )
{
    SecretBuffer buffer;
    buffer.append( "abcd" );
    const size_t capacityBefore = buffer.capacity();
    while ( buffer.size() <= capacityBefore ) // 늘리기를 반드시 지나게 한다
    {
        buffer.append( buffer.data(), 4 );
    }
    SW_REQUIRE_TRUE( buffer.capacity() > capacityBefore );
    for ( size_t offset = 0; offset < buffer.size(); offset += 4 )
    {
        SW_EXPECT_EQUAL( string( "abcd" ), string( buffer.view().substr( offset, 4 ) ) );
    }

    buffer.assign( buffer.data() + 1, 2 );
    SW_EXPECT_EQUAL( string( "bc" ), string( buffer.view() ) );
    buffer.assign( "xyz", 3 );
    SW_EXPECT_EQUAL( string( "xyz" ), string( buffer.view() ) );
}

SW_TEST_FILE_END()
