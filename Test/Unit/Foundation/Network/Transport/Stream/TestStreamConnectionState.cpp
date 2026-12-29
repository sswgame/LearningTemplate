// StreamConnectionState · StreamConnectionTable — IOCP · epoll 이 함께 쓰는 연결 상태 전이(우아한 종료 단계, 닫기 요청 결정, 시한, 세대)와 슬롯 표.
#include "pch.h"

#include "Core/Base/Duration.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/SecretBuffer.h"
#include "Core/Container/vector.h"
#include "Core/Time/MonotonicClock.h"
#include "Core/Time/TimePointFwd.h"

#include "Foundation/Network/Transport/Stream/StreamConnectionState.h"
#include "Foundation/Network/Transport/Stream/StreamConnectionTable.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/Transport/Stream/StreamSendQueueTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestStreamConnectionState )

using namespace sw;

namespace
{
    /** @struct StreamConnectionStateTestAccess @brief `StreamConnectionState` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct StreamConnectionStateTestAccess
    {
        static constexpr const utf8* kFindExpiredCloseLocked = "findExpiredCloseLocked";
        static constexpr const utf8* kTakeRetireLocked = "takeRetireLocked";

        static optional<StreamCloseReason> findExpiredCloseLocked( const StreamConnectionState& self, MonotonicNanoseconds now, Duration idleTimeout ) SW_REQUIRES_LOCK( const_cast<StreamConnectionState&>( self ).getMutex() ) { return test::ReflectedMethod<optional<StreamCloseReason>( MonotonicNanoseconds, Duration )>::call( self, kFindExpiredCloseLocked, now, idleTimeout ); }
        static bool                        takeRetireLocked( StreamConnectionState& self, uint32 index, StreamConnectionHandle& outHandle, StreamCloseReason& outReason ) SW_REQUIRES_LOCK( self.getMutex() ) { return test::ReflectedMethod<bool( uint32, StreamConnectionHandle&, StreamCloseReason& )>::call( self, kTakeRetireLocked, index, outHandle, outReason ); }
    };

    /** @brief 플랫폼 몫 없이 상태만 여는 시험용 연결입니다(소켓을 닫은 척은 `markClosedLocked`). */
    class StateOnlyConnection final : public StreamConnectionState
    {
    public:
        void             open( StreamConnectionPhase phase ) SW_REQUIRES_LOCK( _mutex ) { openStateLocked( NetAddress{}, phase, StreamTransportDesc{} ); }
        void             open( StreamConnectionPhase phase, const StreamTransportDesc& settings ) SW_REQUIRES_LOCK( _mutex ) { openStateLocked( NetAddress{}, phase, settings ); }
        void             closeSocket( StreamCloseReason reason ) SW_REQUIRES_LOCK( _mutex ) { markClosedLocked( reason ); }
        StreamSendQueue& getSendQueue() { return _sendQueue; }
    };

    /** @brief 받은 연결 하나를 @p table 에 엽니다. 상한에 걸려 받지 않았으면 nullptr 입니다. */
    StateOnlyConnection* acceptInto( StreamConnectionTable<StateOnlyConnection>& table, const NetAddress& remote, const StreamTransportDesc& settings )
    {
        StreamConnectionHandle handle{};
        return table.allocateAccepted( remote, settings, []( StateOnlyConnection& connection, uint32 ) SW_REQUIRES_LOCK( connection.getMutex() )
        { connection.open( StreamConnectionPhase::Open ); }, handle );
    }
} // namespace

/** @brief [StreamConnectionStateTest] 상대 FIN 뒤 큐가 비면 이쪽 FIN 을 한 번 보내고, 그다음 닫을 차례가 된다 */
SW_TEST_CASE( StreamConnectionStateTest, RemoteFinishDrainsToGracefulClose )
{
    StateOnlyConnection connection;
    scoped_lock<mutex>   lock{ connection.getMutex() }; // `…Locked` 를 부르는 동안 쥔다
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
    scoped_lock<mutex>   lock{ connection.getMutex() }; // `…Locked` 를 부르는 동안 쥔다
    connection.open( StreamConnectionPhase::Open );
    const StreamConnectionHandle handle = connection.makeHandle( 0 );
    const uint8                  arrByte[4]{ 1, 2, 3, 4 };
    SW_REQUIRE_TRUE( connection.getSendQueue().append( arrByte, 4 ) != StreamSendResult::QueueFull );

    SW_EXPECT_TRUE( connection.requestCloseLocked( handle, StreamCloseMode::Graceful, Duration::zero() ) == StreamCloseMode::Graceful );
    SW_EXPECT_TRUE( connection.takeSendFlushedStepLocked() == StreamConnectionState::SendFlushedStep::None ); // 큐가 아직 있다
    (void)connection.getSendQueue().consume( 4 );                                                             // 보냈다(쓰기 가능 알림 여부는 이 테스트의 대상이 아니다)
    SW_EXPECT_TRUE( connection.takeSendFlushedStepLocked() == StreamConnectionState::SendFlushedStep::ShutdownSend );
    SW_EXPECT_TRUE( connection.takeSendFlushedStepLocked() == StreamConnectionState::SendFlushedStep::None ); // 상대 FIN 을 기다린다
    SW_EXPECT_TRUE( connection.requestCloseLocked( handle, StreamCloseMode::Graceful, Duration::zero() ) == nullopt );
    SW_EXPECT_FALSE( connection.setReceivePausedLocked( handle, true ) ); // 종료는 상대 FIN 을 읽어야 끝난다
}

/** @brief [StreamConnectionStateTest] 연결 중인 연결의 닫기 요청은 끊기이고, 연결 시한을 넘으면 연결 실패로 닫는다 */
SW_TEST_CASE( StreamConnectionStateTest, ConnectingClosesAbortivelyAndExpires )
{
    StateOnlyConnection connection;
    scoped_lock<mutex>   lock{ connection.getMutex() }; // `…Locked` 를 부르는 동안 쥔다
    connection.open( StreamConnectionPhase::Connecting );
    const StreamConnectionHandle handle = connection.makeHandle( 0 );
    SW_EXPECT_TRUE( connection.canQueueSendLocked( handle ) );
    SW_EXPECT_TRUE( connection.requestCloseLocked( handle, StreamCloseMode::Graceful, Duration::zero() ) == StreamCloseMode::Abort );

    const optional<StreamCloseReason> expired = StreamConnectionStateTestAccess::findExpiredCloseLocked( connection, MonotonicNanoseconds{ std::numeric_limits<int64>::max() }, Duration::zero() );
    SW_REQUIRE_TRUE( expired.has_value() );
    SW_EXPECT_TRUE( *expired == StreamCloseReason::ConnectFailed );
    SW_EXPECT_TRUE( connection.markConnectedLocked() );
    SW_EXPECT_FALSE( StreamConnectionStateTestAccess::findExpiredCloseLocked( connection, MonotonicNanoseconds{ std::numeric_limits<int64>::max() }, Duration::zero() ).has_value() ); // 받기 쉼 시한 0 은 끈다
}

/** @brief [StreamConnectionStateTest] 닫힘은 한 번만 정리 상태로 가고, 비우면 세대가 올라 옛 핸들이 슬롯을 가리키지 않는다 */
SW_TEST_CASE( StreamConnectionStateTest, RetireOnceAndFreeAdvancesGeneration )
{
    StateOnlyConnection connection;
    scoped_lock<mutex>   lock{ connection.getMutex() }; // `…Locked` 를 부르는 동안 쥔다
    connection.open( StreamConnectionPhase::Open );
    const StreamConnectionHandle handle = connection.makeHandle( 3 );
    connection.closeSocket( StreamCloseReason::Reset );
    connection.closeSocket( StreamCloseReason::IdleTimeout ); // 처음 정한 사유를 지킨다

    StreamConnectionHandle retired{};
    StreamCloseReason      reason = StreamCloseReason::None;
    SW_REQUIRE_TRUE( StreamConnectionStateTestAccess::takeRetireLocked( connection, 3, retired, reason ) );
    SW_EXPECT_TRUE( reason == StreamCloseReason::Reset );
    SW_EXPECT_TRUE( retired == handle );
    SW_EXPECT_FALSE( connection.isLiveLocked( handle ) );
    SW_EXPECT_FALSE( StreamConnectionStateTestAccess::takeRetireLocked( connection, 3, retired, reason ) );

    connection.freeLocked();
    SW_EXPECT_FALSE( connection.isCurrentGenerationLocked( handle ) );
}

/** @brief [StreamConnectionStateTest] 슬롯 표 — 연 슬롯은 핸들로 잠금 없이 찾고, 돌려준 슬롯은 세대가 올라 옛 핸들이 살아 있지 않으며 같은 번호로 다시 열린다 */
SW_TEST_CASE( StreamConnectionStateTest, TableReusesSlotWithNewGeneration )
{
    StreamConnectionTable<StateOnlyConnection> table;
    StreamConnectionHandle                     first{};
    StateOnlyConnection*                       pFirst = table.allocate( []( StateOnlyConnection& connection, uint32 ) SW_REQUIRES_LOCK( connection.getMutex() )
    { connection.open( StreamConnectionPhase::Open ); }, first );
    SW_REQUIRE_TRUE( pFirst != nullptr );
    StreamConnectionHandle second{};
    SW_REQUIRE_TRUE( table.allocate( []( StateOnlyConnection& connection, uint32 ) SW_REQUIRES_LOCK( connection.getMutex() )
    { connection.open( StreamConnectionPhase::Connecting ); }, second ) != nullptr );
    SW_EXPECT_EQUAL( 2, table.getOpenCount() );
    SW_EXPECT_TRUE( table.find( first ) == pFirst );
    SW_EXPECT_TRUE( table.find( StreamConnectionHandle{} ) == nullptr );

    {
        scoped_lock<mutex> lock{ pFirst->getMutex() };
        pFirst->closeSocket( StreamCloseReason::Reset );
    }
    table.release( *pFirst, first.index(), []( StateOnlyConnection& freed ) SW_REQUIRES_LOCK( freed.getMutex() )
    { freed.freeLocked(); } );
    SW_EXPECT_EQUAL( 1, table.getOpenCount() );
    SW_EXPECT_EQUAL( uint64{ 1 }, table.getStats()._arrTotal[StreamTransportStat::ClosedCount] );
    {
        scoped_lock<mutex> lock{ pFirst->getMutex() };
        SW_EXPECT_FALSE( pFirst->isLiveLocked( first ) );
    }

    StreamConnectionHandle reused{};
    SW_REQUIRE_TRUE( table.allocate( []( StateOnlyConnection& connection, uint32 ) SW_REQUIRES_LOCK( connection.getMutex() )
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

/** @brief [StreamConnectionStateTest] 보내기 멈춤 시한은 0(끈다)은 받고 음수는 거절한다 */
SW_TEST_CASE( StreamConnectionStateTest, TransportDescRejectsANegativeSendStallTimeout )
{
    SW_EXPECT_LOG( "StreamTransportDesc.InvalidTimes" );
    StreamTransportDesc stallOff;
    stallOff._sendStallTimeout = Duration::zero();
    SW_EXPECT_TRUE( stallOff.validate() );
    StreamTransportDesc negativeStall;
    negativeStall._sendStallTimeout = Duration::fromSeconds( -1 );
    SW_EXPECT_FALSE( negativeStall.validate() );
}

/**
 * @brief [StreamConnectionStateTest] 느린 상대 — 보낼 줄이 남은 열린 연결이 멈춤 시한 동안 한 바이트도 내보내지 못하면 SendStalled 로 닫을 차례가 되고, 바이트가 나가면 다시 잰다
 * @details 고치기 전에는 받는 바이트만 보는 쉼 시한뿐이라, 읽지 않고 보내기만 하는 상대의 보낼 줄이 상한 아래에서 끝없이 남았다(이 케이스의 첫 `SendStalled` 단언이 진다).
 *          기준 시각을 100 초 앞으로 되돌려 멈춘 줄을 만든다 — 벽시계를 기다리지 않는다.
 */
SW_TEST_CASE( StreamConnectionStateTest, SendStallExpiresWhileQueuedBytesMakeNoProgress )
{
    constexpr Duration  kLongAgo = Duration::fromSeconds( 100 );
    StreamTransportDesc settings;
    settings._idleTimeout      = Duration::zero(); // 받기 쉼은 끈다 — 보내기 멈춤만 본다
    settings._sendStallTimeout = Duration::fromSeconds( 30 );
    StateOnlyConnection connection;
    scoped_lock<mutex>   lock{ connection.getMutex() }; // `…Locked` 를 부르는 동안 쥔다
    connection.open( StreamConnectionPhase::Open, settings );
    StreamSendQueue& queue = connection.getSendQueue();
    const uint8      arrByte[8]{};

    // 빈 줄은 얼마나 오래 조용해도 멈춘 것이 아니다
    queue.restartStallClock( MonotonicClock::now() - kLongAgo );
    SW_EXPECT_FALSE( StreamConnectionStateTestAccess::findExpiredCloseLocked( connection, MonotonicClock::now(), Duration::zero() ).has_value() );

    SW_REQUIRE_TRUE( queue.append( arrByte, 8 ) == StreamSendResult::Queued );
    SW_EXPECT_FALSE( StreamConnectionStateTestAccess::findExpiredCloseLocked( connection, MonotonicClock::now(), Duration::zero() ).has_value() ); // 방금 쌓았다 — 빈 줄에 쌓은 때부터 잰다
    queue.restartStallClock( MonotonicClock::now() - kLongAgo );
    const optional<StreamCloseReason> stalled = StreamConnectionStateTestAccess::findExpiredCloseLocked( connection, MonotonicClock::now(), Duration::zero() );
    SW_REQUIRE_TRUE( stalled.has_value() );
    SW_EXPECT_TRUE( *stalled == StreamCloseReason::SendStalled );

    (void)queue.consume( 1 ); // 한 바이트라도 나갔다 — 느리지만 받는 상대는 끊지 않는다
    SW_EXPECT_FALSE( StreamConnectionStateTestAccess::findExpiredCloseLocked( connection, MonotonicClock::now(), Duration::zero() ).has_value() );

    // 시한 0 은 끈다 — 같은 멈춘 줄이어도 닫지 않는다
    settings._sendStallTimeout = Duration::zero();
    StateOnlyConnection untimed;
    scoped_lock<mutex>   untimedLock{ untimed.getMutex() };
    untimed.open( StreamConnectionPhase::Open, settings );
    SW_REQUIRE_TRUE( untimed.getSendQueue().append( arrByte, 8 ) == StreamSendResult::Queued );
    untimed.getSendQueue().restartStallClock( MonotonicClock::now() - kLongAgo );
    SW_EXPECT_FALSE( StreamConnectionStateTestAccess::findExpiredCloseLocked( untimed, MonotonicClock::now(), Duration::zero() ).has_value() );
}

/** @brief [StreamConnectionStateTest] 연결 중에 쌓은 바이트는 열린 때부터 멈춤을 잰다 — 연결이 오래 걸렸어도 열리자마자 끊지 않는다 */
SW_TEST_CASE( StreamConnectionStateTest, SendStallClockRestartsWhenAConnectingStreamOpens )
{
    StreamTransportDesc settings;
    settings._idleTimeout      = Duration::zero();
    settings._sendStallTimeout = Duration::fromSeconds( 30 );
    StateOnlyConnection connection;
    scoped_lock<mutex>   lock{ connection.getMutex() }; // `…Locked` 를 부르는 동안 쥔다
    connection.open( StreamConnectionPhase::Connecting, settings );
    const uint8 arrByte[4]{ 1, 2, 3, 4 };
    SW_REQUIRE_TRUE( connection.getSendQueue().append( arrByte, 4 ) == StreamSendResult::Queued );
    connection.getSendQueue().restartStallClock( MonotonicClock::now() - Duration::fromSeconds( 100 ) );
    SW_REQUIRE_TRUE( connection.markConnectedLocked() );
    SW_EXPECT_FALSE( StreamConnectionStateTestAccess::findExpiredCloseLocked( connection, MonotonicClock::now(), Duration::zero() ).has_value() );
}

/**
 * @brief [StreamConnectionStateTest] 다 보낸 덩이는 줄이 도는 동안만 들고, 주기 점검 두 번에 걸쳐 빈 줄이면 놓는다. 놓은 뒤에도 다시 쌓고 꺼낼 수 있다
 * @details 고치기 전에는 한 번이라도 보낸 연결(닫힌 슬롯 포함)이 64 KB 덩이를 영영 들었다 — 마지막 점검 뒤의 덩이 수가 1 이었다.
 */
SW_TEST_CASE( StreamConnectionStateTest, IdleSendQueueReleasesSpareChunksOnTheSecondSweep )
{
    StateOnlyConnection connection;
    scoped_lock<mutex>   lock{ connection.getMutex() }; // `…Locked` 를 부르는 동안 쥔다
    connection.open( StreamConnectionPhase::Open );
    StreamSendQueue& queue = connection.getSendQueue();
    const uint8      arrByte[16]{};
    int32            closeCount      = 0;
    const auto       sweepConnection = [&closeCount]( StateOnlyConnection& target ) SW_REQUIRES_LOCK( target.getMutex() )
    {
        if ( target.sweepLocked( MonotonicClock::now(), Duration::zero() ).has_value() )
            ++closeCount;
    };

    SW_REQUIRE_TRUE( queue.append( arrByte, 16 ) == StreamSendResult::Queued );
    sweepConnection( connection ); // 줄이 돈다 — 놓지 않는다
    (void)queue.consume( 16 );
    SW_EXPECT_EQUAL( 1, StreamSendQueueTestAccess::getSpareChunkCount( queue ) ); // 다 보낸 덩이를 돌려놓았다

    sweepConnection( connection ); // 빈 줄을 처음 본 점검 — 곧 다시 보낼 수 있어 아직 든다
    SW_EXPECT_EQUAL( 1, StreamSendQueueTestAccess::getSpareChunkCount( queue ) );
    SW_REQUIRE_TRUE( queue.append( arrByte, 16 ) == StreamSendResult::Queued ); // 그 사이 다시 보냈다 — 든 덩이를 쓴다
    SW_EXPECT_EQUAL( 0, StreamSendQueueTestAccess::getSpareChunkCount( queue ) );
    (void)queue.consume( 16 );

    sweepConnection( connection ); // 다시 보낸 뒤 처음 본 빈 줄
    SW_EXPECT_EQUAL( 1, StreamSendQueueTestAccess::getSpareChunkCount( queue ) );
    sweepConnection( connection ); // 두 번째 — 내내 비어 있었다
    SW_EXPECT_EQUAL( 0, StreamSendQueueTestAccess::getSpareChunkCount( queue ) );
    SW_EXPECT_EQUAL( 0, closeCount ); // 시한을 넘지 않았다

    SW_REQUIRE_TRUE( queue.append( arrByte, 16 ) == StreamSendResult::Queued );
    StreamSendSpan span{};
    SW_REQUIRE_EQUAL( 1, queue.collectSpans( &span, 1, 16 ) );
    SW_EXPECT_EQUAL( 16, span._size );
}

/**
 * @brief [StreamConnectionStateTest] 연결이 다시 쓰는 버퍼는 쓴 뒤에 지우되, 작은 블록은 그대로 다시 쓰고 상한(64 KiB)을 넘은 블록은 놓는다
 * @details 프레임 엔드포인트의 보낼 프레임 · 압축 · 복호 버퍼와 WebSocket 장식자의 보내기 버퍼가 이 함수 하나를 쓴다. 고치기 전의 엔드포인트는 지우기만 해서
 *          큰 메시지 한 번의 용량을 연결이 닫힐 때까지 쥐었다(연결 수 × 가장 큰 메시지).
 */
SW_TEST_CASE( StreamConnectionStateTest, ScratchKeepsASmallBlockAndReleasesALargeOne )
{
    SecretBuffer        scratch;
    const vector<uint8> small( 1000, uint8{ 1 } );
    scratch.append( small.data(), small.size() );
    const size_t smallCapacity = scratch.capacity();
    StreamLimit::releaseScratch( scratch );
    SW_EXPECT_TRUE( scratch.empty() );
    SW_EXPECT_EQUAL( smallCapacity, scratch.capacity() ); // 다음 메시지가 그대로 쓴다

    const vector<uint8> large( static_cast<size_t>( StreamLimit::kMaxRetainedScratchBytes ) + 1, uint8{ 2 } );
    scratch.append( large.data(), large.size() );
    SW_EXPECT_TRUE( scratch.capacity() > static_cast<size_t>( StreamLimit::kMaxRetainedScratchBytes ) );
    StreamLimit::releaseScratch( scratch );
    SW_EXPECT_TRUE( scratch.empty() );
    SW_EXPECT_EQUAL( size_t( 0 ), scratch.capacity() ); // 블록을 놓았다

    // 지울 것이 없는 암호문 버퍼도 같은 상한이다
    vector<uint8> smallCipher( 100, uint8{ 3 } );
    const size_t  smallCipherCapacity = smallCipher.capacity();
    StreamLimit::releaseScratch( smallCipher );
    SW_EXPECT_TRUE( smallCipher.empty() );
    SW_EXPECT_EQUAL( smallCipherCapacity, smallCipher.capacity() );
    vector<uint8> largeCipher( static_cast<size_t>( StreamLimit::kMaxRetainedScratchBytes ) + 1, uint8{ 4 } );
    StreamLimit::releaseScratch( largeCipher );
    SW_EXPECT_TRUE( largeCipher.empty() );
    SW_EXPECT_EQUAL( size_t( 0 ), largeCipher.capacity() );

    // 받은 줄은 상한을 따로 준다 — 목록은 원소 수가 아니라 바이트로 잰다
    constexpr size_t kRetainedBytes = 1024;
    vector<uint64>   listEvent( kRetainedBytes / sizeof( uint64 ), uint64{ 5 } );
    StreamLimit::releaseScratch( listEvent, kRetainedBytes );
    SW_EXPECT_TRUE( listEvent.empty() );
    SW_EXPECT_TRUE( listEvent.capacity() > 0 ); // 상한과 같으면 그대로 쥔다
    listEvent.assign( kRetainedBytes, uint64{ 6 } );
    StreamLimit::releaseScratch( listEvent, kRetainedBytes );
    SW_EXPECT_EQUAL( size_t( 0 ), listEvent.capacity() );
    scratch.append( small.data(), small.size() );
    StreamLimit::releaseScratch( scratch, small.size() - 1 );
    SW_EXPECT_EQUAL( size_t( 0 ), scratch.capacity() );
}

/**
 * @brief [StreamConnectionStateTest] 과부하 — 슬롯 표는 연결 상한 · 주소당 상한을 넘는 수락을 열지 않고 까닭마다 센다. 연결 상한이 먼저다
 * @details 고치기 전에는 받지 않은 수락이 로그도 통계도 없이 닫혀, 서버가 찼는지 한 주소가 몰아 붙는지 운영 지표로 볼 수 없었다.
 */
SW_TEST_CASE( StreamConnectionStateTest, TableCountsRefusedAcceptsByCause )
{
    constexpr NetAddress kFirst  = NetAddress::make( 203, 0, 113, 7, 40000 );
    constexpr NetAddress kSecond = NetAddress::make( 198, 51, 100, 9, 40000 );
    constexpr NetAddress kThird  = NetAddress::make( 192, 0, 2, 1, 40000 );
    StreamTransportDesc  settings;
    settings._maxConnections          = 2;
    settings._maxConnectionsPerRemote = 1;
    StreamConnectionTable<StateOnlyConnection> table;
    SW_REQUIRE_TRUE( acceptInto( table, kFirst, settings ) != nullptr );
    SW_EXPECT_TRUE( acceptInto( table, kFirst, settings ) == nullptr ); // 같은 주소의 둘째 — 주소당 상한
    SW_REQUIRE_TRUE( acceptInto( table, kSecond, settings ) != nullptr );
    SW_EXPECT_TRUE( acceptInto( table, kThird, settings ) == nullptr ); // 연결 상한
    SW_EXPECT_TRUE( acceptInto( table, kFirst, settings ) == nullptr ); // 연결 상한이 먼저다 — 주소당으로 세지 않는다

    const StreamTransportStats stats = table.getStats();
    SW_EXPECT_EQUAL( uint64{ 1 }, stats._arrTotal[StreamTransportStat::RejectedPerRemoteCount] );
    SW_EXPECT_EQUAL( uint64{ 2 }, stats._arrTotal[StreamTransportStat::RejectedAtCapacityCount] );
    SW_EXPECT_EQUAL( 2, stats._openCount );
}

SW_TEST_FILE_END()
