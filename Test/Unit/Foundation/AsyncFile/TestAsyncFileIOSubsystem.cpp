/**
 * @file TestAsyncFileIOSubsystem.cpp
 * @brief 비동기 파일 읽기 — 전체 · 구간 읽기, 없는 파일 · 끝을 넘는 구간, 우선순위 순서, 취소, 내린 뒤 요청, 백엔드가 죽은 뒤 요청, future, 태스크 워커 완료, 요청별 대기 · 여러 스레드 대기.
 * @details 같은 테스트를 이 플랫폼의 기본 백엔드(Windows IOCP · 리눅스 io_uring — 없으면 스레드 풀)와 스레드 풀 백엔드로 각각 돌린다.
 *          순서 테스트는 "동시 진행 1 개" 로 백엔드를 막아 두고(첫 요청의 완료 콜백이 IO 스레드에서 기다린다) 그동안 쌓인 요청이 어떤 순서로
 *          나오는지 본다 — 시간에 기대지 않는다.
 */
#include "pch.h"

#include "Core/Concurrency/ScopedLock.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/File/FileUtil.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/IClock.h"
#include "Core/Time/MonotonicClock.h"

#include "Foundation/AsyncFile/AsyncFileIOSubsystem.h"
#include "Foundation/AsyncFile/IAsyncFileIOBackend.h"
#include "Foundation/Reflection/EnumNameCache.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Framework/ThreadTestAccess.h"
#include "Unit/Foundation/AsyncFile/AsyncFileIOSubsystemTestAccess.h"

SW_TEST_FILE_BEGIN( TestAsyncFileIOSubsystem )

namespace
{
    /** @brief 테스트 파일 크기 — IOCP 가 한 번에 끝내지 못할 만큼 크지는 않지만 구간 테스트가 의미 있는 크기. */
    constexpr uint32 kFileBytes = 256 * 1024;

    /** @brief 끝날 읽기를 기다리는 상한입니다. 넘으면 걸린 것으로 본다. */
    constexpr sw::Duration kReadWaitLimit = sw::Duration::fromSeconds( 10 );

    /** @brief 위치 @p offset 의 바이트 값입니다(어느 구간을 읽었는지 내용으로 가린다). */
    uint8 expectedByteAt( uint64 offset )
    {
        return static_cast<uint8>( ( offset * 31 + ( offset >> 8 ) ) & 0xFF );
    }

    /** @brief 알려진 내용의 테스트 파일을 쓰고 경로를 돌려줍니다. */
    sw::string writeTestFile( const utf8* pName, uint32 byteCount = kFileBytes )
    {
        sw::vector<uint8> bytes( byteCount );
        for ( uint32 offset = 0; offset < byteCount; ++offset )
        {
            bytes[offset] = expectedByteAt( offset );
        }
        sw::AbsolutePath path = sw::test::TestRunner::makeScratchPath( pName );
        if ( sw::FileUtil::writeFile( path, bytes.data(), bytes.size() ).has_value() == false )
            path = {};
        return path.str();
    }

    /** @brief @p bytes 가 파일의 [@p offset, @p offset + size) 구간과 같으면 true. */
    bool matchesFileRange( const sw::vector<uint8>& bytes, uint64 offset )
    {
        for ( size_t index = 0; index < bytes.size(); ++index )
        {
            if ( bytes[index] != expectedByteAt( offset + index ) )
                return false;
        }
        return true;
    }

    /** @brief 테스트마다 도는 두 백엔드입니다. */
    const sw::AsyncIOBackendType kArrBackendType[] = { sw::AsyncIOBackendType::Auto, sw::AsyncIOBackendType::ThreadPool };

    /** @brief 동시 진행 1 개 · 스레드 하나인 매니저를 시작합니다(순서 테스트용). */
    bool startSerialIO( sw::AsyncFileIOSubsystem& io, sw::AsyncIOBackendType type )
    {
        sw::AsyncFileIODesc settings{};
        settings._backendType           = type;
        settings._maxInFlightCount      = 1;
        settings._threadPoolThreadCount = 1;
        return sw::AsyncFileIOSubsystemTestAccess::initialize( io, settings );
    }

    /**
     * @struct IOLatch
     * @brief 첫 요청의 완료 콜백을 IO 스레드에서 붙잡아 백엔드를 막는 문입니다. 문이 닫힌 동안 들어온 요청은 큐에서 기다린다.
     */
    struct IOLatch
    {
        sw::atomic<bool> _bEntered{ SW_FALSE };
        sw::atomic<bool> _bOpen{ false };

        /** @brief IO 스레드가 콜백에 들어왔음을 알리고 문이 열릴 때까지 기다립니다. */
        void holdInCallback()
        {
            _bEntered.store( true );
            (void)sw::test::TestRunner::waitUntil( [this]() { return _bOpen.load(); } );
        }

        /** @brief IO 스레드가 콜백에 들어올 때까지 기다립니다. */
        bool waitUntilHeld() const
        {
            return sw::test::TestRunner::waitUntil( [this]() { return _bEntered.load(); } );
        }
    };

    /** @brief 완료 순서를 적는 곳입니다(IO 스레드가 쓴다). */
    struct CompletionLog
    {
        sw::mutex         _mutex;
        sw::vector<int32> _listTag;

        void add( int32 tag )
        {
            sw::ScopedLock<sw::mutex> lock{ _mutex };
            _listTag.push_back( tag );
        }
    };
} // namespace

/**
 * @brief [AsyncFileIOTest] 파일 전체와 중간 구간을 정확히 읽는다(두 백엔드)
 */
SW_TEST_CASE( AsyncFileIOTest, ReadsWholeFileAndPartialRange )
{
    const sw::string path = writeTestFile( "whole.bin" );
    SW_REQUIRE_FALSE( path.empty() );

    for ( const sw::AsyncIOBackendType type : kArrBackendType )
    {
        sw::AsyncFileIOSubsystem io;
        sw::AsyncFileIODesc      settings{};
        settings._backendType = type;
        SW_REQUIRE_TRUE( sw::AsyncFileIOSubsystemTestAccess::initialize( io, settings ) );

        sw::AsyncReadResult wholeResult{};
        sw::AsyncReadHandle whole = io.read( sw::FileUtil::toDiskPath( path ), sw::ByteRange::whole(), sw::Priority::Normal, SW_DELEGATE_LAMBDA( sw::AsyncReadCompleteDelegate, [&wholeResult]( sw::AsyncReadResult& result )
        {
            wholeResult = std::move( result );
        } ) );
        sw::AsyncReadResult rangeResult{};
        sw::AsyncReadHandle range = io.read( sw::FileUtil::toDiskPath( path ), sw::ByteRange{ 1000, 5000 }, sw::Priority::High, SW_DELEGATE_LAMBDA( sw::AsyncReadCompleteDelegate, [&rangeResult]( sw::AsyncReadResult& result )
        {
            rangeResult = std::move( result );
        } ) );
        // 끝에 딱 붙은 구간과 끝에서 시작하는 0 바이트 구간은 정상이다.
        sw::AsyncReadHandle tail  = io.read( sw::FileUtil::toDiskPath( path ), sw::ByteRange{ kFileBytes - 16, 16 }, sw::Priority::Low );
        sw::AsyncReadHandle empty = io.read( sw::FileUtil::toDiskPath( path ), sw::ByteRange{ kFileBytes, 0 }, sw::Priority::Low );

        SW_REQUIRE_TRUE( whole.waitFor( kReadWaitLimit ) );
        SW_REQUIRE_TRUE( range.waitFor( kReadWaitLimit ) );
        SW_REQUIRE_TRUE( tail.waitFor( kReadWaitLimit ) );
        SW_REQUIRE_TRUE( empty.waitFor( kReadWaitLimit ) );

        const utf8* pBackend = sw::EnumNameCache::getEnumName( sw::AsyncFileIOSubsystemTestAccess::getBackendType( io ) );
        SW_EXPECT_TRUE_MSG( whole.getStatus() == sw::AsyncIOStatus::Succeeded, pBackend );
        SW_EXPECT_EQUAL( wholeResult._bytes.size(), static_cast<size_t>( kFileBytes ) );
        SW_EXPECT_TRUE_MSG( matchesFileRange( wholeResult._bytes, 0 ), pBackend );

        SW_EXPECT_TRUE_MSG( range.getStatus() == sw::AsyncIOStatus::Succeeded, pBackend );
        SW_EXPECT_EQUAL( rangeResult._offset, uint64{ 1000 } );
        SW_EXPECT_EQUAL( rangeResult._bytes.size(), size_t{ 5000 } );
        SW_EXPECT_TRUE_MSG( matchesFileRange( rangeResult._bytes, 1000 ), pBackend );

        SW_EXPECT_TRUE_MSG( tail.getStatus() == sw::AsyncIOStatus::Succeeded, pBackend );
        SW_EXPECT_TRUE_MSG( empty.getStatus() == sw::AsyncIOStatus::Succeeded, pBackend );
        sw::AsyncFileIOSubsystemTestAccess::shutdown( io );
    }
}

/**
 * @brief [AsyncFileIOTest] 완료 콜백을 실을 태스크 우선순위는 Normal 까지 Low, High 부터 Normal 이다(High 줄은 렌더 · 물리 전용)
 */
SW_TEST_CASE( AsyncFileIOTest, CompletionTaskPriorityStaysOffHighQueue )
{
    SW_EXPECT_TRUE( sw::AsyncFileIOSubsystem::toTaskPriority( sw::Priority::Lowest ) == sw::Priority::Low );
    SW_EXPECT_TRUE( sw::AsyncFileIOSubsystem::toTaskPriority( sw::Priority::Normal ) == sw::Priority::Low );
    SW_EXPECT_TRUE( sw::AsyncFileIOSubsystem::toTaskPriority( sw::Priority::High ) == sw::Priority::Normal );
    SW_EXPECT_TRUE( sw::AsyncFileIOSubsystem::toTaskPriority( sw::Priority::Highest ) == sw::Priority::Normal );
}

/**
 * @brief [AsyncFileIOTest] 없는 파일은 FileNotFound, 끝을 넘는 구간은 짧게 읽지 않고 OutOfRange 다
 */
SW_TEST_CASE( AsyncFileIOTest, MissingFileAndRangePastEndFail )
{
    const sw::string       path    = writeTestFile( "short.bin", 4096 );
    const sw::AbsolutePath missing = sw::test::TestRunner::makeScratchPath( "does_not_exist.bin" );
    SW_REQUIRE_FALSE( path.empty() );

    for ( const sw::AsyncIOBackendType type : kArrBackendType )
    {
        sw::AsyncFileIOSubsystem io;
        sw::AsyncFileIODesc      settings{};
        settings._backendType = type;
        SW_REQUIRE_TRUE( sw::AsyncFileIOSubsystemTestAccess::initialize( io, settings ) );

        sw::atomic<uint32>  callbackCount{ 0 };
        sw::AsyncReadResult missingResult{};
        sw::AsyncReadHandle missingRead  = io.read( missing, sw::ByteRange::whole(), sw::Priority::Normal, SW_DELEGATE_LAMBDA( sw::AsyncReadCompleteDelegate, [&]( sw::AsyncReadResult& result )
         {
            missingResult = std::move( result );
            callbackCount.fetch_add( 1 );
        } ) );
        sw::AsyncReadHandle crossingEnd  = io.read( sw::FileUtil::toDiskPath( path ), sw::ByteRange{ 4000, 200 }, sw::Priority::Normal );
        sw::AsyncReadHandle startPastEnd = io.read( sw::FileUtil::toDiskPath( path ), sw::ByteRange{ 5000, 1 }, sw::Priority::Normal );
        sw::AsyncReadHandle emptyPath    = io.read( sw::DiskPath{}, sw::ByteRange::whole(), sw::Priority::Normal );
        // 파일보다 터무니없이 큰 구간은 버퍼를 잡기 전에 거절한다(잡으려 들면 메모리 부족으로 실패한다).
        sw::AsyncReadHandle hugeRange = io.read( sw::FileUtil::toDiskPath( path ), sw::ByteRange{ 0, uint64{ 1 } << 40 }, sw::Priority::Normal );

        SW_REQUIRE_TRUE( missingRead.waitFor( kReadWaitLimit ) );
        SW_REQUIRE_TRUE( crossingEnd.waitFor( kReadWaitLimit ) );
        SW_REQUIRE_TRUE( startPastEnd.waitFor( kReadWaitLimit ) );
        SW_REQUIRE_TRUE( emptyPath.waitFor( kReadWaitLimit ) );
        SW_REQUIRE_TRUE( hugeRange.waitFor( kReadWaitLimit ) );

        SW_EXPECT_TRUE( missingRead.getStatus() == sw::AsyncIOStatus::FileNotFound );
        SW_EXPECT_TRUE( missingResult._status == sw::AsyncIOStatus::FileNotFound );
        SW_EXPECT_TRUE( missingResult._bytes.empty() );
        SW_EXPECT_EQUAL( callbackCount.load(), 1u );
        SW_EXPECT_TRUE_MSG( crossingEnd.getStatus() == sw::AsyncIOStatus::OutOfRange, sw::EnumNameCache::getEnumName( crossingEnd.getStatus() ) );
        SW_EXPECT_TRUE_MSG( startPastEnd.getStatus() == sw::AsyncIOStatus::OutOfRange, sw::EnumNameCache::getEnumName( startPastEnd.getStatus() ) );
        SW_EXPECT_TRUE( emptyPath.getStatus() == sw::AsyncIOStatus::FileNotFound );
        SW_EXPECT_TRUE_MSG( hugeRange.getStatus() == sw::AsyncIOStatus::OutOfRange, sw::EnumNameCache::getEnumName( hugeRange.getStatus() ) );
        sw::AsyncFileIOSubsystemTestAccess::shutdown( io );
    }
}

/**
 * @brief [AsyncFileIOTest] 밀린 요청은 우선순위가 높은 것부터, 같은 우선순위는 들어온 순서로 나온다
 * @details 동시 진행을 1 개로 묶고 첫 요청의 완료 콜백에서 IO 스레드를 붙잡아 둔 채 Low · Normal · Critical · High · Normal 을 넣는다.
 */
SW_TEST_CASE( AsyncFileIOTest, BackloggedRequestsCompleteInPriorityOrder )
{
    const sw::string path = writeTestFile( "order.bin", 4096 );
    SW_REQUIRE_FALSE( path.empty() );

    for ( const sw::AsyncIOBackendType type : kArrBackendType )
    {
        sw::AsyncFileIOSubsystem io;
        SW_REQUIRE_TRUE( startSerialIO( io, type ) );

        IOLatch       filter;
        CompletionLog log;
        // 핸들은 버린다 — 완료는 콜백이 게이트로 알린다
        (void)io.read( sw::FileUtil::toDiskPath( path ), sw::ByteRange{ 0, 16 }, sw::Priority::Normal, SW_DELEGATE_LAMBDA( sw::AsyncReadCompleteDelegate, [&filter]( sw::AsyncReadResult& )
        {
            filter.holdInCallback();
        } ) );
        SW_REQUIRE_TRUE( filter.waitUntilHeld() );

        const sw::Priority              arrPriority[] = { sw::Priority::Low, sw::Priority::Normal, sw::Priority::Highest,
                                                          sw::Priority::High, sw::Priority::Normal };
        sw::vector<sw::AsyncReadHandle> listHandle;
        for ( int32 tag = 0; tag < 5; ++tag )
        {
            listHandle.push_back( io.read( sw::FileUtil::toDiskPath( path ), sw::ByteRange{ static_cast<uint64>( tag ) * 16, 16 }, arrPriority[tag],
                                           SW_DELEGATE_LAMBDA( sw::AsyncReadCompleteDelegate, [&log, tag]( sw::AsyncReadResult& )
            {
                log.add( tag );
            } ) ) );
        }
        filter._bOpen.store( true );
        io.waitIdle();

        // Critical(2) → High(3) → Normal(1) → Normal(4) → Low(0)
        const int32 arrExpected[] = { 2, 3, 1, 4, 0 };
        SW_REQUIRE_EQUAL( log._listTag.size(), size_t{ 5 } );
        for ( uint32 index = 0; index < 5; ++index )
        {
            SW_EXPECT_TRUE_MSG( log._listTag[index] == arrExpected[index], sw::EnumNameCache::getEnumName( sw::AsyncFileIOSubsystemTestAccess::getBackendType( io ) ) );
        }
        for ( const sw::AsyncReadHandle& handle : listHandle )
        {
            SW_EXPECT_TRUE( handle.getStatus() == sw::AsyncIOStatus::Succeeded );
        }
        sw::AsyncFileIOSubsystemTestAccess::shutdown( io );
    }
}

/**
 * @brief [AsyncFileIOTest] 큐에 있는 요청을 취소하면 OS 에 넘기지 않고 Canceled 로 한 번 끝나며, 다른 요청은 그대로 읽힌다
 */
SW_TEST_CASE( AsyncFileIOTest, CancelingAQueuedRequestCompletesItAsCanceled )
{
    const sw::string path = writeTestFile( "cancel.bin", 4096 );
    SW_REQUIRE_FALSE( path.empty() );

    for ( const sw::AsyncIOBackendType type : kArrBackendType )
    {
        sw::AsyncFileIOSubsystem io;
        SW_REQUIRE_TRUE( startSerialIO( io, type ) );

        IOLatch filter;
        // 핸들은 버린다 — 완료는 콜백이 게이트로 알린다
        (void)io.read( sw::FileUtil::toDiskPath( path ), sw::ByteRange{ 0, 16 }, sw::Priority::Normal, SW_DELEGATE_LAMBDA( sw::AsyncReadCompleteDelegate, [&filter]( sw::AsyncReadResult& )
        {
            filter.holdInCallback();
        } ) );
        SW_REQUIRE_TRUE( filter.waitUntilHeld() );

        sw::atomic<uint32>  canceledCallbackCount{ 0 };
        sw::AsyncIOStatus   canceledStatus{ sw::AsyncIOStatus::Pending };
        sw::AsyncReadHandle pendingDelete = io.read( sw::FileUtil::toDiskPath( path ), sw::ByteRange{ 64, 64 }, sw::Priority::Highest, SW_DELEGATE_LAMBDA( sw::AsyncReadCompleteDelegate, [&]( sw::AsyncReadResult& result )
        {
            canceledStatus = result._status;
            canceledCallbackCount.fetch_add( 1 );
        } ) );
        sw::AsyncReadHandle kept          = io.read( sw::FileUtil::toDiskPath( path ), sw::ByteRange{ 128, 64 }, sw::Priority::Low );

        SW_EXPECT_TRUE( pendingDelete.cancel() );
        SW_EXPECT_FALSE( pendingDelete.cancel() ); // 이미 끝났다
        filter._bOpen.store( true );
        io.waitIdle();

        SW_EXPECT_TRUE( pendingDelete.getStatus() == sw::AsyncIOStatus::Canceled );
        SW_EXPECT_TRUE( canceledStatus == sw::AsyncIOStatus::Canceled );
        SW_EXPECT_EQUAL( canceledCallbackCount.load(), 1u );
        SW_EXPECT_TRUE( kept.getStatus() == sw::AsyncIOStatus::Succeeded );
        sw::AsyncFileIOSubsystemTestAccess::shutdown( io );
    }
}

/**
 * @brief [AsyncFileIOTest] 내리면 큐에 남은 요청은 Canceled 로 끝나고, 내린 뒤 · 시작 전 요청은 ShutDown 으로 바로 끝난다
 */
SW_TEST_CASE( AsyncFileIOTest, ShutdownCancelsBacklogAndRejectsLateRequests )
{
    const sw::string path = writeTestFile( "shutdown.bin", 4096 );
    SW_REQUIRE_FALSE( path.empty() );

    {
        sw::AsyncFileIOSubsystem notStarted;
        sw::AsyncReadHandle      early = notStarted.read( sw::FileUtil::toDiskPath( path ), sw::ByteRange::whole(), sw::Priority::Normal );
        SW_EXPECT_TRUE( early.isDone() );
        SW_EXPECT_TRUE( early.getStatus() == sw::AsyncIOStatus::ShutDown );
    }

    for ( const sw::AsyncIOBackendType type : kArrBackendType )
    {
        sw::AsyncFileIOSubsystem io;
        SW_REQUIRE_TRUE( startSerialIO( io, type ) );

        IOLatch filter;
        // 핸들은 버린다 — 완료는 콜백이 게이트로 알린다
        (void)io.read( sw::FileUtil::toDiskPath( path ), sw::ByteRange{ 0, 16 }, sw::Priority::Normal, SW_DELEGATE_LAMBDA( sw::AsyncReadCompleteDelegate, [&filter]( sw::AsyncReadResult& )
        {
            filter.holdInCallback();
        } ) );
        SW_REQUIRE_TRUE( filter.waitUntilHeld() );
        sw::AsyncReadHandle backlog = io.read( sw::FileUtil::toDiskPath( path ), sw::ByteRange{ 16, 16 }, sw::Priority::Normal );

        // 내리는 스레드와 붙잡힌 IO 스레드를 함께 풀어 준다 — shutdown 은 걸린 요청(문 안의 것)이 끝나기를 기다린다.
        // 문은 shutdown 이 밀린 요청을 취소한 뒤에 연다(그 사건을 기다린다). 예전에는 20 ms 를 자고 열어, shutdown 이 그보다 늦게 들어가면
        // IO 스레드가 밀린 요청을 읽어 버려 옳은 구현이 졌다. 취소가 오지 않으면 시한 뒤에 열고 아래 단언이 진다.
        sw::thread opener( sw::ThreadTestAccess::getKey(), "TestWorker", [&filter, &backlog]()
        {
            (void)sw::test::TestRunner::waitUntil( [&backlog]()
            { return backlog.isDone(); } );
            filter._bOpen.store( true );
        } );
        sw::AsyncFileIOSubsystemTestAccess::shutdown( io );
        opener.join();

        SW_EXPECT_TRUE( backlog.isDone() );
        SW_EXPECT_TRUE_MSG( backlog.getStatus() == sw::AsyncIOStatus::Canceled, sw::EnumNameCache::getEnumName( backlog.getStatus() ) );
        sw::AsyncReadHandle late = io.read( sw::FileUtil::toDiskPath( path ), sw::ByteRange::whole(), sw::Priority::Normal );
        SW_EXPECT_TRUE( late.getStatus() == sw::AsyncIOStatus::ShutDown );
    }
}

/**
 * @brief [AsyncFileIOTest] 백엔드의 IO 스레드가 죽으면(완료 포트 · io_uring 실패) 밀린 요청과 뒤에 오는 요청이 `ReadFailed` 로 바로 끝난다
 * @details 가짜 백엔드 자리 — 큐만 만들고 IO 스레드 없이, 백엔드가 실패 때 부르는 `stopForBackendFailure` 를 부른다. 예전에는 IO 스레드만 나가고 큐는 요청을
 *          계속 받아, 아무도 꺼내지 않는 요청이 영영 끝나지 않았다(`waitIdle` 이 멈춤).
 */
SW_TEST_CASE( AsyncFileIOTest, BackendFailureFailsBacklogAndLateRequestsAtOnce )
{
    sw::AsyncFileIOQueue                       queue{ sw::AsyncFileIODesc{} };
    const sw::shared_ptr<sw::AsyncReadRequest> backlog = sw::make_shared<sw::AsyncReadRequest>();
    backlog->_path                                     = sw::test::TestRunner::makeScratchPath( "never-read.bin" ); // 읽지 않는 자리다
    SW_REQUIRE_TRUE( queue.push( backlog ) == sw::AsyncIOStatus::Pending );

    queue.stopForBackendFailure();
    const sw::AsyncReadHandle backlogHandle{ backlog };
    SW_EXPECT_TRUE( backlogHandle.isDone() );
    SW_EXPECT_TRUE_MSG( backlogHandle.getStatus() == sw::AsyncIOStatus::ReadFailed, sw::EnumNameCache::getEnumName( backlogHandle.getStatus() ) );

    const sw::shared_ptr<sw::AsyncReadRequest> late = sw::make_shared<sw::AsyncReadRequest>();
    late->_path                                     = sw::test::TestRunner::makeScratchPath( "never-read.bin" ); // 읽지 않는 자리다
    SW_EXPECT_TRUE( queue.push( late ) == sw::AsyncIOStatus::ReadFailed );
    SW_EXPECT_EQUAL( 0u, queue.getOutstandingCount() );

    queue.requestStop(); // 뒤이은 내리기는 먼저 멈춘 까닭을 덮지 않는다
    SW_EXPECT_TRUE( queue.push( late ) == sw::AsyncIOStatus::ReadFailed );
}

/**
 * @brief [AsyncFileIOTest] openAndRead 는 여는 콜백을 백엔드 스레드에서 부르고 구간을 읽으며, 열지 못하면 FileNotFound 다. 결함이면 여는 일(망에서 받기)이 부른 스레드를 막는다
 */
SW_TEST_CASE( AsyncFileIOTest, OpenAndReadRangeOpensOnBackendThread )
{
    const sw::string path = writeTestFile( "open.bin", 8192 );
    SW_REQUIRE_FALSE( path.empty() );

    for ( const sw::AsyncIOBackendType type : kArrBackendType )
    {
        sw::AsyncFileIOSubsystem io;
        sw::AsyncFileIODesc      settings{};
        settings._backendType = type;
        SW_REQUIRE_TRUE( sw::AsyncFileIOSubsystemTestAccess::initialize( io, settings ) );

        sw::thread::id     openThreadID{};
        sw::AsyncReadResult rangeResult{};
        const sw::AsyncFileOpenDelegate     onOpen        = SW_DELEGATE_LAMBDA( sw::AsyncFileOpenDelegate, [&openThreadID]( const sw::DiskPath& filePath )
        {
            openThreadID = sw::ThreadUtil::getCurrentThreadID();
            return sw::AsyncFileHandle::open( filePath );
        } );
        const sw::AsyncReadCompleteDelegate onComplete    = SW_DELEGATE_LAMBDA( sw::AsyncReadCompleteDelegate, [&rangeResult]( sw::AsyncReadResult& result )
                    {
            rangeResult = std::move( result );
        } );
        const sw::AsyncFileOpenDelegate     onOpenMissing = SW_DELEGATE_LAMBDA( sw::AsyncFileOpenDelegate, []( const sw::DiskPath& )
        {
            return sw::AsyncFileHandle{};
        } );

        const sw::DiskPath        diskPath = sw::FileUtil::toDiskPath( path );
        const sw::AsyncReadHandle range    = io.openAndRead( onOpen, diskPath, sw::ByteRange{ 1000, 3000 }, sw::Priority::Normal, onComplete );
        const sw::AsyncReadHandle missing  = io.openAndRead( onOpenMissing, diskPath, sw::ByteRange::whole(), sw::Priority::Normal );
        range.wait();
        missing.wait();

        SW_EXPECT_TRUE( rangeResult.hasSucceeded() );
        SW_EXPECT_EQUAL( rangeResult._bytes.size(), size_t{ 3000 } );
        SW_EXPECT_TRUE( matchesFileRange( rangeResult._bytes, 1000 ) );
        SW_EXPECT_TRUE( openThreadID != sw::thread::id{} && openThreadID != sw::ThreadUtil::getCurrentThreadID() );
        SW_EXPECT_TRUE( missing.getStatus() == sw::AsyncIOStatus::FileNotFound );
        sw::AsyncFileIOSubsystemTestAccess::shutdown( io );
    }
}

/**
 * @brief [AsyncFileIOTest] 연 파일 하나의 구간 64 개를 동시에 걸어도(비동기 · 동기 readAt) 모두 제 내용이다
 */
SW_TEST_CASE( AsyncFileIOTest, ManyRangesOfOneOpenFile )
{
    const sw::string path = writeTestFile( "ranges.bin" );
    SW_REQUIRE_FALSE( path.empty() );
    const sw::AsyncFileHandle file = sw::AsyncFileHandle::open( sw::FileUtil::toDiskPath( path ) );
    SW_REQUIRE_TRUE( file.isValid() );
    SW_EXPECT_EQUAL( file.getSize(), uint64{ kFileBytes } );

    constexpr uint32 kRangeCount = 64;
    constexpr uint32 kRangeBytes = kFileBytes / kRangeCount;
    for ( const sw::AsyncIOBackendType type : kArrBackendType )
    {
        sw::AsyncFileIOSubsystem io;
        sw::AsyncFileIODesc      settings{};
        settings._backendType      = type;
        settings._maxInFlightCount = 8;
        SW_REQUIRE_TRUE( sw::AsyncFileIOSubsystemTestAccess::initialize( io, settings ) );

        sw::atomic<uint32> okCount{ 0 };
        for ( uint32 index = 0; index < kRangeCount; ++index )
        {
            const uint64 offset = static_cast<uint64>( index ) * kRangeBytes;
            // 핸들은 버린다 — 성공은 콜백이 okCount 로 센다
            (void)io.read( file, sw::ByteRange{ offset, kRangeBytes }, sw::Priority::Normal, SW_DELEGATE_LAMBDA( sw::AsyncReadCompleteDelegate, [&okCount, offset]( sw::AsyncReadResult& result )
            {
                const bool bReadMatches = result.hasSucceeded() && result._offset == offset && matchesFileRange( result._bytes, offset );
                if ( bReadMatches )
                    okCount.fetch_add( 1 );
            } ) );
        }
        io.waitIdle();
        SW_EXPECT_TRUE_MSG( okCount.load() == kRangeCount, sw::EnumNameCache::getEnumName( sw::AsyncFileIOSubsystemTestAccess::getBackendType( io ) ) );
        sw::AsyncFileIOSubsystemTestAccess::shutdown( io );
    }

    // 같은 핸들을 여러 스레드가 동기로 읽어도 공유 파일 위치가 없어 섞이지 않는다.
    sw::atomic<uint32>     syncOkCount{ 0 };
    sw::vector<sw::thread> listThread;
    for ( uint32 threadIndex = 0; threadIndex < 4; ++threadIndex )
    {
        listThread.emplace_back( sw::ThreadTestAccess::getKey(), "TestWorker", [&file, &syncOkCount, threadIndex]()
        {
            sw::vector<uint8> bytes( kRangeBytes );
            for ( uint32 index = threadIndex; index < kRangeCount; index += 4 )
            {
                const uint64 offset = static_cast<uint64>( index ) * kRangeBytes;
                if ( file.readAt( offset, bytes.data(), bytes.size() ) && matchesFileRange( bytes, offset ) )
                    syncOkCount.fetch_add( 1 );
            }
        } );
    }
    for ( sw::thread& thread : listThread )
    {
        thread.join();
    }
    SW_EXPECT_EQUAL( syncOkCount.load(), kRangeCount );
    uint8 overrun[8]{};
    SW_EXPECT_FALSE( file.readAt( kFileBytes - 4, overrun, sizeof( overrun ) ) );
}

/**
 * @brief [AsyncFileIOTest] 요청별 대기는 그 요청의 완료에만 깨고, 시한이 지나면 false 다
 * @details 대기는 요청의 신호(`_doneSignal`)에서 잠들고 큐의 조건 변수(큐 대기 · 비움 대기)와 갈라져 있다. 여러 스레드가 같은 요청을, 다른 요청을
 *          함께 기다려도 모두 제 요청이 끝날 때 돌아와야 한다. 큐에 들지 않고 바로 끝난 요청은 기다리지 않는다.
 */
SW_TEST_CASE( AsyncFileIOTest, RequestWaitWakesOnItsOwnCompletionAndTimesOut )
{
    const sw::string path = writeTestFile( "waitfor.bin", 4096 );
    SW_REQUIRE_FALSE( path.empty() );

    for ( const sw::AsyncIOBackendType type : kArrBackendType )
    {
        sw::AsyncFileIOSubsystem io;
        SW_REQUIRE_TRUE( startSerialIO( io, type ) );

        IOLatch             filter;
        sw::AsyncReadHandle held = io.read( sw::FileUtil::toDiskPath( path ), sw::ByteRange{ 0, 16 }, sw::Priority::Normal, SW_DELEGATE_LAMBDA( sw::AsyncReadCompleteDelegate, [&filter]( sw::AsyncReadResult& )
        {
            filter.holdInCallback();
        } ) );
        SW_REQUIRE_TRUE( filter.waitUntilHeld() );
        sw::AsyncReadHandle queued = io.read( sw::FileUtil::toDiskPath( path ), sw::ByteRange{ 64, 64 }, sw::Priority::Low );

        // 문이 닫힌 동안은 둘 다 끝나지 않는다 — 시한이 지나 false 로 돌아온다.
        SW_EXPECT_FALSE( held.waitFor( sw::Duration::fromMilliseconds( 30 ) ) );
        SW_EXPECT_FALSE( queued.waitFor( sw::Duration::fromMilliseconds( 30 ) ) );

        constexpr uint32       kWaiterCount = 3;
        sw::atomic<uint32>     heldWokenCount{ 0 };
        sw::atomic<uint32>     queuedWokenCount{ 0 };
        sw::vector<sw::thread> listWaiter;
        for ( uint32 index = 0; index < kWaiterCount; ++index )
        {
            listWaiter.emplace_back( sw::ThreadTestAccess::getKey(), "TestWorker", [&held, &heldWokenCount]()
            {
                if ( held.waitFor( kReadWaitLimit ) )
                    heldWokenCount.fetch_add( 1 );
            } );
            listWaiter.emplace_back( sw::ThreadTestAccess::getKey(), "TestWorker", [&queued, &queuedWokenCount]()
            {
                if ( queued.waitFor( kReadWaitLimit ) && queued.getStatus() == sw::AsyncIOStatus::Succeeded )
                    queuedWokenCount.fetch_add( 1 );
            } );
        }
        filter._bOpen.store( true );
        for ( sw::thread& waiter : listWaiter )
        {
            waiter.join();
        }

        const utf8* pBackend = sw::EnumNameCache::getEnumName( sw::AsyncFileIOSubsystemTestAccess::getBackendType( io ) );
        SW_EXPECT_TRUE_MSG( heldWokenCount.load() == kWaiterCount, pBackend );
        SW_EXPECT_TRUE_MSG( queuedWokenCount.load() == kWaiterCount, pBackend );
        SW_EXPECT_TRUE( held.getStatus() == sw::AsyncIOStatus::Succeeded );
        SW_EXPECT_TRUE( held.waitFor( sw::Duration::zero() ) ); // 끝난 요청은 기다리지 않고 true 다

        // 큐에 들지 않은 요청(빈 경로)은 핸들이 나올 때 이미 끝났다 — 끝없이 기다려도 바로 돌아온다.
        sw::AsyncReadHandle detached = io.read( sw::DiskPath{}, sw::ByteRange{ 0, 16 }, sw::Priority::Normal );
        detached.wait();
        SW_EXPECT_TRUE( detached.isDone() );
        SW_EXPECT_TRUE( detached.getStatus() == sw::AsyncIOStatus::FileNotFound );
        sw::AsyncFileIOSubsystemTestAccess::shutdown( io );
    }
}

/**
 * @brief [AsyncFileIOTest] 여러 스레드가 요청을 넣고 곧바로 제 것을 기다려도 모두 제 결과로 끝나고, 끝나면 비움 대기가 돌아온다
 * @details 큐 대기 신호는 넣을 때마다 IO 스레드 하나만 깨우고, 비움 신호는 남은 수가 0 이 될 때만 울린다 — 깨움을 놓치면 이 테스트가 시한에 걸린다.
 */
SW_TEST_CASE( AsyncFileIOTest, ManyThreadsSubmitAndWaitOnTheirOwnRequests )
{
    const sw::string path = writeTestFile( "manywait.bin" );
    SW_REQUIRE_FALSE( path.empty() );

    constexpr uint32 kThreadCount      = 4;
    constexpr uint32 kRequestPerThread = 100;
    constexpr uint32 kRangeBytes       = 512;
    for ( const sw::AsyncIOBackendType type : kArrBackendType )
    {
        sw::AsyncFileIOSubsystem io;
        sw::AsyncFileIODesc      settings{};
        settings._backendType           = type;
        settings._maxInFlightCount      = 4;
        settings._threadPoolThreadCount = 2;
        SW_REQUIRE_TRUE( sw::AsyncFileIOSubsystemTestAccess::initialize( io, settings ) );

        sw::atomic<uint32>     okCount{ 0 };
        sw::vector<sw::thread> listThread;
        for ( uint32 threadIndex = 0; threadIndex < kThreadCount; ++threadIndex )
        {
            listThread.emplace_back( sw::ThreadTestAccess::getKey(), "TestWorker", [&io, &path, &okCount, threadIndex]()
            {
                for ( uint32 index = 0; index < kRequestPerThread; ++index )
                {
                    const uint64        offset = static_cast<uint64>( ( threadIndex * kRequestPerThread + index ) % ( kFileBytes / kRangeBytes ) ) * kRangeBytes;
                    sw::AsyncReadResult readResult{};
                    sw::AsyncReadHandle handle = io.read( sw::FileUtil::toDiskPath( path ), sw::ByteRange{ offset, kRangeBytes }, sw::Priority::Normal, SW_DELEGATE_LAMBDA( sw::AsyncReadCompleteDelegate, [&readResult]( sw::AsyncReadResult& result )
                    {
                        readResult = std::move( result );
                    } ) );
                    // 결과는 완료 콜백이 `Done` 앞에서 쓴다 — 대기가 true 면 읽어도 된다.
                    const bool bOk = handle.waitFor( kReadWaitLimit ) && readResult.hasSucceeded() && readResult._offset == offset && matchesFileRange( readResult._bytes, offset );
                    if ( bOk )
                        okCount.fetch_add( 1 );
                }
            } );
        }
        for ( sw::thread& thread : listThread )
        {
            thread.join();
        }
        io.waitIdle();

        SW_EXPECT_TRUE_MSG( okCount.load() == kThreadCount * kRequestPerThread, sw::EnumNameCache::getEnumName( sw::AsyncFileIOSubsystemTestAccess::getBackendType( io ) ) );
        SW_EXPECT_EQUAL( io.getOutstandingCount(), 0u );
        sw::AsyncFileIOSubsystemTestAccess::shutdown( io );
    }
}

/**
 * @brief [AsyncFileIOTest] TaskSubsystem 를 넘기면 완료 콜백이 IO 스레드가 아니라 태스크 워커에서 돈다
 */
SW_TEST_CASE( AsyncFileIOTest, CompletionRunsOnTaskWorkerWhenGivenATaskManager )
{
    const sw::string path = writeTestFile( "worker.bin", 4096 );
    SW_REQUIRE_FALSE( path.empty() );

    sw::TaskSubsystem taskManager;
    SW_REQUIRE_TRUE( taskManager.initialize( 2 ) );
    {
        sw::AsyncFileIOSubsystem io;
        sw::AsyncFileIODesc      settings{};
        settings._pTaskManager = &taskManager;
        SW_REQUIRE_TRUE( sw::AsyncFileIOSubsystemTestAccess::initialize( io, settings ) );

        sw::atomic<bool>    bOnWorker{ false };
        sw::atomic<uint32>  callbackCount{ 0 };
        sw::AsyncReadHandle handle = io.read( sw::FileUtil::toDiskPath( path ), sw::ByteRange::whole(), sw::Priority::High, SW_DELEGATE_LAMBDA( sw::AsyncReadCompleteDelegate, [&]( sw::AsyncReadResult& result )
        {
            bOnWorker.store( sw::TaskSubsystem::isOnPoolWorkerThread() && result.hasSucceeded() );
            callbackCount.fetch_add( 1 );
        } ) );
        SW_REQUIRE_TRUE( handle.waitFor( kReadWaitLimit ) );
        SW_EXPECT_TRUE( bOnWorker.load() );
        SW_EXPECT_EQUAL( callbackCount.load(), 1u );
        sw::AsyncFileIOSubsystemTestAccess::shutdown( io );
    }
    taskManager.shutdown();
}

/**
 * @brief [AsyncFileIOTest] 태스크 워커가 자기 읽기의 완료를 기다려도 멈추지 않는다 — 완료 전달이 태스크라 워커가 모두 기다리면 돌 워커가 없었다
 * @details 기동 직후 텍스처 로드가 워커마다 읽기를 기다리다 교착했다(shooter3d dx11, 죽이기 전 덤프). 워커 하나짜리 풀에서 그 워커가 읽고 기다린다.
 *          변이: 기다리는 쪽이 전달을 집지 않으면(`AsyncFileIOQueue::claimDelivery`) 시한까지 끝나지 않아 첫 단언이 진다.
 */
SW_TEST_CASE( AsyncFileIOTest, TaskWorkerWaitingForItsReadDoesNotDeadlock )
{
    const sw::string path = writeTestFile( "workerwait.bin", 4096 );
    SW_REQUIRE_FALSE( path.empty() );

    sw::TaskSubsystem taskManager;
    SW_REQUIRE_TRUE( taskManager.initialize( 1 ) );
    {
        sw::AsyncFileIOSubsystem io;
        sw::AsyncFileIODesc      settings{};
        settings._pTaskManager = &taskManager;
        SW_REQUIRE_TRUE( sw::AsyncFileIOSubsystemTestAccess::initialize( io, settings ) );

        sw::atomic<bool> bDone{ false };
        sw::atomic<bool> bWaited{ false };
        sw::atomic<bool> bSucceeded{ false };
        sw::TaskHandle   task = taskManager.emplaceTask( "ReadAndWait", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&]()
          {
            sw::atomic<bool>          bCallback{ false };
            const sw::AsyncReadHandle handle = io.read( sw::FileUtil::toDiskPath( path ), sw::ByteRange::whole(), sw::Priority::Normal, SW_DELEGATE_LAMBDA( sw::AsyncReadCompleteDelegate, [&bCallback]( sw::AsyncReadResult& result )
              {
                bCallback.store( result.hasSucceeded() );
            } ) );
            bWaited.store( handle.waitFor( sw::Duration::fromSeconds( 3 ) ) );
            bSucceeded.store( bCallback.load() );
            bDone.store( true );
        } ) );
        task.submit();
        // 메인은 돕지 않고 기다린다 — `waitAll` 은 기다리며 태스크를 도와 전달을 대신 돌려 교착을 가린다(워커가 모두 막힌 모양을 만든다).
        SW_REQUIRE_TRUE( sw::test::TestRunner::waitUntil( [&bDone]()
        { return bDone.load(); } ) );
        taskManager.waitAll( "TaskWorkerWaitingForItsReadDoesNotDeadlock" );
        SW_EXPECT_TRUE( bWaited.load() );
        SW_EXPECT_TRUE( bSucceeded.load() );
        sw::AsyncFileIOSubsystemTestAccess::shutdown( io );
    }
    taskManager.shutdown();
}

/**
 * @brief [AsyncFileIOTest] 다른 스레드가 읽기를 거는 동안 내려도 요청은 모두 끝나고, 내린 뒤의 조회 · 대기 · 요청이 해제된 큐를 만지지 않는다
 * @details `shutdown` 이 큐를 지우면 잠금 없이 큐를 읽는 `submit` · `getOutstandingCount` · `waitIdle` 이 해제된 메모리를 만졌다(ASan 이 잡는다).
 */
SW_TEST_CASE( AsyncFileIOTest, ShutdownWhileAnotherThreadSubmitsKeepsTheQueueAlive )
{
    const sw::string path = writeTestFile( "shutdownrace.bin", 4096 );
    SW_REQUIRE_FALSE( path.empty() );

    for ( const sw::AsyncIOBackendType type : kArrBackendType )
    {
        sw::AsyncFileIOSubsystem io;
        sw::AsyncFileIODesc      settings{};
        settings._backendType = type;
        SW_REQUIRE_TRUE( sw::AsyncFileIOSubsystemTestAccess::initialize( io, settings ) );

        sw::atomic<bool>                 bStop{ false };
        sw::atomic<uint32>               submitCount{ 0 };
        sw::vector<sw::AsyncReadHandle>  listHandle;
        sw::thread                       requestThread( sw::ThreadTestAccess::getKey(), "TestWorker", [&]()
        {
            while ( bStop.load() == false && listHandle.size() < 4096 )
            {
                listHandle.push_back( io.read( sw::FileUtil::toDiskPath( path ), sw::ByteRange{ 0, 64 }, sw::Priority::Normal ) );
                (void)io.getOutstandingCount();
                submitCount.fetch_add( 1 );
            }
        } );
        SW_REQUIRE_TRUE( sw::test::TestRunner::waitUntil( [&submitCount]()
        { return submitCount.load() >= 16; } ) );
        sw::AsyncFileIOSubsystemTestAccess::shutdown( io );
        bStop.store( true );
        requestThread.join();

        for ( const sw::AsyncReadHandle& handle : listHandle )
        {
            SW_EXPECT_TRUE( handle.isDone() );
        }
        SW_EXPECT_FALSE( sw::AsyncFileIOSubsystemTestAccess::isInitialized( io ) );
        SW_EXPECT_EQUAL( 0u, io.getOutstandingCount() );
        io.waitIdle();
        const sw::AsyncReadHandle late = io.read( sw::FileUtil::toDiskPath( path ), sw::ByteRange::whole(), sw::Priority::Normal );
        SW_EXPECT_TRUE( late.getStatus() == sw::AsyncIOStatus::ShutDown );
    }
}

/**
 * @brief [AsyncFileIOTest] 두 번째 initialize 는 같은 설정이든 다른 설정이든, 내린 뒤든 false 다
 * @details 다른 설정을 조용히 버리고 true 를 돌려주면 부른 쪽은 자기 설정(태스크 매니저 · 동시 진행 수)으로 돈다고 믿는다.
 *          같은 설정만 받아 주면 설정 칸을 더할 때 비교가 빠지므로 모두 거절한다.
 */
SW_TEST_CASE( AsyncFileIOTest, SecondInitializeRejectsOtherSettingsAndRestart )
{
    SW_EXPECT_LOG( "AsyncFileIOSubsystem.InitializeAgain" );
    sw::AsyncFileIOSubsystem io;
    sw::AsyncFileIODesc      settings{};
    settings._backendType = sw::AsyncIOBackendType::ThreadPool;
    SW_REQUIRE_TRUE( sw::AsyncFileIOSubsystemTestAccess::initialize( io, settings ) );
    SW_EXPECT_FALSE( sw::AsyncFileIOSubsystemTestAccess::initialize( io, settings ) );

    sw::AsyncFileIODesc other = settings;
    other._threadPoolThreadCount += 1;
    SW_EXPECT_FALSE( sw::AsyncFileIOSubsystemTestAccess::initialize( io, other ) );

    sw::AsyncFileIOSubsystemTestAccess::shutdown( io );
    SW_EXPECT_FALSE( sw::AsyncFileIOSubsystemTestAccess::initialize( io, settings ) );
}

/**
 * @brief [AsyncFileIOTest] 백엔드가 실패한 뒤 OS 가 놓지 않은 연산을 버리면 요청은 `ReadFailed` 로 끝나고 버퍼는 연산에 남는다
 * @details io_uring 은 시한 뒤 링을 닫고 요청을 끝내 버퍼를 비웠다. 닫은 링의 취소는 비동기라 커널이 그 뒤에도 버퍼에 쓸 수 있다.
 *          아래 쓰기가 늦게 오는 OS 쓰기 자리다. 버퍼를 놓았으면 ASan 이 잡는다.
 */
SW_TEST_CASE( AsyncFileIOTest, AbandonedOperationKeepsItsBufferForTheOS )
{
    struct FakeOperation
    {
        sw::shared_ptr<sw::AsyncReadRequest> _pRequest;
        size_t                               _listIndex{ 0 };
        sw::vector<uint8>                    _abandonedBytes;
    };

    sw::AsyncFileIOQueue                      queue{ sw::AsyncFileIODesc{} };
    sw::AsyncReadOperationList<FakeOperation> listOperation{ queue };
    const sw::shared_ptr<sw::AsyncReadRequest> pRequest = sw::make_shared<sw::AsyncReadRequest>();
    pRequest->_path                                     = sw::test::TestRunner::makeScratchPath( "never-read.bin" ); // 읽지 않는 자리다
    SW_REQUIRE_TRUE( queue.push( pRequest ) == sw::AsyncIOStatus::Pending );
    SW_REQUIRE_TRUE( queue.tryPop() == pRequest );
    pRequest->_result._bytes.resize( 64 );
    uint8* const                          pOSBuffer = pRequest->_result._bytes.data();
    const sw::unique_ptr<FakeOperation>   owned{ listOperation.add( pRequest ) }; // 실제 백엔드는 새게 두고, 테스트는 치운다

    listOperation.abandonAll();
    const sw::AsyncReadHandle handle{ pRequest };
    SW_EXPECT_TRUE( listOperation.empty() );
    SW_EXPECT_TRUE( handle.isDone() );
    SW_EXPECT_TRUE_MSG( handle.getStatus() == sw::AsyncIOStatus::ReadFailed, sw::EnumNameCache::getEnumName( handle.getStatus() ) );
    SW_EXPECT_TRUE( owned->_abandonedBytes.data() == pOSBuffer );
    pOSBuffer[63] = 0x5A;
    SW_EXPECT_EQUAL( 0u, queue.getOutstandingCount() );
}

SW_TEST_FILE_END()
