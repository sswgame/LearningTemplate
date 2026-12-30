// 크래시 보고 — 크래시 경로에서 할당 없이 미리 담아 둔 문맥(키-값 · 빵부스러기)과 세 플랫폼이 함께 쓰는 보고 본문. 앞 절은 케이스마다 제 처리기(설치하지 않은
// `CrashHandler`)를 만들어 보고 조각을 직접 부른다 — 앱의 처리기는 건드리지 않는다. 진짜로 죽는 자식이 남기는 보고 · 덤프 · 종료 값은 `Test/Unit/Dev/Tools/Diagnostics/TestCrashInjector.cpp` 가 본다.
#include "pch.h"

#include "Core/Base/PlatformOSHeaders.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/vector.h"
#include "Core/Diagnostics/CrashHandler.h"
#include "Core/File/FileUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Process/Process.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"

SW_TEST_FILE_BEGIN( TestCrashReport )

using namespace sw;

namespace
{
    /** @brief 케이스의 처리기(필터 케이스 말고는 설치하지 않는다)와 그 보고 폴더입니다. */
    struct CrashReportTest
    {

        CrashHandler _handler;
        CrashReportTest()
            : _handler{}
        {
        }
        CrashReportTest( const CrashReportTest& )            = delete;
        CrashReportTest& operator=( const CrashReportTest& ) = delete;

        /** @brief 케이스 폴더 아래 @p name 폴더를 만들어 이 처리기의 보고 폴더로 정하고 그 경로를 돌려줍니다(못 만들면 빈 글). */
        string useReportFolder( string_view name )
        {
            const AbsolutePath folder = test::TestRunner::makeScratchPath( name );
            if ( FileUtil::ensureFolderExists( folder ).has_value() == false )
                return {};
            _handler.setReportFolder( folder.str() );
            return folder.str();
        }

        /** @brief 세션 ID 로 만들어지는 보고 파일 하나를 읽습니다. */
        [[nodiscard]] bool readReportFile( const utf8* pExtension, string& outText ) const
        {
            utf8 arrPath[constant::buffer::kMax1024]{};
            _handler.makeReportPath( arrPath, constant::buffer::kMax1024, pExtension );
            return FileUtil::readTextFile( FileUtil::toDiskPath( arrPath ), outText ).has_value();
        }
    };

    /** @brief 덧붙일 글 함수입니다. @p pUser 는 붙일 글(널 종료)이다. */
    uint32 writeExtraTextForTest( void* pUser, utf8* pOutText, uint32 capacity )
    {
        const utf8* const pText  = static_cast<const utf8*>( pUser );
        const uint32      length = StringUtil::strlen( pText );
        if ( length >= capacity )
            return 0;
        Memory::copy( pOutText, pText, length );
        return length;
    }

    /** @brief 표에 적힌 항목 수입니다(크래시 경로와 같은 `forEach` 로 센다). */
    uint32 countEntries( const CrashContextTable& store )
    {
        uint32 count = 0;
        store.forEach( [&count]( const CrashContextTable::Entry& )
        { ++count; } );
        return count;
    }
} // namespace

/**
 * @brief 미리 등록해 둔 키-값이 문맥 파일에 그대로 나온다 — 덤프 · 코어만으로는 "어느 백엔드였는가" 를 알 수 없다.
 */
SW_TEST_CASE_F( CrashReportTest, RegisteredContextReachesTheContextFile )
{
    SW_REQUIRE_FALSE( useReportFolder( "reports" ).empty() );

    _handler.setContextValue( &CrashContextKeys::_pRHI, "DX12" );
    _handler.setContextValue( &CrashContextKeys::_pBuild, "CrashReportTest" );

    _handler.writeContextFile( "unit test reason", reinterpret_cast<const void*>( 0xDEADBEEFull ), 4242, 8484 );

    string text;
    SW_REQUIRE_TRUE( readReportFile( "txt", text ) );

    SW_EXPECT_TRUE( text.find( "unit test reason" ) != string::npos );
    SW_EXPECT_TRUE( text.find( "deadbeef" ) != string::npos );
    SW_EXPECT_TRUE( text.find( "4242" ) != string::npos );
    SW_EXPECT_TRUE( text.find( "8484" ) != string::npos );
    SW_EXPECT_TRUE( text.find( "DX12" ) != string::npos );
    SW_EXPECT_TRUE( text.find( "CrashReportTest" ) != string::npos );
    SW_EXPECT_TRUE( text.find( Process::getSessionID() ) != string::npos );
}

/**
 * @brief 건 글이 문맥 파일 끝에 붙고, 뒤에 건 묶음이 앞 묶음을 바꾸며, 바뀐 앞 구독을 풀어도 뒤 묶음은 남는다. 뒤 구독을 풀면 붙지 않는다.
 */
SW_TEST_CASE_F( CrashReportTest, ExtraTextWriterAppendsAndALaterOneReplacesIt )
{
    SW_REQUIRE_FALSE( useReportFolder( "extra" ).empty() );
    utf8                       arrFirst[]  = "extra-first";
    utf8                       arrSecond[] = "extra-second";
    const CrashExtraTextSource first{ &writeExtraTextForTest, arrFirst };
    const CrashExtraTextSource second{ &writeExtraTextForTest, arrSecond };

    Subscription firstSubscription  = _handler.registerExtraTextWriter( &first );
    Subscription secondSubscription = _handler.registerExtraTextWriter( &second );
    firstSubscription.reset(); // 이미 바뀐 구독이라 뒤 묶음을 지우지 않는다

    string text;
    _handler.writeContextFile( "extra text", nullptr, 1, 2 );
    SW_REQUIRE_TRUE( readReportFile( "txt", text ) );
    SW_EXPECT_TRUE( text.find( "extra-second" ) != string::npos );
    SW_EXPECT_TRUE( text.find( "extra-first" ) == string::npos );

    secondSubscription.reset();
    _handler.writeContextFile( "extra text", nullptr, 1, 2 );
    SW_REQUIRE_TRUE( readReportFile( "txt", text ) );
    SW_EXPECT_TRUE( text.find( "extra-second" ) == string::npos );
}

/**
 * @brief 경로에 한글이 든 보고 폴더에도 파일이 써진다 — 사용자 이름이 한글이면 산출물 폴더 경로도 한글이고, ANSI 로 열면 크래시 경로라 아무 말 없이 하나도 남지 않는다.
 */
SW_TEST_CASE_F( CrashReportTest, ReportFolderWithANonASCIINameReceivesTheFiles )
{
    SW_REQUIRE_FALSE( useReportFolder( "SwCrashReport_한글 폴더" ).empty() );

    SW_EXPECT_LOG( "Crash.Report" ); // 보고 본문은 오류 로그로도 남는다
    _handler.writeContextFile( "non-ascii folder", nullptr, 1, 2 );
    _handler.writeReport( "non-ascii fault", nullptr, nullptr, false );

    string text;
    SW_EXPECT_TRUE( readReportFile( "txt", text ) && text.find( "non-ascii folder" ) != string::npos );
    SW_EXPECT_TRUE( readReportFile( "stack.txt", text ) && text.find( "non-ascii fault" ) != string::npos );
}

/**
 * @brief 같은 키는 덮어쓰고, 적지 않은 키는 문맥 파일에 나오지 않는다.
 */
SW_TEST_CASE_F( CrashReportTest, ContextStoreOverwritesAKey )
{
    CrashContextTable store;
    SW_EXPECT_EQUAL( 0u, countEntries( store ) );

    store.set( &CrashContextKeys::_pRHI, "Vulkan" );
    store.set( &CrashContextKeys::_pRHI, "DX11" );
    SW_EXPECT_EQUAL( 1u, countEntries( store ) );
    string value;
    store.forEach( [&value]( const CrashContextTable::Entry& entry )
    {
        SW_EXPECT_TRUE( StringUtil::equals( entry._pKey, "RHI" ) );
        value = entry._value.toString();
    } );
    SW_EXPECT_EQUAL( string( "DX11" ), value );
}

/**
 * @brief 두 스레드가 동시에 키를 넣어도 칸이 겹치거나 빠지지 않고, 그동안 읽은 항목은 늘 온전한 한 쌍이다
 * @details 엔진 · 게임은 아무 스레드에서나 문맥을 적는다(렌더 · 씬 · 어댑터 정보). 칸 쓰기가 겹치면 키와 값이 섞인다.
 */
SW_TEST_CASE_F( CrashReportTest, ContextStoreKeepsEveryKeyWhenTwoThreadsWrite )
{
    CrashContextTable store;
    constexpr uint32  kRoundCount = 2000;
    // 두 스레드가 겹쳐 적는 키다. 칸은 키마다 하나라 몇 개만 봐도 섞임 · 빠짐이 드러난다.
    static constexpr CrashContextKey kArrKey[] = { &CrashContextKeys::_pLogFile, &CrashContextKeys::_pBuild, &CrashContextKeys::_pRHI, &CrashContextKeys::_pGPULostBackend };
    const auto        writeKeys   = [&store]( uint32 firstIndex )
    {
        for ( uint32 round = 0; round < kRoundCount; ++round )
        {
            // 두 스레드가 같은 키도 번갈아 적는다(앞 스레드는 짝수, 뒤 스레드는 홀수부터). 값을 키 글자와 같게 둬 섞인 쌍을 알아본다.
            const CrashContextKey key = kArrKey[( firstIndex + round ) % SW_COUNT_OF( kArrKey )];
            store.set( key, CrashContextTable::getKeyName( key ) );
        }
    };

    uint32 mixedPairCount = 0;
    thread writer( ThreadTestAccess::getKey(), "TestWorker", [&writeKeys]()
    { writeKeys( 0 ); } );
    writeKeys( 1 );
    writer.join();

    uint32 visitedCount = 0;
    store.forEach( [&]( const CrashContextTable::Entry& entry )
    {
        ++visitedCount;
        if ( entry._value.view() != string_view( entry._pKey ) )
            ++mixedPairCount;
    } );
    SW_EXPECT_EQUAL( static_cast<uint32>( SW_COUNT_OF( kArrKey ) ), visitedCount );
    SW_EXPECT_EQUAL( 0u, mixedPairCount );
}

// 키 글자는 보고 묶음 · 보고 서버가 찾는 열쇠라 모두 다르고 비어 있지 않다(겹치면 한 값이 다른 값을 덮어 읽힌다).
SW_TEST_CASE( CrashReportTest, EveryContextKeyNameIsDistinct )
{
    const CrashContextKeys        keys{};
    const span<const utf8* const> listName = StructRows<CrashContextKeys, const utf8*>::view( keys );
    for ( size_t index = 0; index < listName.size(); ++index )
    {
        SW_EXPECT_FALSE( StringUtil::isNullOrEmpty( listName[index] ) );
        for ( size_t other = index + 1; other < listName.size(); ++other )
        {
            SW_EXPECT_FALSE( StringUtil::equals( listName[index], listName[other] ) );
        }
    }
}

/**
 * @brief 보고가 "무엇을 보내면 되는지" 를 적고, 쓰지 않은 덤프는 적지 않는다 — 본문은 Windows · POSIX 가 한 곳에서 만든다.
 */
SW_TEST_CASE_F( CrashReportTest, ReportListsFilesToSendAndSkipsTheDumpWhenThereIsNone )
{
    SW_EXPECT_LOG( "Crash.Report" ); // 보고 본문은 오류 로그로도 남는다
    SW_REQUIRE_FALSE( useReportFolder( "reports" ).empty() );

    utf8 arrContextPath[constant::buffer::kMax1024]{};
    utf8 arrStackPath[constant::buffer::kMax1024]{};
    utf8 arrDumpPath[constant::buffer::kMax1024]{};
    _handler.makeReportPath( arrContextPath, constant::buffer::kMax1024, "txt" );
    _handler.makeReportPath( arrStackPath, constant::buffer::kMax1024, "stack.txt" );
    _handler.makeReportPath( arrDumpPath, constant::buffer::kMax1024, "dmp" );

    // 1) 덤프가 없을 때 — 문맥과 스택 파일만 적혀야 한다.
    _handler.writeReport( "unit test fault", reinterpret_cast<const void*>( 0x1234ull ), nullptr, false );

    string text;
    SW_REQUIRE_TRUE( readReportFile( "stack.txt", text ) );

    SW_EXPECT_TRUE( text.find( "unit test fault" ) != string::npos );
    SW_EXPECT_TRUE( text.find( "crash report files" ) != string::npos );
    SW_EXPECT_TRUE( text.find( arrContextPath ) != string::npos );
    SW_EXPECT_TRUE_MSG( text.find( arrStackPath ) != string::npos, "the stack file is missing from the list - the file with the stack would not be sent" );
    SW_EXPECT_TRUE_MSG( text.find( arrDumpPath ) == string::npos, "the list names a minidump that was never written" );

    // 2) 덤프를 썼을 때 — 그때만 덤프 경로가 붙는다.
    _handler.writeReport( "unit test fault", reinterpret_cast<const void*>( 0x1234ull ), nullptr, true );

    SW_REQUIRE_TRUE( readReportFile( "stack.txt", text ) );
    SW_EXPECT_TRUE( text.find( arrDumpPath ) != string::npos );
}

/**
 * @brief 세션 ID 는 한 프로세스에서 하나이고 보고 경로에 들어간다 — 고객이 보낸 덤프와 로그가 같은 실행의 것인지 확인하는 유일한 길이다.
 */
SW_TEST_CASE_F( CrashReportTest, SessionIDIsStableAndAppearsInReportPaths )
{
    const utf8* pFirst  = Process::getSessionID();
    const utf8* pSecond = Process::getSessionID();

    SW_REQUIRE_NOT_NULL( pFirst );
    SW_EXPECT_EQUAL( string( pFirst ), string( pSecond ) );

    const string folder = useReportFolder( "reports" );
    SW_REQUIRE_FALSE( folder.empty() );

    utf8 arrPath[constant::buffer::kMax1024]{};
    _handler.makeReportPath( arrPath, constant::buffer::kMax1024, "dmp" );

    const string path{ arrPath };
    SW_EXPECT_TRUE( path.find( folder ) != string::npos );
    SW_EXPECT_TRUE( path.find( pFirst ) != string::npos );
    SW_EXPECT_TRUE( path.find( ".dmp" ) != string::npos );
}

/**
 * @brief 빵부스러기 — 최근 32 줄만 오래된 것부터 남고(긴 줄은 잘린다), 크래시 문맥과 함께 `breadcrumbs.txt` 로 쓰인다(할당 없이 쓰는 고정 고리).
 */
SW_TEST_CASE_F( CrashReportTest, BreadcrumbsKeepTheLatestLinesInOrder )
{
    SW_REQUIRE_FALSE( useReportFolder( "reports" ).empty() );
    for ( uint32 index = 0; index < 40; ++index )
    {
        StringBuilder<constant::buffer::kMax64> line;
        line.appendFormat( "event %#", index );
        _handler.addBreadcrumb( line.view() );
    }
    _handler.addBreadcrumb( string( 400, 'z' ) );

    _handler.writeContextFile( "breadcrumb test", nullptr, 1, 2 );
    string text;
    SW_REQUIRE_TRUE( readReportFile( "breadcrumbs.txt", text ) );
    SW_EXPECT_TRUE( text.find( "event 8\n" ) == string::npos );
    SW_EXPECT_TRUE( text.find( "event 9\n" ) != string::npos );
    SW_EXPECT_TRUE( text.find( "event 9\n" ) < text.find( "event 39\n" ) );
    // 긴 줄은 칸 길이에 맞게 잘리고 끝에 잘림 표지가 붙는다(`assignTruncated`). 앞뒤 줄바꿈까지 대조해 z 수가 정확한지 본다.
    string truncatedLine( 1, '\n' );
    truncatedLine.append( CrashBreadcrumbRing::kMaxLength - string_view{ constant::log::kTruncatedMarker }.size(), 'z' );
    truncatedLine.append( constant::log::kTruncatedMarker );
    truncatedLine += '\n';
    SW_EXPECT_TRUE( text.find( truncatedLine ) != string::npos );
    uint32 lineCount = 0;
    for ( const utf8 character : text )
    {
        lineCount += character == '\n' ? 1u : 0u;
    }
    SW_EXPECT_EQUAL( CrashBreadcrumbRing::kMaxBreadcrumb, lineCount );
}

// 새니타이저는 치명 시그널 · 예외 필터를 제가 쥔다 — 그 구성에서는 짓지 않는다(`TestCrashInjector.cpp` 와 같다).
#if defined( SW_PLATFORM_WINDOWS ) && !defined( SW_SANITIZER_ADDRESS ) && !defined( SW_SANITIZER_THREAD )
namespace
{
    /** @brief 필터에 넘길 가짜 예외의 코드입니다(사용자 정의 코드 — 접근 위반 · C++ 예외로 읽히지 않는다). */
    constexpr DWORD kProbeExceptionCode = 0xE0535710;
} // namespace

/**
 * @brief 보고를 남긴 크래시는 예외 필터가 `EXCEPTION_EXECUTE_HANDLER` 로 끝낸다 — OS 의 기본 처리(Windows 오류 보고)로 넘기지 않는다.
 * @details 넘기면(`EXCEPTION_CONTINUE_SEARCH`) WER 이 같은 크래시를 한 번 더 덤프하는 동안 죽는 프로세스가 붙들린다. 죽음을 확인하는 자식 케이스 하나가
 *          덜 바쁠 때 4~7 초, 검증이 겹쳐 돌 때 26~54 초를 거기서 썼다. 답은 걸린 필터를 가짜 예외로 직접 불러 본다 — 죽지 않고, 걸린 시간에 기대지 않는다.
 *          이 케이스만 처리기를 설치한다(앱의 처리기 위에 쌓여 보고가 케이스 폴더에 남고, 소멸자가 뗀다).
 */
SW_TEST_CASE_F( CrashReportTest, FilterEndsAReportedCrashWithoutPassingItOn )
{
    SW_EXPECT_LOG( "Crash.Report" ); // 보고 본문은 오류 로그로도 남는다
    SW_REQUIRE_FALSE( useReportFolder( "filter" ).empty() );
    _handler.install();

    // 걸린 최상위 필터를 읽는 API 가 없다 — 비웠다가 바로 되돌려 받는다.
    const LPTOP_LEVEL_EXCEPTION_FILTER pfnFilter = ::SetUnhandledExceptionFilter( nullptr );
    ::SetUnhandledExceptionFilter( pfnFilter );
    SW_REQUIRE_TRUE( pfnFilter != nullptr );

    CONTEXT context{};
    ::RtlCaptureContext( &context ); // 보고가 이 자리부터 스택을 따라간다
    EXCEPTION_RECORD record{};
    record.ExceptionCode  = kProbeExceptionCode;
    record.ExceptionFlags = EXCEPTION_NONCONTINUABLE;
    EXCEPTION_POINTERS pointers{ &record, &context };

    const LONG answer = pfnFilter( &pointers );
    SW_EXPECT_TRUE_MSG( answer == EXCEPTION_EXECUTE_HANDLER, "필터가 보고를 남긴 크래시를 OS 로 넘겼다 - Windows 오류 보고가 같은 크래시를 다시 덤프하는 동안 죽는 프로세스가 붙들린다" );

    // 보고를 남겼기에 끝낸 것이다(남기지 못한 크래시는 이전 필터로 넘긴다).
    string text;
    SW_EXPECT_TRUE( readReportFile( "stack.txt", text ) && text.find( "CRASH" ) != string::npos );
    utf8 arrDumpPath[constant::buffer::kMax1024]{};
    _handler.makeReportPath( arrDumpPath, constant::buffer::kMax1024, "dmp" );
    FileStat dumpStat{};
    SW_EXPECT_TRUE( FileUtil::tryGetFileStat( FileUtil::toDiskPath( arrDumpPath ), dumpStat ) && dumpStat._sizeBytes > 0 );
}
#endif

SW_TEST_FILE_END()
