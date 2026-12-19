// StreamConnectionState · StreamConnectionTable — IOCP · epoll 이 함께 쓰는 연결 상태 전이(우아한 종료 단계, 닫기 요청 결정, 시한, 세대)와 슬롯 표.
#include "pch.h"

#include "Core/Concurrency/ScopedLock.h"
#include "Core/Concurrency/mutex.h"

#include "Foundation/Network/Transport/StreamConnectionState.h"
#include "Foundation/Network/Transport/StreamConnectionTable.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestStreamConnectionState )

using namespace sw;

namespace
{
    /** @brief 플랫폼 몫 없이 상태만 여는 시험용 연결입니다(소켓을 닫은 척은 `markClosedLocked`). */
    class StateOnlyConnection final : public StreamConnectionState
    {
    public:
        void             open( StreamConnectionPhase phase ) { openStateLocked( NetAddress{}, phase, StreamTransportDesc{} ); }
        void             closeSocket( StreamCloseReason reason ) { markClosedLocked( reason ); }
        StreamSendQueue& getSendQueue() { return _sendQueue; }
    };
} // namespace

/** @brief [StreamConnectionStateTest] 상대 FIN 뒤 큐가 비면 이쪽 FIN 을 한 번 보내고, 그다음 닫을 차례가 된다 */
SW_TEST_CASE( StreamConnectionStateTest, RemoteFinishDrainsToGracefulClose )
{
    StateOnlyConnection connection;
    connection.open( StreamConnectionPhase::Open );
    SW_EXPECT_TRUE( connection.takeSendFlushedStepLocked() == StreamConnectionState::SendFlushedStep::None ); // 열린 연결은 종료 단계가 없다

    connection.markRemoteFinishedLocked( Duration::zero() );
    SW_EXPECT_TRUE( connection.getPhaseLocked() == StreamConnectionPhase::Closing );
    SW_EXPECT_FALSE( connection.canReceiveLocked() );
    SW_EXPECT_TRUE( connection.takeSendFlushedStepLocked() == StreamConnectionState::SendFlushedStep::ShutdownSend );
    SW_EXPECT_TRUE( connection.takeSendFlushedStepLocked() == StreamConnectionState::SendFlushedStep::CloseGraceful );
}

/** @brief [StreamConnectionStateTest] 이쪽이 먼저 닫으면 FIN 을 보낸 뒤 상대 FIN 을 기다린다 — 큐가 남아 있으면 단계가 없다 */
SW_TEST_CASE( StreamConnectionStateTest, LocalCloseWaitsForRemoteFinish )
{
    StateOnlyConnection connection;
    connection.open( StreamConnectionPhase::Open );
    const StreamConnectionHandle handle = connection.makeHandle( 0 );
    const uint8                  arrByte[4]{ 1, 2, 3, 4 };
    SW_REQUIRE_TRUE( connection.getSendQueue().append( arrByte, 4 ) != StreamSendResult::QueueFull );

    SW_EXPECT_TRUE( connection.requestCloseLocked( handle, StreamCloseMode::Graceful, Duration::zero() ) == StreamConnectionState::CloseRequest::Graceful );
    SW_EXPECT_TRUE( connection.takeSendFlushedStepLocked() == StreamConnectionState::SendFlushedStep::None ); // 큐가 아직 있다
    (void)connection.getSendQueue().consume( 4 );                                                             // 보냈다(쓰기 가능 알림 여부는 이 테스트의 대상이 아니다)
    SW_EXPECT_TRUE( connection.takeSendFlushedStepLocked() == StreamConnectionState::SendFlushedStep::ShutdownSend );
    SW_EXPECT_TRUE( connection.takeSendFlushedStepLocked() == StreamConnectionState::SendFlushedStep::None ); // 상대 FIN 을 기다린다
    SW_EXPECT_TRUE( connection.requestCloseLocked( handle, StreamCloseMode::Graceful, Duration::zero() ) == StreamConnectionState::CloseRequest::Ignore );
    SW_EXPECT_FALSE( connection.setReceivePausedLocked( handle, true ) ); // 종료는 상대 FIN 을 읽어야 끝난다
}

/** @brief [StreamConnectionStateTest] 연결 중인 연결의 닫기 요청은 끊기이고, 연결 시한을 넘으면 연결 실패로 닫는다 */
SW_TEST_CASE( StreamConnectionStateTest, ConnectingClosesAbortivelyAndExpires )
{
    StateOnlyConnection connection;
    connection.open( StreamConnectionPhase::Connecting );
    const StreamConnectionHandle handle = connection.makeHandle( 0 );
    SW_EXPECT_TRUE( connection.canQueueSendLocked( handle ) );
    SW_EXPECT_TRUE( connection.requestCloseLocked( handle, StreamCloseMode::Graceful, Duration::zero() ) == StreamConnectionState::CloseRequest::Abort );

    const optional<StreamCloseReason> expired = connection.findExpiredCloseLocked( MonotonicNanoseconds{ std::numeric_limits<int64>::max() }, Duration::zero() );
    SW_REQUIRE_TRUE( expired.has_value() );
    SW_EXPECT_TRUE( *expired == StreamCloseReason::ConnectFailed );
    SW_EXPECT_TRUE( connection.markConnectedLocked() );
    SW_EXPECT_FALSE( connection.findExpiredCloseLocked( MonotonicNanoseconds{ std::numeric_limits<int64>::max() }, Duration::zero() ).has_value() ); // 받기 쉼 시한 0 은 끈다
}

/** @brief [StreamConnectionStateTest] 닫힘은 한 번만 정리 상태로 가고, 비우면 세대가 올라 옛 핸들이 슬롯을 가리키지 않는다 */
SW_TEST_CASE( StreamConnectionStateTest, RetireOnceAndFreeAdvancesGeneration )
{
    StateOnlyConnection connection;
    connection.open( StreamConnectionPhase::Open );
    const StreamConnectionHandle handle = connection.makeHandle( 3 );
    connection.closeSocket( StreamCloseReason::Reset );
    connection.closeSocket( StreamCloseReason::IdleTimeout ); // 처음 정한 사유를 지킨다

    StreamConnectionHandle retired{};
    StreamCloseReason      reason = StreamCloseReason::None;
    SW_REQUIRE_TRUE( connection.takeRetireLocked( 3, retired, reason ) );
    SW_EXPECT_TRUE( reason == StreamCloseReason::Reset );
    SW_EXPECT_TRUE( retired == handle );
    SW_EXPECT_FALSE( connection.isLiveLocked( handle ) );
    SW_EXPECT_FALSE( connection.takeRetireLocked( 3, retired, reason ) );

    connection.freeLocked();
    SW_EXPECT_FALSE( connection.isCurrentGenerationLocked( handle ) );
}

/** @brief [StreamConnectionStateTest] 슬롯 표 — 연 슬롯은 핸들로 잠금 없이 찾고, 돌려준 슬롯은 세대가 올라 옛 핸들이 살아 있지 않으며 같은 번호로 다시 열린다 */
SW_TEST_CASE( StreamConnectionStateTest, TableReusesSlotWithNewGeneration )
{
    StreamConnectionTable<StateOnlyConnection> table;
    StreamConnectionHandle                     first{};
    StateOnlyConnection*                       pFirst = table.allocate( []( StateOnlyConnection& connection, uint32 )
    { connection.open( StreamConnectionPhase::Open ); }, first );
    SW_REQUIRE_TRUE( pFirst != nullptr );
    StreamConnectionHandle second{};
    SW_REQUIRE_TRUE( table.allocate( []( StateOnlyConnection& connection, uint32 )
    { connection.open( StreamConnectionPhase::Connecting ); }, second ) != nullptr );
    SW_EXPECT_EQUAL( 2, table.getOpenCount() );
    SW_EXPECT_TRUE( table.find( first ) == pFirst );
    SW_EXPECT_TRUE( table.find( StreamConnectionHandle{} ) == nullptr );

    {
        ScopedLock<mutex> lock{ pFirst->getMutex() };
        pFirst->closeSocket( StreamCloseReason::Reset );
    }
    table.release( *pFirst, first.index(), []( StateOnlyConnection& freed )
    { freed.freeLocked(); } );
    SW_EXPECT_EQUAL( 1, table.getOpenCount() );
    SW_EXPECT_EQUAL( uint64{ 1 }, table.getStats()._arrTotal[StreamTransportStat::ClosedCount] );
    SW_EXPECT_FALSE( pFirst->isLiveLocked( first ) );

    StreamConnectionHandle reused{};
    SW_REQUIRE_TRUE( table.allocate( []( StateOnlyConnection& connection, uint32 )
    { connection.open( StreamConnectionPhase::Open ); }, reused ) == pFirst );
    SW_EXPECT_EQUAL( first.index(), reused.index() );
    SW_EXPECT_TRUE( reused.generation() != first.generation() );

    int32 slotCount = 0;
    table.forEachSlot( [&]( StateOnlyConnection&, uint32 )
    { ++slotCount; } );
    SW_EXPECT_EQUAL( 2, slotCount ); // 빈 칸 목록을 먼저 써 새 칸을 만들지 않았다
}

/**
 * @brief [StreamConnectionStateTest] 전송 설정 검사는 읽기 예산 · 수락 상한 밖의 칸도 본다(연결 수 · 보낼 줄 물금 · 시한)
 * @details 고치기 전에는 `_maxConnections` 0 · 물금이 뒤바뀐 설정 · 0 연결 시한을 받아 수락이 조용히 막히거나 물금 알림이 오지 않았다.
 */
SW_TEST_CASE( StreamConnectionStateTest, TransportDescValidatesEveryLimit )
{
    SW_EXPECT_TRUE( StreamTransportDesc{}.validate() );
    SW_EXPECT_LOG( "StreamTransportDesc.InvalidCounts" );
    SW_EXPECT_LOG( "StreamTransportDesc.InvalidSendQueue" );
    SW_EXPECT_LOG( "StreamTransportDesc.InvalidTimes" );
    StreamTransportDesc noConnections;
    noConnections._maxConnections = 0;
    SW_EXPECT_FALSE( noConnections.validate() );
    StreamTransportDesc swappedWatermark;
    swappedWatermark._sendLowWatermarkBytes = swappedWatermark._sendHighWatermarkBytes + 1;
    SW_EXPECT_FALSE( swappedWatermark.validate() );
    StreamTransportDesc noConnectTimeout;
    noConnectTimeout._connectTimeout = Duration::zero();
    SW_EXPECT_FALSE( noConnectTimeout.validate() );
    StreamTransportDesc idleOff;
    idleOff._idleTimeout = Duration::zero(); // 0 이 "끈다" 인 칸은 받는다
    SW_EXPECT_TRUE( idleOff.validate() );
}

SW_TEST_FILE_END()
