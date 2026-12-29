#include "pch.h"

#include "Core/Serialization/BitWriter.h"

#include "Foundation/Network/Connection/NetConnection.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/NetTestUtil.h"

namespace sw
{
    /** @struct NetSequenceTestAccess @brief `NetSequence` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct NetSequenceTestAccess
    {
        static constexpr bool isLess( uint16 lhs, uint16 rhs ) { return NetSequence::isGreater( rhs, lhs ); }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestNetConnection )

// 연결 하나의 신뢰성 계층 — 시퀀스 감김, 재전송 · 순서 · 중복 · 옛것 버리기 · RTT, 전달 통지, 순서만 채널의 종류별 흐름, 받은 버퍼 다시 쓰기,
// 받은 큐 넘침, 깨진 몸은 확인하지 않음, 대역폭 통계, 빠른 재전송, 크기 상한과 신뢰 창, 큰 신뢰 메시지와 순서만 메시지 번갈아 싣기, 신뢰 순서 없음, 비신뢰 나이 상한.

using namespace sw;
using test::NetTestUtil;

namespace
{
    constexpr MonotonicNanoseconds kStart{}; ///< 테스트 시계의 기준점
} // namespace

/** @brief [NetConnectionTest] 시퀀스 비교는 65535 → 0 으로 감겨도 반 바퀴 안의 차이를 앞으로 본다(시퀀스 링은 TestSequenceRing.cpp) */
SW_TEST_CASE( NetConnectionTest, SequencesWrap )
{
    SW_EXPECT_TRUE( NetSequence::isGreater( 1, 65535 ) );
    SW_EXPECT_TRUE( NetSequenceTestAccess::isLess( 65530, 3 ) );
    SW_EXPECT_FALSE( NetSequence::isGreater( 100, 200 ) );
    SW_EXPECT_EQUAL( 4, NetSequence::computeDifference( 2, 65534 ) );
    SW_EXPECT_EQUAL( -4, NetSequence::computeDifference( 65534, 2 ) );
}

SW_TEST_CASE( NetConnectionTest, ConnectionsResendReliableMessagesInOrderAndDropStaleSequenced )
{
    NetConnection sender;
    NetConnection receiver;
    for ( int32 index = 0; index < 40; ++index )
    {
        const vector<uint8> buffer = NetTestUtil::makeMessage( index, 40 );
        SW_REQUIRE_TRUE( sender.sendMessage( NetChannelType::ReliableOrdered, buffer.data(), static_cast<int32>( buffer.size() ) ) );
    }
    {
        SW_EXPECT_LOG( "Net.MessageTooLarge" ); // 신뢰 상한을 넘는 메시지는 오류와 함께 거절한다
        const vector<uint8> tooBig( static_cast<size_t>( NetConnection::kMaxReliableMessageSize + 1 ), 0 );
        SW_EXPECT_FALSE( sender.sendMessage( NetChannelType::ReliableOrdered, tooBig.data(), static_cast<int32>( tooBig.size() ) ) );
    }

    // 세 패킷 중 하나를 잃고, 받는 쪽은 매번 확인을 돌려준다.
    vector<int32>        listReceived;
    MonotonicNanoseconds time = kStart;
    for ( int32 round = 0; round < 200 && static_cast<int32>( listReceived.size() ) < 40; ++round )
    {
        time += Duration::fromMilliseconds( 50 );
        BitWriter writer;
        sender.writePacket( time, writer, 300 );
        if ( round % 3 != 1 )
        {
            BitReader reader( writer.getBytes().data(), writer.getByteCount() );
            SW_EXPECT_TRUE( receiver.readPacket( time + Duration::fromMilliseconds( 20 ), reader ) );
            // 같은 패킷이 두 번 오면 두 번째는 버린다.
            BitReader duplicate( writer.getBytes().data(), writer.getByteCount() );
            SW_EXPECT_FALSE( receiver.readPacket( time + Duration::fromMilliseconds( 30 ), duplicate ) );
        }
        BitWriter ackWriter;
        receiver.writePacket( time + Duration::fromMilliseconds( 20 ), ackWriter, 300 );
        BitReader ackReader( ackWriter.getBytes().data(), ackWriter.getByteCount() );
        (void)sender.readPacket( time + Duration::fromMilliseconds( 40 ), ackReader ); // ack 만 받으면 된다 — 결과는 아래 수신 메시지로 확인한다
        SecretBuffer buffer;
        while ( NetTestUtil::tryReadMessage( receiver, NetChannelType::ReliableOrdered, buffer ) )
        {
            listReceived.push_back( NetTestUtil::readMessageValue( buffer ) );
        }
    }
    SW_REQUIRE_TRUE( listReceived.size() == 40 );
    for ( int32 index = 0; index < 40; ++index )
    {
        SW_EXPECT_EQUAL( index, listReceived[static_cast<size_t>( index )] );
    }
    SW_EXPECT_TRUE( sender.getStats()._resentMessageCount > 0 );
    SW_EXPECT_EQUAL( 0, sender.getPendingReliableCount() );
    SW_EXPECT_NEAR( 0.04f, sender.getStats()._rtt, 0.01f );

    // 순서만 — 같은 종류(첫 바이트 0)는 한 패킷에 가장 새 것 하나, 늦게 온 옛 패킷은 버린다.
    NetConnection fresh;
    NetConnection late;
    for ( int32 index = 0; index < 3; ++index )
    {
        const vector<uint8> buffer = NetTestUtil::makeMessage( index << 8 );
        SW_REQUIRE_TRUE( fresh.sendMessage( NetChannelType::UnreliableSequenced, buffer.data(), 4 ) );
    }
    BitWriter firstPacket;
    fresh.writePacket( kStart, firstPacket, 300 );
    const vector<uint8> newer = NetTestUtil::makeMessage( 9 << 8 );
    SW_REQUIRE_TRUE( fresh.sendMessage( NetChannelType::UnreliableSequenced, newer.data(), 4 ) );
    BitWriter secondPacket;
    fresh.writePacket( kStart + Duration::fromMilliseconds( 100 ), secondPacket, 300 );
    BitReader secondReader( secondPacket.getBytes().data(), secondPacket.getByteCount() );
    BitReader firstReader( firstPacket.getBytes().data(), firstPacket.getByteCount() );
    SW_EXPECT_TRUE( late.readPacket( kStart + Duration::fromMilliseconds( 200 ), secondReader ) );
    SW_EXPECT_TRUE( late.readPacket( kStart + Duration::fromMilliseconds( 300 ), firstReader ) ); // 패킷은 받지만 그 안의 옛 순서 메시지는 버린다
    SecretBuffer buffer;
    SW_REQUIRE_TRUE( NetTestUtil::tryReadMessage( late, NetChannelType::UnreliableSequenced, buffer ) );
    SW_EXPECT_EQUAL( 9 << 8, NetTestUtil::readMessageValue( buffer ) );
    SW_EXPECT_FALSE( NetTestUtil::tryReadMessage( late, NetChannelType::UnreliableSequenced, buffer ) );
}

/**
 * @brief [NetConnectionTest] 전달 통지를 단 비신뢰 메시지는 실린 패킷의 판정을 메시지마다 한 번 돌려준다 — 확인되면 Delivered, 빠른 재전송 간격으로 잃으면 Lost,
 *        싣지 못하고 줄에서 나이 상한을 넘기면 Lost 다
 * @details 키트가 "받았다" 확인 메시지를 따로 주고받지 않게 하는 창구다(MMO 갱신 확인을 이것으로 바꿨다). 판정이 없는 메시지가 남으면 기다리는 쪽이 영영 모른다.
 */
SW_TEST_CASE( NetConnectionTest, NotifiedMessagesReportDeliveredOrLostExactlyOnce )
{
    NetConnection        sender;
    NetConnection        receiver;
    constexpr uint8      kType = 0x42;
    MonotonicNanoseconds time  = kStart;
    for ( uint32 round = 0; round < 8; ++round )
    {
        time += Duration::fromMilliseconds( 50 );
        const uint8 arrMessage[3] = { kType, static_cast<uint8>( round ), 7 };
        SW_REQUIRE_TRUE( sender.sendNotifiedMessage( arrMessage, 3, 100 + round ) );
        BitWriter writer;
        sender.writePacket( time, writer, 300 );
        if ( round != 1 ) // 둘째 패킷(값 101)만 잃는다
        {
            BitReader reader( writer.getBytes().data(), writer.getByteCount() );
            SW_EXPECT_TRUE( receiver.readPacket( time + Duration::fromMilliseconds( 10 ), reader ) );
        }
        BitWriter ackWriter;
        receiver.writePacket( time + Duration::fromMilliseconds( 10 ), ackWriter, 300 );
        BitReader ackReader( ackWriter.getBytes().data(), ackWriter.getByteCount() );
        (void)sender.readPacket( time + Duration::fromMilliseconds( 20 ), ackReader ); // 확인만 받으면 된다 — 결과는 아래 통지로 본다
    }
    vector<NetDeliveryNotification> listNotification;
    sender.pollDeliveryNotifications( listNotification );
    int32 lostCount      = 0;
    int32 deliveredCount = 0;
    for ( const NetDeliveryNotification& notification : listNotification )
    {
        SW_EXPECT_EQUAL( int32( kType ), int32( notification._type ) );
        SW_EXPECT_EQUAL( -1, notification._connectionID ); // 연결 하나는 자기 ID 를 모른다 — 호스트가 채운다
        if ( notification._result == NetDeliveryResult::Lost )
        {
            SW_EXPECT_EQUAL( uint32( 101 ), notification._tag );
            ++lostCount;
        }
        else
        {
            SW_EXPECT_TRUE( notification._tag != 101 );
            ++deliveredCount;
        }
    }
    SW_EXPECT_EQUAL( 1, lostCount );
    SW_EXPECT_EQUAL( 7, deliveredCount );
    listNotification.clear();
    sender.pollDeliveryNotifications( listNotification );
    SW_EXPECT_TRUE( listNotification.empty() ); // 한 번만 낸다

    // 싣지 못한 채 나이 상한을 넘기면 잃은 것이다.
    NetConnection saturated;
    const uint8   arrBig[40] = { kType };
    SW_REQUIRE_TRUE( saturated.sendNotifiedMessage( arrBig, 40, 9 ) );
    BitWriter tinyPacket;
    saturated.writePacket( kStart, tinyPacket, 12 ); // 머리만 들어가는 크기라 메시지는 남는다
    BitWriter latePacket;
    saturated.writePacket( kStart + Duration::fromSeconds( 1 ), latePacket, 300 );
    saturated.pollDeliveryNotifications( listNotification );
    SW_REQUIRE_EQUAL( size_t( 1 ), listNotification.size() );
    SW_EXPECT_EQUAL( uint32( 9 ), listNotification[0]._tag );
    SW_EXPECT_TRUE( listNotification[0]._result == NetDeliveryResult::Lost );

    SW_EXPECT_LOG( "Net.NotifiedMessageSize" ); // 빈 통지 메시지는 오류와 함께 거절한다
    SW_EXPECT_FALSE( saturated.sendNotifiedMessage( arrBig, 0, 1 ) );
}

/**
 * @brief [NetConnectionTest] 순서만 채널은 메시지 종류(첫 바이트)마다 흐름이 따로다 — 한 보내기 간격에 두 종류를 보내면 둘 다 가고, 같은 종류는 새 것만 가고,
 *        늦게 온 패킷의 다른 종류 메시지는 버리지 않는다
 * @details 예전에는 채널 전체가 흐름 하나라 마지막 메시지 하나만 실렸다 — 복제 스냅샷과 파괴 덩어리 자세가 같은 간격에 나가면 하나가 조용히 사라졌다.
 */
SW_TEST_CASE( NetConnectionTest, SequencedChannelKeepsOneStreamPerMessageType )
{
    NetConnection       sender;
    NetConnection       receiver;
    const vector<uint8> snapshotOld{ 0x10, 1 };
    const vector<uint8> pose{ 0x15, 2 };
    const vector<uint8> snapshotNew{ 0x10, 3 };
    SW_REQUIRE_TRUE( sender.sendMessage( NetChannelType::UnreliableSequenced, snapshotOld.data(), 2 ) );
    SW_REQUIRE_TRUE( sender.sendMessage( NetChannelType::UnreliableSequenced, pose.data(), 2 ) );
    SW_REQUIRE_TRUE( sender.sendMessage( NetChannelType::UnreliableSequenced, snapshotNew.data(), 2 ) );
    BitWriter firstPacket;
    sender.writePacket( kStart, firstPacket, 300 );
    // 한 패킷에 두 종류가 다 실린다(같은 종류의 옛 스냅샷만 빠졌다).
    {
        NetConnection direct;
        BitReader     directReader( firstPacket.getBytes().data(), firstPacket.getByteCount() );
        SW_REQUIRE_TRUE( direct.readPacket( kStart + Duration::fromMilliseconds( 50 ), directReader ) );
        SecretBuffer directBuffer;
        int32        directCount = 0;
        while ( NetTestUtil::tryReadMessage( direct, NetChannelType::UnreliableSequenced, directBuffer ) )
        {
            ++directCount;
        }
        SW_EXPECT_EQUAL( 2, directCount );
    }
    // 다음 간격 — 자세만 새로. 이 패킷이 먼저 도착해도 앞 패킷의 스냅샷(다른 종류)은 받는다.
    const vector<uint8> poseNew{ 0x15, 4 };
    SW_REQUIRE_TRUE( sender.sendMessage( NetChannelType::UnreliableSequenced, poseNew.data(), 2 ) );
    BitWriter secondPacket;
    sender.writePacket( kStart + Duration::fromMilliseconds( 100 ), secondPacket, 300 );
    BitReader secondReader( secondPacket.getBytes().data(), secondPacket.getByteCount() );
    BitReader firstReader( firstPacket.getBytes().data(), firstPacket.getByteCount() );
    SW_EXPECT_TRUE( receiver.readPacket( kStart + Duration::fromMilliseconds( 200 ), secondReader ) );
    SW_EXPECT_TRUE( receiver.readPacket( kStart + Duration::fromMilliseconds( 300 ), firstReader ) );
    vector<vector<uint8>> listReceived;
    SecretBuffer          buffer;
    while ( NetTestUtil::tryReadMessage( receiver, NetChannelType::UnreliableSequenced, buffer ) )
    {
        listReceived.push_back( NetTestUtil::copyBytes( buffer ) );
    }
    SW_REQUIRE_EQUAL( size_t{ 2 }, listReceived.size() );
    SW_EXPECT_TRUE( listReceived[0] == poseNew );     // 새 자세
    SW_EXPECT_TRUE( listReceived[1] == snapshotNew ); // 옛 패킷이지만 스냅샷 흐름에서는 처음이자 가장 새 것 — 옛 자세(2)는 버렸다
}

SW_TEST_CASE( NetConnectionTest, SequencedReplacementTakesNewSizeAndAppendReceiveConcatenates )
{
    // 같은 종류의 새 메시지는 옛 버퍼에 덮어 쓴다 — 길이가 달라도 새 바이트만 남아야 한다.
    NetConnection       sender;
    NetConnection       receiver;
    const vector<uint8> longOld{ 0x20, 1, 2, 3, 4, 5 };
    const vector<uint8> shortNew{ 0x20, 9 };
    const vector<uint8> other{ 0x21, 7, 7 };
    SW_REQUIRE_TRUE( sender.sendMessage( NetChannelType::UnreliableSequenced, longOld.data(), static_cast<int32>( longOld.size() ) ) );
    SW_REQUIRE_TRUE( sender.sendMessage( NetChannelType::UnreliableSequenced, other.data(), static_cast<int32>( other.size() ) ) );
    SW_REQUIRE_TRUE( sender.sendMessage( NetChannelType::UnreliableSequenced, shortNew.data(), static_cast<int32>( shortNew.size() ) ) );
    BitWriter packet;
    sender.writePacket( kStart, packet, 300 );
    BitReader reader( packet.getBytes().data(), packet.getByteCount() );
    SW_REQUIRE_TRUE( receiver.readPacket( kStart + Duration::fromMilliseconds( 50 ), reader ) );

    // 아레나에 덧붙이기 — 앞에 있던 바이트는 그대로 두고 메시지 바이트만 뒤에 붙는다.
    SecretBuffer arena;
    arena.appendByte( 0xEE );
    SW_REQUIRE_TRUE( receiver.receiveMessageAppend( NetChannelType::UnreliableSequenced, arena ) );
    SW_REQUIRE_TRUE( receiver.receiveMessageAppend( NetChannelType::UnreliableSequenced, arena ) );
    SW_EXPECT_FALSE( receiver.receiveMessageAppend( NetChannelType::UnreliableSequenced, arena ) );
    const vector<uint8> expected{ 0xEE, 0x20, 9, 0x21, 7, 7 };
    SW_EXPECT_TRUE( vector<uint8>( arena.data(), arena.data() + arena.size() ) == expected );
}

SW_TEST_CASE( NetConnectionTest, ReceivedMessageBuffersAreReusedThroughTheCallerBuffer )
{
    // 받는 쪽이 같은 버퍼로 계속 꺼내면 그 용량을 다시 쓴다 — 메시지마다 할당하지 않는다(연결 안의 사본은 지워 다시 쓸 줄로 간다).
    NetConnection sender;
    NetConnection receiver;
    SecretBuffer  received;
    const uint8*  pFirstStorage = nullptr;
    for ( int32 round = 0; round < 3; ++round )
    {
        const vector<uint8> message( 100, static_cast<uint8>( round ) );
        SW_REQUIRE_TRUE( sender.sendMessage( NetChannelType::Unreliable, message.data(), static_cast<int32>( message.size() ) ) );
        BitWriter packet;
        sender.writePacket( kStart + Duration::fromMilliseconds( 10 ) * round, packet, 300 );
        BitReader reader( packet.getBytes().data(), packet.getByteCount() );
        SW_REQUIRE_TRUE( receiver.readPacket( kStart + Duration::fromMilliseconds( 10 ) * round, reader ) );
        SW_REQUIRE_TRUE( NetTestUtil::tryReadMessage( receiver, NetChannelType::Unreliable, received ) );
        SW_EXPECT_TRUE( NetTestUtil::copyBytes( received ) == message );
        if ( round == 0 )
            pFirstStorage = received.data();
    }
    // 1 회째에 잡은 블록에 2 · 3 회째 메시지를 복사했다.
    SW_EXPECT_TRUE( received.data() == pFirstStorage );
}

/** @brief [NetConnectionTest] 결함: 앱이 멈춘 동안 쌓인 비신뢰 스냅숏이 받은 큐를 넘기면 연결이 끊겼다 — 비신뢰는 오래된 것부터 버리고 연결을 지킨다 */
SW_TEST_CASE( NetConnectionTest, UnreliableReceiveOverflowDropsTheOldest )
{
    NetConnection sender;
    NetConnection receiver;
    const int32   perMessage = 1000 + NetConnection::kIncomingMessageOverheadBytes;
    const int32   fitCount   = NetConnection::kMaxPendingReceiveBytes / perMessage;
    const int32   extraCount = 3;
    vector<uint8> message( 1000, 0x30 );
    for ( int32 round = 0; round < fitCount + extraCount; ++round )
    {
        message[0] = static_cast<uint8>( round );
        message[1] = static_cast<uint8>( round >> 8 );
        SW_REQUIRE_TRUE( sender.sendMessage( NetChannelType::Unreliable, message.data(), static_cast<int32>( message.size() ) ) );
        BitWriter packet;
        sender.writePacket( kStart + Duration::fromMilliseconds( 1 ) * round, packet, 1200 );
        BitReader reader( packet.getBytes().data(), packet.getByteCount() );
        SW_REQUIRE_TRUE( receiver.readPacket( kStart + Duration::fromMilliseconds( 1 ) * round, reader ) );
    }
    SW_EXPECT_FALSE( receiver.hasReceiveOverflowed() );
    SecretBuffer received;
    int32        expected = extraCount; // 앞의 셋을 버렸다
    while ( NetTestUtil::tryReadMessage( receiver, NetChannelType::Unreliable, received ) )
    {
        SW_EXPECT_EQUAL( expected, static_cast<int32>( received.data()[0] ) | ( static_cast<int32>( received.data()[1] ) << 8 ) );
        ++expected;
    }
    SW_EXPECT_EQUAL( fitCount + extraCount, expected );
}

SW_TEST_CASE( NetConnectionTest, ReliableReceiveOverflowIsFlaggedAndDrainingFreesRoom )
{
    // 게임이 꺼내지 않는 동안 상대가 신뢰 메시지를 계속 넣으면 받은 큐가 상한에서 멈추고 표시가 선다(호스트는 이 표시로 끊는다).
    NetConnection       sender;
    NetConnection       receiver;
    const vector<uint8> message( 1000, 0x30 );
    const int32         perMessage    = 1000 + NetConnection::kIncomingMessageOverheadBytes;
    const int32         fitCount      = NetConnection::kMaxPendingReceiveBytes / perMessage;
    int32               deliveredSeen = 0;
    SW_EXPECT_LOG( "Net.ReceiveOverflow" ); // 받은 큐 넘침은 경고로 알린다
    for ( int32 round = 0; round <= fitCount; ++round )
    {
        SW_REQUIRE_TRUE( sender.sendMessage( NetChannelType::ReliableOrdered, message.data(), static_cast<int32>( message.size() ) ) );
        BitWriter packet;
        sender.writePacket( kStart + Duration::fromMilliseconds( 1 ) * round, packet, 1200 );
        BitReader reader( packet.getBytes().data(), packet.getByteCount() );
        SW_REQUIRE_TRUE( receiver.readPacket( kStart + Duration::fromMilliseconds( 1 ) * round, reader ) );
        if ( round < fitCount )
            SW_REQUIRE_FALSE( receiver.hasReceiveOverflowed() );
        BitWriter acknowledgement; // 확인을 돌려줘 보내는 쪽의 신뢰 창을 비운다
        receiver.writePacket( kStart + Duration::fromMilliseconds( 1 ) * round, acknowledgement, 1200 );
        BitReader acknowledgementReader( acknowledgement.getBytes().data(), acknowledgement.getByteCount() );
        SW_REQUIRE_TRUE( sender.readPacket( kStart + Duration::fromMilliseconds( 1 ) * round, acknowledgementReader ) );
    }
    SW_EXPECT_TRUE( receiver.hasReceiveOverflowed() );
    SecretBuffer received;
    while ( NetTestUtil::tryReadMessage( receiver, NetChannelType::ReliableOrdered, received ) )
    {
        ++deliveredSeen;
    }
    SW_EXPECT_EQUAL( fitCount, deliveredSeen ); // 넘친 하나는 버렸다
}

/** @brief [NetConnectionTest] 보내는 쪽 신뢰 시한 — 상대의 확인이 없으면 처음 보낸 때부터 재고, 확인되면 풀린다. 디버거에 멈춘 시간은 빼고 잰다. */
SW_TEST_CASE( NetConnectionTest, UnacknowledgedReliableMessageTimesOutFromItsFirstSend )
{
    NetConnection       sender;
    NetConnection       receiver;
    const Duration      limit   = Duration::fromSeconds( 1 );
    const vector<uint8> message = NetTestUtil::makeMessage( 1 );
    SW_REQUIRE_TRUE( sender.sendMessage( NetChannelType::ReliableOrdered, message.data(), static_cast<int32>( message.size() ) ) );
    SW_EXPECT_FALSE( sender.hasReliableSendTimedOut( kStart + Duration::fromSeconds( 9 ), limit ) ); // 아직 보낸 적이 없다
    BitWriter lost;
    sender.writePacket( kStart, lost, 300 );
    BitWriter resent; // 재전송은 시한을 다시 시작하지 않는다
    sender.writePacket( kStart + Duration::fromMilliseconds( 900 ), resent, 300 );
    SW_EXPECT_FALSE( sender.hasReliableSendTimedOut( kStart + Duration::fromMilliseconds( 900 ), limit ) );
    SW_EXPECT_TRUE( sender.hasReliableSendTimedOut( kStart + Duration::fromMilliseconds( 1100 ), limit ) );
    sender.shiftReliableSendClock( Duration::fromMilliseconds( 500 ) );
    SW_EXPECT_FALSE( sender.hasReliableSendTimedOut( kStart + Duration::fromMilliseconds( 1100 ), limit ) );

    BitReader reader( resent.getBytes().data(), resent.getByteCount() );
    SW_REQUIRE_TRUE( receiver.readPacket( kStart + Duration::fromMilliseconds( 910 ), reader ) );
    BitWriter acknowledgement;
    receiver.writePacket( kStart + Duration::fromMilliseconds( 920 ), acknowledgement, 300 );
    BitReader acknowledgementReader( acknowledgement.getBytes().data(), acknowledgement.getByteCount() );
    SW_REQUIRE_TRUE( sender.readPacket( kStart + Duration::fromMilliseconds( 930 ), acknowledgementReader ) );
    SW_EXPECT_FALSE( sender.hasReliableSendTimedOut( kStart + Duration::fromSeconds( 9 ), limit ) );
}

/** @brief [NetConnectionTest] 장벽이 아닌 신뢰 메시지를 잃어도 `AfterReliable` 비신뢰 메시지는 늦지 않는다 */
SW_TEST_CASE( NetConnectionTest, AfterReliableIgnoresLossOfNonBarrierReliable )
{
    NetConnection       sender;
    NetConnection       receiver;
    const vector<uint8> plain = NetTestUtil::makeMessage( 1 );
    SW_REQUIRE_TRUE( sender.sendMessage( NetChannelType::ReliableOrdered, plain.data(), static_cast<int32>( plain.size() ) ) );
    BitWriter lost;
    sender.writePacket( kStart, lost, 300 );

    const vector<uint8> update = NetTestUtil::makeMessage( 2 );
    SW_REQUIRE_TRUE( sender.sendMessage( NetChannelType::Unreliable, update.data(), static_cast<int32>( update.size() ), NetReliableOrder::AfterReliable ) );
    BitWriter packet;
    sender.writePacket( kStart + Duration::fromMilliseconds( 10 ), packet, 300 );
    BitReader reader( packet.getBytes().data(), packet.getByteCount() );
    SW_REQUIRE_TRUE( receiver.readPacket( kStart + Duration::fromMilliseconds( 20 ), reader ) );
    SecretBuffer buffer;
    SW_REQUIRE_TRUE( NetTestUtil::tryReadMessage( receiver, NetChannelType::Unreliable, buffer ) );
    SW_EXPECT_EQUAL( 2, NetTestUtil::readMessageValue( buffer ) );
}

/**
 * @brief [NetConnectionTest] `AfterReliable` 비신뢰 메시지는 앞선 장벽 메시지를 잃으면 받는 쪽이 붙잡고, 재전송이 닿으면 내준다. 표시 없는 메시지는 바로 지나간다.
 * @details 붙잡지 않으면 갱신이 등장(신뢰)보다 먼저 닿아 버려지는데 패킷은 확인돼 보낸 쪽이 전달된 것으로 안다.
 */
SW_TEST_CASE( NetConnectionTest, AfterReliableUnreliableWaitsForLostReliableMessage )
{
    NetConnection       sender;
    NetConnection       receiver;
    const vector<uint8> first = NetTestUtil::makeMessage( 1 );
    SW_REQUIRE_TRUE( sender.sendMessage( NetChannelType::ReliableOrdered, first.data(), static_cast<int32>( first.size() ), NetReliableOrder::Barrier ) );
    BitWriter lost;
    sender.writePacket( kStart, lost, 300 );

    const vector<uint8> held = NetTestUtil::makeMessage( 2 );
    const vector<uint8> free = NetTestUtil::makeMessage( 3 );
    SW_REQUIRE_TRUE( sender.sendMessage( NetChannelType::Unreliable, held.data(), static_cast<int32>( held.size() ), NetReliableOrder::AfterReliable ) );
    SW_REQUIRE_TRUE( sender.sendMessage( NetChannelType::Unreliable, free.data(), static_cast<int32>( free.size() ) ) );
    BitWriter early;
    sender.writePacket( kStart + Duration::fromMilliseconds( 10 ), early, 300 );
    BitReader earlyReader( early.getBytes().data(), early.getByteCount() );
    SW_REQUIRE_TRUE( receiver.readPacket( kStart + Duration::fromMilliseconds( 20 ), earlyReader ) );
    SecretBuffer buffer;
    SW_REQUIRE_TRUE( NetTestUtil::tryReadMessage( receiver, NetChannelType::Unreliable, buffer ) );
    SW_EXPECT_EQUAL( 3, NetTestUtil::readMessageValue( buffer ) );
    SW_EXPECT_FALSE( NetTestUtil::tryReadMessage( receiver, NetChannelType::Unreliable, buffer ) );

    BitWriter resent;
    sender.writePacket( kStart + Duration::fromSeconds( 2 ), resent, 300 );
    BitReader resentReader( resent.getBytes().data(), resent.getByteCount() );
    SW_REQUIRE_TRUE( receiver.readPacket( kStart + Duration::fromSeconds( 2 ), resentReader ) );
    SW_REQUIRE_TRUE( NetTestUtil::tryReadMessage( receiver, NetChannelType::ReliableOrdered, buffer ) );
    SW_EXPECT_EQUAL( 1, NetTestUtil::readMessageValue( buffer ) );
    SW_REQUIRE_TRUE( NetTestUtil::tryReadMessage( receiver, NetChannelType::Unreliable, buffer ) );
    SW_EXPECT_EQUAL( 2, NetTestUtil::readMessageValue( buffer ) );
}

/**
 * @brief [NetConnectionTest] 받기 커서가 서 있는 동안 온 패킷은 붙든 비신뢰를 건드리지 않고, 커서가 닿으면 그동안 붙든 것을 온 순서대로 모두 내준다
 * @details 붙든 목록은 커서가 움직인 패킷에서만 훑는다(패킷마다 훑으면 상한까지 쌓은 상대가 패킷 하나로 전체를 훑게 한다). 커서가 선 패킷에서 새로 붙든 것이
 *          다음 훑기에서 빠지지 않는지 본다.
 */
SW_TEST_CASE( NetConnectionTest, HeldUnreliableWaitsThroughPacketsThatDoNotMoveTheReliableCursor )
{
    NetConnection       sender;
    NetConnection       receiver;
    const vector<uint8> barrier = NetTestUtil::makeMessage( 1 );
    SW_REQUIRE_TRUE( sender.sendMessage( NetChannelType::ReliableOrdered, barrier.data(), static_cast<int32>( barrier.size() ), NetReliableOrder::Barrier ) );
    BitWriter lost;
    sender.writePacket( kStart, lost, 300 );

    // 붙들릴 것(2 · 5)과 바로 지나갈 것(3 · 4)을 패킷 하나씩에 실어 보낸다. 신뢰 메시지는 아직 다시 보낼 때가 아니라 커서는 그대로다.
    SecretBuffer buffer;
    int32        packetIndex = 0;
    for ( const int32 value : { 2, 3, 4, 5 } )
    {
        const bool          bAfterReliable = value == 2 || value == 5;
        const vector<uint8> message        = NetTestUtil::makeMessage( value );
        const auto          order          = bAfterReliable ? NetReliableOrder::AfterReliable : NetReliableOrder::Independent;
        SW_REQUIRE_TRUE( sender.sendMessage( NetChannelType::Unreliable, message.data(), static_cast<int32>( message.size() ), order ) );
        ++packetIndex;
        const MonotonicNanoseconds time = kStart + Duration::fromMilliseconds( 10 * packetIndex );
        BitWriter                  packet;
        sender.writePacket( time, packet, 300 );
        BitReader reader( packet.getBytes().data(), packet.getByteCount() );
        SW_REQUIRE_TRUE( receiver.readPacket( time, reader ) );
        if ( bAfterReliable )
        {
            SW_EXPECT_FALSE( NetTestUtil::tryReadMessage( receiver, NetChannelType::Unreliable, buffer ) );
            continue;
        }
        SW_REQUIRE_TRUE( NetTestUtil::tryReadMessage( receiver, NetChannelType::Unreliable, buffer ) );
        SW_EXPECT_EQUAL( value, NetTestUtil::readMessageValue( buffer ) );
        SW_EXPECT_FALSE( NetTestUtil::tryReadMessage( receiver, NetChannelType::Unreliable, buffer ) );
    }

    BitWriter resent;
    sender.writePacket( kStart + Duration::fromSeconds( 2 ), resent, 300 );
    BitReader resentReader( resent.getBytes().data(), resent.getByteCount() );
    SW_REQUIRE_TRUE( receiver.readPacket( kStart + Duration::fromSeconds( 2 ), resentReader ) );
    SW_REQUIRE_TRUE( NetTestUtil::tryReadMessage( receiver, NetChannelType::ReliableOrdered, buffer ) );
    SW_EXPECT_EQUAL( 1, NetTestUtil::readMessageValue( buffer ) );
    SW_REQUIRE_TRUE( NetTestUtil::tryReadMessage( receiver, NetChannelType::Unreliable, buffer ) );
    SW_EXPECT_EQUAL( 2, NetTestUtil::readMessageValue( buffer ) );
    SW_REQUIRE_TRUE( NetTestUtil::tryReadMessage( receiver, NetChannelType::Unreliable, buffer ) );
    SW_EXPECT_EQUAL( 5, NetTestUtil::readMessageValue( buffer ) );
    SW_EXPECT_FALSE( NetTestUtil::tryReadMessage( receiver, NetChannelType::Unreliable, buffer ) );
}

/** @brief [NetConnectionTest] 신뢰 창 밖의 순서 표시는 깨진 패킷이다 — 받아들이면 영영 차지 않는 대기가 생긴다 */
SW_TEST_CASE( NetConnectionTest, OrderMarkBeyondReliableWindowRejectsThePacket )
{
    for ( const uint32 extra : { 0u, 1u } ) // 창 끝은 받고, 하나 넘으면 거절한다
    {
        BitWriter packet;
        packet.writeBits( 0u, 16 );      // 시퀀스
        packet.writeBits( 0xFFFFu, 16 ); // 확인
        packet.writeBits( 0u, 32 );      // 확인 비트
        packet.writeBool( true );
        packet.writeBits( static_cast<uint32>( NetChannelType::Unreliable ), 2 );
        packet.writeBool( true ); // 순서 표시
        packet.writeBits( static_cast<uint32>( NetConnection::kReliableWindow ) + extra, 16 );
        packet.writeBits( 0u, NetConnection::kMessageSizeBits );
        packet.writeBool( false ); // 메시지 끝
        packet.writeBool( false ); // 확인 요청
        NetConnection receiver;
        BitReader     reader( packet.getBytes().data(), packet.getByteCount() );
        SW_EXPECT_EQUAL( extra == 0u, receiver.readPacket( kStart, reader ) );
    }
}

/**
 * @brief [NetConnectionTest] 몸이 깨진 패킷은 확인하지 않는다 — 그 안의 신뢰 메시지는 확인되지 않았으니 다시 보내져 도착한다
 * @details 시퀀스를 받은 표에 먼저 넣고 몸을 읽으면, 읽기에 실패해도 다음 답의 확인에 그 시퀀스가 실린다. 보낸 쪽은 그 패킷의 신뢰 메시지를 전달된 것으로
 *          지우고 다시 보내지 않는다 — 체크섬은 맞고 몸이 틀린 패킷(다른 빌드 · 악의) 하나가 메시지를 영영 없앤다.
 */
SW_TEST_CASE( NetConnectionTest, MalformedPayloadIsNotAcknowledged )
{
    NetConnection       sender;
    NetConnection       receiver;
    const vector<uint8> message = NetTestUtil::makeMessage( 777, 40 );
    SW_REQUIRE_TRUE( sender.sendMessage( NetChannelType::ReliableOrdered, message.data(), static_cast<int32>( message.size() ) ) );
    BitWriter packet;
    sender.writePacket( kStart, packet, 300 );
    // 머리(시퀀스 · 확인)는 온전하고 메시지 몸이 잘렸다.
    SW_REQUIRE_TRUE( packet.getByteCount() > 40 );
    BitReader truncated( packet.getBytes().data(), 20 );
    SW_EXPECT_FALSE( receiver.readPacket( kStart + Duration::fromMilliseconds( 50 ), truncated ) );

    SecretBuffer         buffer;
    int32                receivedCount = 0;
    int32                receivedValue = 0;
    MonotonicNanoseconds time          = kStart + Duration::fromMilliseconds( 100 );
    for ( int32 round = 0; round < 40 && receivedCount == 0; ++round )
    {
        time += Duration::fromMilliseconds( 50 );
        BitWriter reply;
        receiver.writePacket( time, reply, 300 );
        BitReader replyReader( reply.getBytes().data(), reply.getByteCount() );
        (void)sender.readPacket( time + Duration::fromMilliseconds( 10 ), replyReader ); // ack 만 받으면 된다 — 결과는 아래 수신 메시지로 확인한다
        BitWriter next;
        sender.writePacket( time + Duration::fromMilliseconds( 20 ), next, 300 );
        BitReader nextReader( next.getBytes().data(), next.getByteCount() );
        (void)receiver.readPacket( time + Duration::fromMilliseconds( 30 ), nextReader ); // 중복이면 false — 결과는 아래 수신 메시지로 확인한다
        while ( NetTestUtil::tryReadMessage( receiver, NetChannelType::ReliableOrdered, buffer ) )
        {
            ++receivedCount;
            receivedValue = NetTestUtil::readMessageValue( buffer ); // 빈 큐의 다음 호출이 버퍼를 비우므로 받은 자리에서 읽는다
        }
    }
    SW_REQUIRE_EQUAL( 1, receivedCount );
    SW_EXPECT_EQUAL( 777, receivedValue );
    // 이번에는 온전한 패킷이 확인된다.
    BitWriter finalReply;
    receiver.writePacket( time + Duration::fromMilliseconds( 50 ), finalReply, 300 );
    BitReader finalReader( finalReply.getBytes().data(), finalReply.getByteCount() );
    SW_REQUIRE_TRUE( sender.readPacket( time + Duration::fromMilliseconds( 60 ), finalReader ) );
    SW_EXPECT_EQUAL( 0, sender.getPendingReliableCount() );
}

/**
 * @brief [NetConnectionTest] 대역폭 통계는 최근 1 초에 보내고 받은 패킷을 모두 센다 — 보내기 간격이 짧아도(120 Hz) 덜 측정하지 않는다
 * @details 최근 64 패킷만 보면 1/64 초보다 짧은 간격에서는 1 초 창의 일부만 센다(120 Hz 면 절반 남짓).
 */
SW_TEST_CASE( NetConnectionTest, BandwidthStatCountsEveryPacketInTheLastSecond )
{
    NetConnection       sender;
    NetConnection       receiver;
    const vector<uint8> payload     = NetTestUtil::makeMessage( 1, 100 );
    int32               packetBytes = 0;
    for ( int32 frame = 0; frame <= 240; ++frame )
    {
        const MonotonicNanoseconds time = kStart + Duration::fromSeconds( 1 ) * frame / 120;
        SW_REQUIRE_TRUE( sender.sendMessage( NetChannelType::Unreliable, payload.data(), static_cast<int32>( payload.size() ) ) );
        BitWriter packet;
        sender.writePacket( time, packet, 1200 );
        packetBytes = packet.getByteCount();
        BitReader reader( packet.getBytes().data(), packet.getByteCount() );
        SW_REQUIRE_TRUE( receiver.readPacket( time + Duration::fromMilliseconds( 10 ), reader ) );
    }
    // 120 패킷 × 바이트 × 8 비트 / 1000 = 초당 킬로비트.
    const float32 expectedKilobits = 120.0f * static_cast<float32>( packetBytes ) * 8.0f / 1000.0f;
    SW_EXPECT_NEAR( expectedKilobits, sender.getStats()._sentBandwidth, expectedKilobits * 0.05f );
    SW_EXPECT_NEAR( expectedKilobits, receiver.getStats()._receivedBandwidth, expectedKilobits * 0.05f );
}

/**
 * @brief [NetConnectionTest] 뒤에 보낸 패킷들이 확인됐는데 확인이 없는 패킷의 신뢰 메시지는 재전송 간격을 기다리지 않고 바로 다시 실린다(빠른 재전송)
 * @details 재전송을 시계(RTT 기반)로만 하면 손실 많은 회선에서 신뢰 순서 채널의 꼬리가 길다 — 앞 메시지를 기다리는 머리 막힘이 그 지연을 뒤 메시지 모두에
 *          옮긴다(250 ms · 손실 15 % 파괴 시나리오에서 사건 최대 지연 4.1 초). 여기서는 RTT 를 1 초로 익힌 뒤 회선이 빨라진 경우로, 시계라면 1 초 넘게
 *          기다릴 메시지가 0.1 초 안에 다시 간다.
 */
SW_TEST_CASE( NetConnectionTest, LostPacketIsResentBeforeTheResendDelay )
{
    NetConnection sender;
    NetConnection receiver;
    const auto    sendTo = []( NetConnection& from, NetConnection& to, MonotonicNanoseconds sendTime, MonotonicNanoseconds receiveTime, bool bDeliver )
    {
        BitWriter packet;
        from.writePacket( sendTime, packet, 300 );
        if ( bDeliver == false )
            return;
        BitReader reader( packet.getBytes().data(), packet.getByteCount() );
        (void)to.readPacket( receiveTime, reader ); // 버린 · 중복 패킷이면 false — 결과는 테스트 단언이 본다
    };
    // RTT 1 초를 익힌다 — 한쪽 0.5 초.
    MonotonicNanoseconds time = kStart;
    for ( int32 round = 0; round < 30; ++round )
    {
        time += Duration::fromSeconds( 1 );
        sendTo( sender, receiver, time, time + Duration::fromMilliseconds( 500 ), true );
        sendTo( receiver, sender, time + Duration::fromMilliseconds( 500 ), time + Duration::fromSeconds( 1 ), true );
    }
    SW_REQUIRE_TRUE( sender.getStats()._rtt > 0.8f );

    // 신뢰 메시지를 실은 패킷을 잃고, 뒤의 패킷 넷(비신뢰)은 빨라진 회선으로 간다.
    time += Duration::fromSeconds( 2 );
    const vector<uint8> message = NetTestUtil::makeMessage( 4242, 8 );
    SW_REQUIRE_TRUE( sender.sendMessage( NetChannelType::ReliableOrdered, message.data(), static_cast<int32>( message.size() ) ) );
    sendTo( sender, receiver, time, time, false );
    for ( int32 index = 1; index <= 4; ++index )
    {
        const vector<uint8> filler = NetTestUtil::makeMessage( index, 4 );
        SW_REQUIRE_TRUE( sender.sendMessage( NetChannelType::Unreliable, filler.data(), static_cast<int32>( filler.size() ) ) );
        sendTo( sender, receiver, time + Duration::fromMilliseconds( 10 ) * index, time + Duration::fromMilliseconds( 10 ) * index + Duration::fromMilliseconds( 20 ), true );
    }
    sendTo( receiver, sender, time + Duration::fromMilliseconds( 70 ), time + Duration::fromMilliseconds( 90 ), true );
    sendTo( sender, receiver, time + Duration::fromMilliseconds( 100 ), time + Duration::fromMilliseconds( 120 ), true );
    SecretBuffer buffer;
    SW_REQUIRE_TRUE( NetTestUtil::tryReadMessage( receiver, NetChannelType::ReliableOrdered, buffer ) );
    SW_EXPECT_EQUAL( 4242, NetTestUtil::readMessageValue( buffer ) );
}

/**
 * @brief [NetConnectionTest] 채널 상한을 넘는 메시지는 오류 로그와 함께 거절되고 아무것도 남기지 않는다. 신뢰 창이 메시지 전체를 받을 수 없으면 통째로 거절된다 — 막힘은 오류가 아니다(로그 없음)
 */
SW_TEST_CASE( NetConnectionTest, OversizedMessagesAreRefusedLoudlyAndAFullWindowQuietly )
{
    NetConnection       connection;
    const vector<uint8> tooLarge     = NetTestUtil::makePatternMessage( 6u, NetConnection::kMaxReliableMessageSize + 1 );
    const vector<uint8> unfragmented = NetTestUtil::makePatternMessage( 7u, NetConnection::kMaxSingleMessageSize + 1 );
    {
        SW_EXPECT_LOG( "Net.MessageTooLarge" ); // 채널 상한을 넘는 셋은 오류와 함께 거절한다
        SW_EXPECT_FALSE( connection.sendMessage( NetChannelType::ReliableOrdered, tooLarge.data(), static_cast<int32>( tooLarge.size() ) ) );
        SW_EXPECT_FALSE( connection.sendMessage( NetChannelType::UnreliableSequenced, unfragmented.data(), static_cast<int32>( unfragmented.size() ) ) );
        SW_EXPECT_FALSE( connection.sendMessage( NetChannelType::Unreliable, unfragmented.data(), static_cast<int32>( unfragmented.size() ) ) );
    }
    SW_EXPECT_EQUAL( 0, connection.getPendingReliableCount() ); // 거절한 것은 조각 하나도 남기지 않는다
    SW_EXPECT_FALSE( connection.hasDataToSend( kStart ) );

    // 창 — 64 KB 는 조각 64 개. 셋(192)은 들어가고, 넷째(256)는 창(미확인 255)을 넘어 통째로 거절된다. 63 개짜리는 꼭 맞고, 그 뒤 1 바이트는 거절된다.
    // 창이 차서 거절하는 것은 오류가 아니다 — 다른 id 의 로그가 나오면 케이스의 로그 게이트가 실패시킨다.
    const vector<uint8> largest    = NetTestUtil::makePatternMessage( 5u, NetConnection::kMaxReliableMessageSize );
    const int32         perMessage = NetConnection::kMaxReliableMessageSize / NetConnection::kMaxSingleMessageSize;
    for ( int32 index = 0; index < 3; ++index )
    {
        SW_EXPECT_TRUE( connection.sendMessage( NetChannelType::ReliableOrdered, largest.data(), static_cast<int32>( largest.size() ) ) );
    }
    SW_EXPECT_EQUAL( 3 * perMessage, connection.getPendingReliableCount() );
    SW_EXPECT_FALSE( connection.sendMessage( NetChannelType::ReliableOrdered, largest.data(), static_cast<int32>( largest.size() ) ) );
    SW_EXPECT_EQUAL( 3 * perMessage, connection.getPendingReliableCount() );
    SW_EXPECT_TRUE( connection.sendMessage( NetChannelType::ReliableOrdered, largest.data(), 63 * NetConnection::kMaxSingleMessageSize ) );
    SW_EXPECT_EQUAL( NetConnection::kReliableWindow - 1, connection.getPendingReliableCount() );
    SW_EXPECT_FALSE( connection.sendMessage( NetChannelType::ReliableOrdered, largest.data(), 1 ) );
}

/**
 * @brief [NetConnectionTest] 큰 신뢰 메시지의 조각이 패킷을 채워도 순서만 메시지(스냅샷)가 굶지 않는다 — 앞 패킷이 남겼으면 다음 패킷은 그쪽부터 싣는다(번갈아)
 * @details 조각(1 KB) 뒤에는 150 B 남짓만 남아 600 B 스냅샷이 못 들어간다. 늘 신뢰부터 실으면 32 KB 를 보내는 동안 스냅샷이 하나도 가지 않는다.
 */
SW_TEST_CASE( NetConnectionTest, LargeReliableMessageDoesNotStarveSequencedMessages )
{
    NetConnection       sender;
    NetConnection       receiver;
    const int32         fragmentCount = 32;
    const vector<uint8> large         = NetTestUtil::makePatternMessage( 10u, fragmentCount * NetConnection::kMaxSingleMessageSize );
    SW_REQUIRE_TRUE( sender.sendMessage( NetChannelType::ReliableOrdered, large.data(), static_cast<int32>( large.size() ) ) );
    const auto exchange = [&]( MonotonicNanoseconds time )
    {
        BitWriter packet;
        sender.writePacket( time, packet, kNetMaxPacketSize - 8 );
        BitReader reader( packet.getBytes().data(), packet.getByteCount() );
        SW_EXPECT_TRUE( receiver.readPacket( time + Duration::fromMilliseconds( 10 ), reader ) );
        BitWriter reply;
        receiver.writePacket( time + Duration::fromMilliseconds( 10 ), reply, kNetMaxPacketSize - 8 );
        BitReader replyReader( reply.getBytes().data(), reply.getByteCount() );
        (void)sender.readPacket( time + Duration::fromMilliseconds( 20 ), replyReader ); // ack 만 받으면 된다 — 결과는 아래 스냅숏 수로 확인한다
    };
    int32        snapshotCount = 0;
    SecretBuffer buffer;
    for ( int32 frame = 0; frame < 20; ++frame )
    {
        vector<uint8> snapshot( 600, static_cast<uint8>( frame ) );
        snapshot[0] = 0x10; // 종류 하나 — 흐름 하나
        SW_REQUIRE_TRUE( sender.sendMessage( NetChannelType::UnreliableSequenced, snapshot.data(), static_cast<int32>( snapshot.size() ) ) );
        exchange( kStart + Duration::fromMilliseconds( 50 ) * frame );
        while ( NetTestUtil::tryReadMessage( receiver, NetChannelType::UnreliableSequenced, buffer ) )
        {
            ++snapshotCount;
        }
    }
    SW_EXPECT_TRUE_MSG( snapshotCount >= 9, "about every other packet carries the snapshot" );
    SW_EXPECT_TRUE_MSG( fragmentCount - sender.getPendingReliableCount() >= 9, "the reliable transfer keeps going too" );

    // 스냅샷이 그치면 조각만 — 메시지는 바이트 그대로 끝난다.
    vector<vector<uint8>> listReceived;
    for ( int32 frame = 20; frame < 80 && listReceived.empty(); ++frame )
    {
        exchange( kStart + Duration::fromMilliseconds( 50 ) * frame );
        while ( NetTestUtil::tryReadMessage( receiver, NetChannelType::ReliableOrdered, buffer ) )
        {
            listReceived.push_back( NetTestUtil::copyBytes( buffer ) );
        }
    }
    SW_REQUIRE_EQUAL( size_t{ 1 }, listReceived.size() );
    SW_EXPECT_TRUE( listReceived[0] == large );
}

/**
 * @brief [NetConnectionTest] 신뢰 · 순서 없음 메시지는 앞 신뢰 메시지를 잃어도 기다리지 않고 받는 대로 건네지고, 다시 와도 두 번 건네지지 않는다. 신뢰 순서는 여전히 순서대로다
 * @details 두 채널은 신뢰 id · 창을 같이 쓴다 — 순서 없음 자리에는 "건넸다" 표만 남아 순서 커서가 지나간다. 순서 없음은 조각나지 않는다(1 KB 까지).
 */
SW_TEST_CASE( NetConnectionTest, ReliableUnorderedSkipsTheHeadOfLineButStaysReliable )
{
    NetConnection sender;
    NetConnection receiver;
    const auto    writeOne = [&sender]( NetChannelType channel, int32 value, MonotonicNanoseconds time ) -> vector<uint8>
    {
        const vector<uint8> message = NetTestUtil::makeMessage( value );
        SW_EXPECT_TRUE( sender.sendMessage( channel, message.data(), static_cast<int32>( message.size() ) ) );
        BitWriter packet;
        sender.writePacket( time, packet, 300 );
        return vector<uint8>( packet.getBytes().data(), packet.getBytes().data() + packet.getByteCount() );
    };
    const auto deliver = [&receiver]( const vector<uint8>& listPacket, MonotonicNanoseconds time ) -> bool
    {
        BitReader reader( listPacket.data(), static_cast<int32>( listPacket.size() ) );
        return receiver.readPacket( time, reader );
    };
    const auto pollAll = [&receiver]( NetChannelType channel ) -> vector<int32>
    {
        vector<int32> listValue;
        SecretBuffer  buffer;
        while ( NetTestUtil::tryReadMessage( receiver, channel, buffer ) )
        {
            listValue.push_back( NetTestUtil::readMessageValue( buffer ) );
        }
        return listValue;
    };

    // 패킷마다 메시지 하나 — 순서 1 · 없음 2 · 순서 3 · 없음 4. 첫 패킷(순서 1)을 잃고, 나머지는 뒤바뀌어 온다.
    (void)writeOne( NetChannelType::ReliableOrdered, 1, kStart );
    const vector<uint8> packetA = writeOne( NetChannelType::ReliableUnordered, 2, kStart + Duration::fromMilliseconds( 10 ) );
    const vector<uint8> packetB = writeOne( NetChannelType::ReliableOrdered, 3, kStart + Duration::fromMilliseconds( 20 ) );
    const vector<uint8> packetC = writeOne( NetChannelType::ReliableUnordered, 4, kStart + Duration::fromMilliseconds( 30 ) );
    SW_REQUIRE_TRUE( deliver( packetC, kStart + Duration::fromMilliseconds( 50 ) ) );
    SW_REQUIRE_TRUE( deliver( packetA, kStart + Duration::fromMilliseconds( 60 ) ) );
    SW_REQUIRE_TRUE( deliver( packetB, kStart + Duration::fromMilliseconds( 70 ) ) );
    SW_EXPECT_TRUE( pollAll( NetChannelType::ReliableUnordered ) == ( vector<int32>{ 4, 2 } ) ); // 받는 대로 — 순서 1 을 기다리지 않는다
    SW_EXPECT_TRUE( pollAll( NetChannelType::ReliableOrdered ).empty() );                        // 순서 3 은 잃은 1 을 기다린다

    // 확인이 보내는 쪽에 가지 않았다 — 재전송 간격(0.1 초)이 지나 넷이 모두 다시 간다. 순서는 1, 3 으로 이어지고 없음 2 · 4 는 다시 건네지지 않는다.
    BitWriter resend;
    sender.writePacket( kStart + Duration::fromMilliseconds( 500 ), resend, 300 );
    BitReader resendReader( resend.getBytes().data(), resend.getByteCount() );
    SW_REQUIRE_TRUE( receiver.readPacket( kStart + Duration::fromMilliseconds( 550 ), resendReader ) );
    SW_EXPECT_TRUE( pollAll( NetChannelType::ReliableOrdered ) == ( vector<int32>{ 1, 3 } ) );
    SW_EXPECT_TRUE( pollAll( NetChannelType::ReliableUnordered ).empty() );

    // 순서 없음은 조각나지 않는다.
    SW_EXPECT_LOG( "Net.MessageTooLarge" ); // 조각 하나를 넘는 순서 없음 메시지는 오류와 함께 거절한다
    const vector<uint8> tooLarge( static_cast<size_t>( NetConnection::kMaxSingleMessageSize + 1 ), 0 );
    SW_EXPECT_FALSE( sender.sendMessage( NetChannelType::ReliableUnordered, tooLarge.data(), static_cast<int32>( tooLarge.size() ) ) );
}

/**
 * @brief [NetConnectionTest] 비신뢰 메시지는 보낼 줄에서 나이 상한(기본 0.25 초)을 넘게 기다리면 싣지 않고 버린다 — 포화가 풀릴 때 옛 비신뢰가 몰려 나가지 않는다. 상한 0 도 "무제한" 이 아니다
 */
SW_TEST_CASE( NetConnectionTest, UnreliableMessagesExpireAfterWaitingTooLong )
{
    NetConnection sender;
    NetConnection receiver;
    for ( int32 index = 0; index < 3; ++index )
    {
        const vector<uint8> buffer = NetTestUtil::makeMessage( index );
        SW_REQUIRE_TRUE( sender.sendMessage( NetChannelType::Unreliable, buffer.data(), 4 ) );
    }
    BitWriter starved;
    sender.writePacket( kStart, starved, 0 ); // 대역폭 토큰을 다 쓴 전송 — 헤더만 나가고 메시지는 기다린다
    SW_EXPECT_EQUAL( 3, sender.getQueuedUnreliableCount() );

    BitWriter late;
    sender.writePacket( kStart + Duration::fromMilliseconds( 500 ), late, 1200 ); // 0.5 초를 기다렸다 — 상한을 넘었다
    SW_EXPECT_EQUAL( 0, sender.getQueuedUnreliableCount() );
    SW_EXPECT_EQUAL( uint64( 3 ), sender.getStats()._expiredUnreliableCount );
    BitReader lateReader( late.getBytes().data(), late.getByteCount() );
    SW_EXPECT_TRUE( receiver.readPacket( kStart + Duration::fromMilliseconds( 500 ), lateReader ) );
    SecretBuffer buffer;
    SW_EXPECT_FALSE( NetTestUtil::tryReadMessage( receiver, NetChannelType::Unreliable, buffer ) );

    // 상한 안이면 그대로 간다.
    const vector<uint8> fresh = NetTestUtil::makeMessage( 7 );
    SW_REQUIRE_TRUE( sender.sendMessage( NetChannelType::Unreliable, fresh.data(), 4 ) );
    BitWriter onTime;
    sender.writePacket( kStart + Duration::fromMilliseconds( 600 ), onTime, 1200 );
    BitReader onTimeReader( onTime.getBytes().data(), onTime.getByteCount() );
    SW_EXPECT_TRUE( receiver.readPacket( kStart + Duration::fromMilliseconds( 600 ), onTimeReader ) );
    SW_REQUIRE_TRUE( NetTestUtil::tryReadMessage( receiver, NetChannelType::Unreliable, buffer ) );
    SW_EXPECT_EQUAL( 7, NetTestUtil::readMessageValue( buffer ) );

    // 상한 0 — 처음 적힌 쓰기에만 실릴 수 있고, 그 뒤 쓰기에서는 버린다(줄이 자라지 않는다).
    SW_REQUIRE_TRUE( sender.sendMessage( NetChannelType::Unreliable, fresh.data(), 4 ) );
    BitWriter noRoom;
    sender.writePacket( kStart + Duration::fromSeconds( 1 ), noRoom, 0, NetConnection::kDefaultAckRequestInterval, Duration::zero() );
    SW_EXPECT_EQUAL( 1, sender.getQueuedUnreliableCount() );
    BitWriter muchLater;
    sender.writePacket( kStart + Duration::fromSeconds( 5 ), muchLater, 1200, NetConnection::kDefaultAckRequestInterval, Duration::zero() );
    SW_EXPECT_EQUAL( 0, sender.getQueuedUnreliableCount() );
    SW_EXPECT_EQUAL( uint64( 4 ), sender.getStats()._expiredUnreliableCount );
}

/**
 * @brief [NetConnectionTest] 한 종류가 쉬는 동안 다른 종류가 번호 공간의 반(32768) 넘게 나가도, 다시 나온 그 종류는 버려지지 않는다 — 번호는 종류마다 따로 센다(감사 N-2)
 */
SW_TEST_CASE( NetConnectionTest, SequencedTypeIdleForHalfTheSequenceSpaceStillDelivers )
{
    constexpr int32     kOtherTypePacketCount = 40000;
    NetConnection       sender;
    NetConnection       receiver;
    const vector<uint8> poseOld{ 0x15, 1 };
    const vector<uint8> snapshot{ 0x10, 2 };
    const vector<uint8> poseNew{ 0x15, 3 };

    vector<vector<uint8>> listReceived; // 자세 종류만 모은다
    SecretBuffer          buffer;
    const auto            deliver = [&]( BitWriter& packet )
    {
        BitReader reader( packet.getBytes().data(), packet.getByteCount() );
        SW_EXPECT_TRUE( receiver.readPacket( kStart + Duration::fromMilliseconds( 100 ), reader ) );
        while ( NetTestUtil::tryReadMessage( receiver, NetChannelType::UnreliableSequenced, buffer ) )
        {
            if ( buffer.data()[0] == poseOld[0] )
                listReceived.push_back( NetTestUtil::copyBytes( buffer ) );
        }
    };
    SW_REQUIRE_TRUE( sender.sendMessage( NetChannelType::UnreliableSequenced, poseOld.data(), 2 ) );
    BitWriter firstPacket;
    sender.writePacket( kStart, firstPacket, 300 );
    deliver( firstPacket );
    for ( int32 packet = 0; packet < kOtherTypePacketCount; ++packet )
    {
        SW_REQUIRE_TRUE( sender.sendMessage( NetChannelType::UnreliableSequenced, snapshot.data(), 2 ) );
        BitWriter other; // 패킷 번호가 이어지게 받는 쪽도 읽는다(멀리 건너뛴 패킷은 받는 쪽이 거절한다)
        sender.writePacket( kStart, other, 300 );
        deliver( other );
    }
    SW_REQUIRE_TRUE( sender.sendMessage( NetChannelType::UnreliableSequenced, poseNew.data(), 2 ) );
    BitWriter lastPacket;
    sender.writePacket( kStart, lastPacket, 300 );
    deliver( lastPacket );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listReceived.size() );
    SW_EXPECT_TRUE( listReceived[0] == poseOld );
    SW_EXPECT_TRUE( listReceived[1] == poseNew );
}

/**
 * @brief [NetConnectionTest] 확인이 끝내 오지 않는 신뢰 메시지는 시한마다 시한을 두 배로 늘려 다시 싣는다 — 막힌 회선에 같은 메시지를 RTT 마다 쏟지 않는다(감사 N-11, RFC 6298 · ENet)
 */
SW_TEST_CASE( NetConnectionTest, TimedOutResendsBackOffExponentially )
{
    NetConnection       sender;
    const vector<uint8> message = NetTestUtil::makeMessage( 7, 8 );
    SW_REQUIRE_TRUE( sender.sendMessage( NetChannelType::ReliableOrdered, message.data(), static_cast<int32>( message.size() ) ) );
    // 3 초 동안 0.02 초마다 보내고 아무것도 확인되지 않는다. 시한 0.1 초를 두 배씩 — 0.1 · 0.3 · 0.7 · 1.5 · 3.1 초에 다시 싣는다(넷). 늘리지 않으면 스물아홉 번이다.
    for ( int32 step = 0; step <= 150; ++step )
    {
        BitWriter packet;
        sender.writePacket( kStart + Duration::fromMilliseconds( 20 ) * step, packet, 300 );
    }
    SW_EXPECT_TRUE( sender.getStats()._resentMessageCount >= 3 );
    SW_EXPECT_TRUE( sender.getStats()._resentMessageCount <= 5 );
}

/**
 * @brief [NetConnectionTest] 재전송 시한은 RTT 의 흔들림만큼 기다린다 — 왕복이 0.2 · 0.6 초로 흔들리면 평균 RTT + 50 ms 에 다시 싣지 않는다(감사 N-11, RFC 6298 SRTT + 4·RTTVAR)
 */
SW_TEST_CASE( NetConnectionTest, ResendDelayWaitsOutRttJitter )
{
    NetConnection sender;
    NetConnection receiver;
    const auto    sendTo = []( NetConnection& from, NetConnection& to, MonotonicNanoseconds sendTime, MonotonicNanoseconds receiveTime, bool bDeliver )
    {
        BitWriter packet;
        from.writePacket( sendTime, packet, 300 );
        if ( bDeliver == false )
            return;
        BitReader reader( packet.getBytes().data(), packet.getByteCount() );
        (void)to.readPacket( receiveTime, reader ); // 결과는 아래 단언이 본다
    };
    MonotonicNanoseconds time = kStart;
    for ( int32 round = 0; round < 40; ++round )
    {
        time += Duration::fromSeconds( 1 );
        const Duration oneWay = round % 2 == 0 ? Duration::fromMilliseconds( 100 ) : Duration::fromMilliseconds( 300 ); // 왕복 0.2 · 0.6 초
        sendTo( sender, receiver, time, time + oneWay, true );
        sendTo( receiver, sender, time + oneWay, time + oneWay * 2, true );
    }
    SW_REQUIRE_TRUE( sender.getStats()._rttVariance > 0.1f );

    time += Duration::fromSeconds( 2 );
    const vector<uint8> message = NetTestUtil::makeMessage( 99, 8 );
    SW_REQUIRE_TRUE( sender.sendMessage( NetChannelType::ReliableOrdered, message.data(), static_cast<int32>( message.size() ) ) );
    sendTo( sender, receiver, time, time, false ); // 잃었다
    const uint64 resentBefore = sender.getStats()._resentMessageCount;
    sendTo( sender, receiver, time + Duration::fromMilliseconds( 700 ), time + Duration::fromMilliseconds( 700 ), false ); // 평균 RTT(0.4) + 50 ms 는 지났지만 흔들림 안이다
    SW_EXPECT_EQUAL( resentBefore, sender.getStats()._resentMessageCount );
    sendTo( sender, receiver, time + Duration::fromSeconds( 2 ), time + Duration::fromSeconds( 2 ), false ); // 시한(약 1.2 초)이 지났다
    SW_EXPECT_EQUAL( resentBefore + 1, sender.getStats()._resentMessageCount );
}

SW_TEST_FILE_END()
