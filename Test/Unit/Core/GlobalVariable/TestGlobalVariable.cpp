// GlobalVariableManager — 등록 정보 · 값 수정 · 리셋 · 불리언 아닌 글 거절, 명령줄 연동(enum 은 열거자 이름만), 미등록 조회, 동시 읽기 · 쓰기, 찾은 포인터의 안정성, 등록 세대.
#include "pch.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/thread.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/Deadline.h"
#include "Core/Time/IClock.h"
#include "Core/Time/MonotonicClock.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Framework/ThreadTestAccess.h"
#include "Unit/Core/GlobalVariable/GlobalVariableManagerTestAccess.h"

SW_TEST_FILE_BEGIN( TestGlobalVariable )

namespace
{
    /** @brief 열쇠 없이 칸에 바로 쓰는 `storeBits( bits )` 를 밖에서 부를 수 있는지 봅니다(접근 검사도 대입 실패로 친다). */
    template <typename TStorage, typename = void>
    struct HasOpenStoreBits : std::false_type
    {
    };
    template <typename TStorage>
    struct HasOpenStoreBits<TStorage, std::void_t<decltype( std::declval<TStorage&>().storeBits( std::declval<int32>() ) )>> : std::true_type
    {
    };

    /**
     * @brief 지역 `GlobalVariableManager` 하나에 네 종류(불리언 · 정수 · 실수 · 문자열) 변수를 등록한 테스트 바탕입니다.
     * @details 프로세스의 매니저(Engine 이 든다)를 쓰지 않으므로 테스트끼리 값을 나누지 않습니다. 정의 매크로가 정적 등록자를 거쳐 기동 때
     *          등록되는 경로는 EngineTest 의 `GlobalVariableMacroTest` 가 봅니다.
     */
    struct GlobalVariableFixture
    {
        sw::GlobalVariableManager _manager;
        sw::GlobalString          _stringValue;
        sw::GlobalValue<float32>  _floatValue;
        sw::GlobalValue<int32>    _intValue;
        sw::GlobalValue<bool>     _bValue;
        uint8                     _bAllRegistered : 1;

        /** @brief 기본값으로 네 변수를 등록합니다. */
        GlobalVariableFixture()
            : _manager{}
            , _stringValue{ "InitialValue" }
            , _floatValue{ 45.0f }
            , _intValue{ 60 }
            , _bValue{ true }
            , _bAllRegistered{ SW_FALSE }
        {
            const bool bBoolRegistered   = sw::GlobalVariableManagerTestAccess::registerVariable( _manager, "gv_testBool", _bValue, true, "Unit Test Bool Global Variable" );
            const bool bIntRegistered    = sw::GlobalVariableManagerTestAccess::registerVariable( _manager, "gv_testInt", _intValue, int32{ 60 }, "Unit Test Int32 Global Variable" );
            const bool bFloatRegistered  = sw::GlobalVariableManagerTestAccess::registerVariable( _manager, "gv_testFloat", _floatValue, 45.0f, "Unit Test Float Global Variable" );
            const bool bStringRegistered = sw::GlobalVariableManagerTestAccess::registerVariable( _manager, "gv_testString", _stringValue, sw::string{ "InitialValue" }, "Unit Test String Global Variable" );
            _bAllRegistered              = bBoolRegistered && bIntRegistered && bFloatRegistered && bStringRegistered;
        }
    };

    /** @brief enum 변수 테스트의 열거 형식입니다. 이름(`TestMode`)은 등록 때 따로 주고, 글 파서는 테스트가 건다. */
    enum class TestMode : int32
    {
    };

    /** @brief enum 칸의 지금 값을 정수로 읽습니다. */
    int32 readMode( const sw::GlobalValue<TestMode>& variable )
    {
        return static_cast<int32>( static_cast<TestMode>( variable ) );
    }

    /** @brief 1 바이트 · 8 바이트 enum 칸의 폭 검사용 형식입니다. */
    enum class TestSmallMode : uint8
    {
    };
    enum class TestWideMode : int64
    {
    };

    /**
     * @brief `TestMode` 의 열거자 이름표 흉내입니다. 열거자는 0 · 1 · 2 이고 이름은 `Second`(2)만 둔다.
     * @details 숫자는 열거자인 값만 받는다(엔진의 `EnumInfo::tryParseText` 와 같은 규칙).
     */
    bool parseTestModeText( sw::string_view enumType, sw::string_view text, int64& outValue )
    {
        if ( enumType != "TestMode" )
            return false;
        if ( text == "Second" )
        {
            outValue = 2;
            return true;
        }
        int32      number{ 0 };
        const bool bNumber     = sw::StringUtil::parseInt( text, number );
        const bool bEnumerator = 0 <= number && number <= 2;
        if ( bNumber == false || bEnumerator == false )
            return false;
        outValue = number;
        return true;
    }
} // namespace

/**
 * @brief 등록하면 타입 · 설명 · 현재 값을 그대로 돌려준다
 */
SW_TEST_CASE( GlobalVariableTest, Registration )
{
    GlobalVariableFixture fixture;
    SW_REQUIRE_TRUE( fixture._bAllRegistered );

    sw::GlobalVariableInfo* pBoolInfo = fixture._manager.findVariable( "gv_testBool" );
    SW_REQUIRE_NOT_NULL( pBoolInfo );
    SW_EXPECT_TRUE( pBoolInfo->_type == sw::GlobalVariableType::Boolean );
    SW_EXPECT_TRUE( pBoolInfo->getValue<bool>() );
    SW_EXPECT_EQUAL( sw::string( "Unit Test Bool Global Variable" ), pBoolInfo->_description );
    SW_EXPECT_FALSE( pBoolInfo->_bTestOnly );

    sw::GlobalVariableInfo* pIntInfo = fixture._manager.findVariable( "gv_testInt" );
    SW_REQUIRE_NOT_NULL( pIntInfo );
    SW_EXPECT_TRUE( pIntInfo->_type == sw::GlobalVariableType::Int32 );
    SW_EXPECT_EQUAL( 60, pIntInfo->getValue<int32>() );

    sw::GlobalVariableInfo* pFloatInfo = fixture._manager.findVariable( "gv_testFloat" );
    SW_REQUIRE_NOT_NULL( pFloatInfo );
    SW_EXPECT_NEAR( 45.0f, pFloatInfo->getValue<float32>(), 1e-4f );

    sw::GlobalVariableInfo* pStrInfo = fixture._manager.findVariable( "gv_testString" );
    SW_REQUIRE_NOT_NULL( pStrInfo );
    SW_EXPECT_EQUAL( sw::string( "InitialValue" ), pStrInfo->getValueAsString() );

    sw::vector<sw::GlobalVariableInfo*> listVariable;
    fixture._manager.collectVariables( listVariable );
    SW_EXPECT_EQUAL( size_t{ 4 }, listVariable.size() );
    SW_EXPECT_LOG( "Registration.DuplicateName" ); // 이미 등록된 이름은 공용 겹침 줄을 남기고 거절한다(`DuplicateNamePolicy::Reject`)
    SW_EXPECT_FALSE( sw::GlobalVariableManagerTestAccess::registerVariable( fixture._manager, "gv_testInt", fixture._intValue, int32{ 0 }, "duplicate" ) );
}

/**
 * @brief 수정과 리셋
 */
SW_TEST_CASE( GlobalVariableTest, ModificationAndReset )
{
    GlobalVariableFixture fixture;
    SW_EXPECT_TRUE( fixture._manager.setValueFromString( "gv_testInt", "144" ) );
    SW_EXPECT_EQUAL( 144, static_cast<int32>( fixture._intValue ) );

    SW_EXPECT_TRUE( fixture._manager.setValueFromString( "gv_testBool", "false" ) );
    SW_EXPECT_FALSE( static_cast<bool>( fixture._bValue ) );

    SW_EXPECT_TRUE( sw::GlobalVariableManagerTestAccess::resetToDefault( fixture._manager, "gv_testInt" ) );
    SW_EXPECT_EQUAL( 60, static_cast<int32>( fixture._intValue ) );

    SW_EXPECT_TRUE( sw::GlobalVariableManagerTestAccess::resetToDefault( fixture._manager, "gv_testBool" ) );
    SW_EXPECT_TRUE( static_cast<bool>( fixture._bValue ) );
}

/**
 * @brief 불리언이 아닌 글은 불리언 변수를 바꾸지 않는다
 * @details 불리언도 정수 · 실수처럼 읽지 못하면 실패를 돌려주고 값은 그대로다(명령줄 적용은 실패를 경고한다). `parseBool( text, false )` 로
 *          무엇이든 받으면 `-gv_x=ture` · 프리셋의 "enabled" 가 조용히 그 변수를 끈다.
 */
SW_TEST_CASE( GlobalVariableTest, BooleanTextThatIsNotABooleanIsRefused )
{
    GlobalVariableFixture      fixture;
    sw::GlobalVariableManager& manager = fixture._manager;
    SW_REQUIRE_TRUE( sw::GlobalVariableManagerTestAccess::resetToDefault( manager, "gv_testBool" ) );
    SW_EXPECT_FALSE( manager.setValueFromString( "gv_testBool", "ture" ) );
    SW_EXPECT_TRUE( static_cast<bool>( fixture._bValue ) );
    SW_EXPECT_TRUE( manager.setValueFromString( "gv_testBool", "Off" ) );
    SW_EXPECT_FALSE( static_cast<bool>( fixture._bValue ) );
    SW_EXPECT_TRUE( sw::GlobalVariableManagerTestAccess::resetToDefault( manager, "gv_testBool" ) );
}

/**
 * @brief 직접 타입별 값 수정 및 리셋
 */
SW_TEST_CASE( GlobalVariableTest, DirectValueModificationAndReset )
{
    GlobalVariableFixture   fixture;
    sw::GlobalVariableInfo* pBoolInfo = fixture._manager.findVariable( "gv_testBool" );
    SW_REQUIRE_NOT_NULL( pBoolInfo );
    SW_EXPECT_TRUE( pBoolInfo->setValue<bool>( false ) );
    SW_EXPECT_FALSE( static_cast<bool>( fixture._bValue ) );
    pBoolInfo->resetToDefault();
    SW_EXPECT_TRUE( static_cast<bool>( fixture._bValue ) );

    sw::GlobalVariableInfo* pIntInfo = fixture._manager.findVariable( "gv_testInt" );
    SW_REQUIRE_NOT_NULL( pIntInfo );
    SW_EXPECT_TRUE( pIntInfo->setValue<int32>( 999 ) );
    SW_EXPECT_EQUAL( 999, static_cast<int32>( fixture._intValue ) );
    pIntInfo->resetToDefault();
    SW_EXPECT_EQUAL( 60, static_cast<int32>( fixture._intValue ) );

    sw::GlobalVariableInfo* pFloatInfo = fixture._manager.findVariable( "gv_testFloat" );
    SW_REQUIRE_NOT_NULL( pFloatInfo );
    SW_EXPECT_TRUE( pFloatInfo->setValue<float32>( 123.5f ) );
    SW_EXPECT_NEAR( 123.5f, static_cast<float32>( fixture._floatValue ), 1e-4f );
    pFloatInfo->resetToDefault();
    SW_EXPECT_NEAR( 45.0f, static_cast<float32>( fixture._floatValue ), 1e-4f );

    sw::GlobalVariableInfo* pStrInfo = fixture._manager.findVariable( "gv_testString" );
    SW_REQUIRE_NOT_NULL( pStrInfo );
    SW_EXPECT_TRUE( pStrInfo->setValue<sw::string_view>( "ModifiedStr" ) );
    SW_EXPECT_EQUAL( sw::string( "ModifiedStr" ), fixture._stringValue.get() );
    pStrInfo->resetToDefault();
    SW_EXPECT_EQUAL( sw::string( "InitialValue" ), fixture._stringValue.get() );
}

/**
 * @brief 커맨드라인 연동
 */
SW_TEST_CASE( GlobalVariableTest, CommandLineIntegration )
{
    GlobalVariableFixture fixture;
    // 부분 CommandLine 에서 GlobalVariableManager::updateFromCommandLine 을 쓰지 않는다.
    // CLI 맵에 GV 이름이 없으면 tryGetArgument 가 assert 한다.
    // 테스트 대상 변수만 파싱한 뒤 setValueFromString 으로 적용한다.
    sw::CommandLine cmd;
    cmd.initialize();
    cmd.addArgument<int32>( { "gv_testInt" }, int32{ 60 } );
    cmd.addArgument<sw::string>( { "gv_testString" }, sw::string( "InitialValue" ) );

    utf8  argument0[] = "CoreUtilityTest";
    utf8  argument1[] = "gv_testInt=777";
    utf8  argument2[] = "gv_testString=FromCLI";
    utf8* argv[]      = { reinterpret_cast<utf8*>( argument0 ), reinterpret_cast<utf8*>( argument1 ), reinterpret_cast<utf8*>( argument2 ) };
    cmd.parse( 3, argv, sw::test::TestRunner::makeScratchPath( "base" ) );

    int32 parsedInt{ 0 };
    SW_EXPECT_TRUE( cmd.tryGetArgument( "gv_testInt", parsedInt ) );
    SW_EXPECT_EQUAL( 777, parsedInt );

    sw::string parsedString;
    SW_EXPECT_TRUE( cmd.tryGetArgument( "gv_testString", parsedString ) );
    SW_EXPECT_EQUAL( sw::string( "FromCLI" ), parsedString );

    SW_EXPECT_TRUE( cmd.getParseErrors().empty() );
    SW_EXPECT_TRUE( fixture._manager.setValueFromString( "gv_testInt", sw::to_string( parsedInt ) ) );
    SW_EXPECT_TRUE( fixture._manager.setValueFromString( "gv_testString", parsedString ) );
    SW_EXPECT_EQUAL( 777, static_cast<int32>( fixture._intValue ) );
    SW_EXPECT_EQUAL( sw::string( "FromCLI" ), fixture._stringValue.get() );
}

/**
 * @brief enum 변수는 명령줄에서 열거자 이름을 받고, 모르는 이름이면 적용을 실패로 알린다
 * @details 명령줄은 리플렉션보다 먼저 파싱되므로 이름은 받아 두었다가 파서가 걸린 뒤 적용한다(`applyPendingEnumText`). 숫자만 받으면
 *          `-gv_rhiBackend=Vulkan` 이 경고 한 줄과 함께 기본 백엔드로 돈다.
 */
SW_TEST_CASE( GlobalVariableTest, EnumTakesEnumeratorNamesFromTheCommandLine )
{
    SW_EXPECT_LOG( "GlobalVariable.EnumTextNotApplied" ); // 모르는 열거자 이름(Bogus)을 오류로 알린다
    sw::GlobalVariableManager manager;
    sw::GlobalValue<TestMode> namedValue{ TestMode{} };
    sw::GlobalValue<TestMode> unknownValue{ TestMode{} };
    SW_REQUIRE_TRUE( sw::GlobalVariableManagerTestAccess::registerVariable( manager, "gv_testEnumByName", namedValue, int32{ 0 }, "", "TestMode" ) );
    SW_REQUIRE_TRUE( sw::GlobalVariableManagerTestAccess::registerVariable( manager, "gv_testEnumUnknown", unknownValue, int32{ 0 }, "", "TestMode" ) );

    sw::CommandLine cmd;
    cmd.initialize();
    manager.registerToCommandLine( &cmd );
    utf8  argument0[] = "CoreTest";
    utf8  argument1[] = "gv_testEnumByName=Second";
    utf8  argument2[] = "gv_testEnumUnknown=Bogus";
    utf8* argv[]      = { argument0, argument1, argument2 };
    cmd.parse( 3, argv, sw::test::TestRunner::makeScratchPath( "base" ) );
    manager.updateFromCommandLine( &cmd );
    SW_EXPECT_EQUAL( 0, readMode( namedValue ) ); // 파서가 걸리기 전에는 이름을 적용하지 않는다

    // 파서는 이 매니저의 것이라 되돌릴 일이 없다(매니저가 사라지면 함께 사라진다).
    manager.setEnumTextParser( SW_DELEGATE_FUNCTION( sw::GlobalVariableEnumTextParser, parseTestModeText ) );

    SW_EXPECT_FALSE( manager.applyPendingEnumText() ); // Bogus
    SW_EXPECT_EQUAL( 2, readMode( namedValue ) );
    SW_EXPECT_EQUAL( 0, readMode( unknownValue ) );
    SW_EXPECT_TRUE( manager.applyPendingEnumText() ); // 한 번 적용하면 비운다

    // 콘솔 · 에디터 입력도 같은 이름과 숫자를 받되, 숫자는 열거자인 값만 받는다.
    SW_EXPECT_TRUE( manager.setValueFromString( "gv_testEnumUnknown", "Second" ) );
    SW_EXPECT_EQUAL( 2, readMode( unknownValue ) );
    SW_EXPECT_TRUE( manager.setValueFromString( "gv_testEnumUnknown", "1" ) );
    SW_EXPECT_EQUAL( 1, readMode( unknownValue ) );
    SW_EXPECT_FALSE( manager.setValueFromString( "gv_testEnumUnknown", "Bogus" ) );
    SW_EXPECT_FALSE( manager.setValueFromString( "gv_testEnumUnknown", "7" ) ); // 열거자가 아닌 숫자
    sw::GlobalVariableInfo* pUnknownInfo = manager.findVariable( "gv_testEnumUnknown" );
    SW_REQUIRE_NOT_NULL( pUnknownInfo );
    SW_EXPECT_FALSE( pUnknownInfo->setValue<int32>( 7 ) ); // 숫자로 쓰는 길(사용자 설정의 선택지 순번)도 같다
    SW_EXPECT_EQUAL( 1, readMode( unknownValue ) );
    SW_EXPECT_TRUE( pUnknownInfo->setValue<int32>( 2 ) );
    SW_EXPECT_EQUAL( 2, readMode( unknownValue ) );
}

/**
 * @brief enum 칸에 담기지 않는 숫자는 거절하고 값을 바꾸지 않는다 — 1 바이트 칸의 257 이 1 로 잘려 다른 열거자가 되지 않는다. 8 바이트 칸은 int32 로 자르지 않는다.
 * @details 열거자 이름표를 걸지 않은 매니저라 숫자는 열거자인지 보지 않고 폭만 본다.
 */
SW_TEST_CASE( GlobalVariableTest, EnumRejectsNumbersOutsideTheStorageWidth )
{
    sw::GlobalVariableManager      manager;
    sw::GlobalValue<TestSmallMode> smallValue{ TestSmallMode{} };
    sw::GlobalValue<TestWideMode>  wideValue{ TestWideMode{} };
    SW_REQUIRE_TRUE( sw::GlobalVariableManagerTestAccess::registerVariable( manager, "gv_testEnumSmall", smallValue, int32{ 0 }, "", "TestSmallMode" ) );
    SW_REQUIRE_TRUE( sw::GlobalVariableManagerTestAccess::registerVariable( manager, "gv_testEnumWide", wideValue, int32{ 0 }, "", "TestWideMode" ) );

    SW_EXPECT_TRUE( manager.setValueFromString( "gv_testEnumSmall", "255" ) );
    SW_EXPECT_EQUAL( 255, static_cast<int32>( static_cast<TestSmallMode>( smallValue ) ) );
    SW_EXPECT_FALSE( manager.setValueFromString( "gv_testEnumSmall", "257" ) );
    SW_EXPECT_FALSE( manager.setValueFromString( "gv_testEnumSmall", "-1" ) );
    SW_EXPECT_EQUAL( 255, static_cast<int32>( static_cast<TestSmallMode>( smallValue ) ) );

    SW_EXPECT_TRUE( manager.setValueFromString( "gv_testEnumWide", "8589934592" ) ); // 2^33
    sw::GlobalVariableInfo* pWideInfo = manager.findVariable( "gv_testEnumWide" );
    SW_REQUIRE_NOT_NULL( pWideInfo );
    SW_EXPECT_EQUAL( int64{ 8589934592 }, pWideInfo->getEnumValue() );
    SW_EXPECT_EQUAL( sw::string( "8589934592" ), pWideInfo->getValueAsString() );
}

/**
 * @brief enum 변수는 명령줄에서 숫자를 오류로 거절하고, 값을 바꾸지 않는다
 * @details 숫자는 열거자 순서가 바뀌면 뜻이 달라지고 변수 크기를 넘으면 잘려 다른 열거자가 된다. 에디터 · 프리셋이 쓰는 `setValueFromString` 은 숫자를 계속 받는다.
 */
SW_TEST_CASE( GlobalVariableTest, EnumRejectsNumbersOnTheCommandLine )
{
    SW_EXPECT_LOG( "GlobalVariable.EnumTextNotApplied" ); // 명령줄의 숫자를 오류로 알린다
    sw::GlobalVariableManager manager;
    sw::GlobalValue<TestMode> numberValue{ TestMode{} };
    SW_REQUIRE_TRUE( sw::GlobalVariableManagerTestAccess::registerVariable( manager, "gv_testEnumNumber", numberValue, int32{ 0 }, "", "TestMode" ) );

    sw::CommandLine cmd;
    cmd.initialize();
    manager.registerToCommandLine( &cmd );
    utf8  argument0[] = "CoreTest";
    utf8  argument1[] = "gv_testEnumNumber=2";
    utf8* argv[]      = { argument0, argument1 };
    cmd.parse( 2, argv, sw::test::TestRunner::makeScratchPath( "base" ) );
    manager.updateFromCommandLine( &cmd );
    SW_EXPECT_EQUAL( 0, readMode( numberValue ) ); // 숫자는 파서가 없어도 있어도 바로 적용하지 않는다

    manager.setEnumTextParser( SW_DELEGATE_FUNCTION( sw::GlobalVariableEnumTextParser, parseTestModeText ) );
    SW_EXPECT_FALSE( manager.applyPendingEnumText() );
    SW_EXPECT_EQUAL( 0, readMode( numberValue ) );

    sw::GlobalVariableInfo* pInfo = manager.findVariable( "gv_testEnumNumber" );
    SW_REQUIRE_NOT_NULL( pInfo );
    const sw::expected<void> number = pInfo->setValueFromCommandLine( "1" );
    SW_REQUIRE_FALSE( number.has_value() );
    SW_EXPECT_TRUE( number.error().type() == sw::ErrorType::InvalidArgument ); // 거절은 이유와 함께 돌아온다
    SW_EXPECT_EQUAL( 0, readMode( numberValue ) );
    const sw::expected<void> unknownName = pInfo->setValueFromCommandLine( "NoSuchMode" ); // 파서가 이름을 받지 않는다
    SW_REQUIRE_FALSE( unknownName.has_value() );
    SW_EXPECT_FALSE( unknownName.error().message().empty() );
    SW_EXPECT_EQUAL( 0, readMode( numberValue ) );
    SW_EXPECT_TRUE( pInfo->setValueFromString( "1" ) ); // 안쪽 글(에디터 · 프리셋)은 숫자를 받는다
    SW_EXPECT_EQUAL( 1, readMode( numberValue ) );
}

/**
 * @brief 미등록 변수 조회 및 안전성 검증
 */
SW_TEST_CASE( GlobalVariableTest, NonExistentVariableHandling )
{
    GlobalVariableFixture   fixture;
    sw::GlobalVariableInfo* pMissing = fixture._manager.findVariable( "gv_nonExistentVariable" );
    SW_EXPECT_NULL( pMissing );

    SW_EXPECT_FALSE( fixture._manager.setValueFromString( "gv_nonExistentVariable", "123" ) );
    SW_EXPECT_FALSE( sw::GlobalVariableManagerTestAccess::resetToDefault( fixture._manager, "gv_nonExistentVariable" ) );
}

/**
 * @brief 멀티스레드 환경에서 문자열 전역 변수 동시 읽기/쓰기 스레드 안전성 검증
 * @details 읽는 스레드가 늦게 뜨면 쓰기 1000 번이 먼저 끝나 읽기가 한 번도 겹치지 않는다 — 그러면 아무것도 테스트하지 않고 통과한다.
 *          읽는 쪽이 돌기 시작한 뒤에 쓰고, 쓰는 동안 겹친 읽기를 세어 모자라면 더 쓰며, 겹친 횟수를 단언한다(`FileTest.ReadersNeverObserveHalfWrittenFile` 와 같은 모양).
 */
// 안쪽 대기(읽기 시작 10 초 + 겹친 읽기 60 초)보다 케이스 시한이 길어야 한다 — 기본 30 초면 부하에서 제 시한에 닿기 전에 실행기가 끊었다.
SW_TEST_CASE( GlobalVariableTest, MultithreadedStringReadWriteThreadSafety, ._pTags = "slow", ._timeout = sw::Duration::fromSeconds( 120 ) )
{
    GlobalVariableFixture   fixture;
    sw::GlobalVariableInfo* pStrInfo = fixture._manager.findVariable( "gv_testString" );
    SW_REQUIRE_NOT_NULL( pStrInfo );

    sw::atomic<bool>   bWriterDone{ false };
    sw::atomic<uint32> readCount{ 0 };
    sw::atomic<uint32> badReadCount{ 0 };
    sw::thread         reader( sw::ThreadTestAccess::getKey(), "TestWorker", [&]()
            {
        while ( bWriterDone.load( std::memory_order_acquire ) == false )
        {
            const sw::string currentText = pStrInfo->getValueAsString();
            if ( currentText.find( "Value_" ) == sw::string::npos && currentText != "InitialValue" )
                badReadCount.fetch_add( 1 );
            readCount.fetch_add( 1 );
        }
    } );

    // 읽는 쪽이 돌기 시작한 뒤에 쓴다(위 설명).
    (void)sw::test::TestRunner::waitUntil( [&readCount]() { return readCount.load() != 0; } ); // 판정은 아래 겹친 읽기 수다
    const uint32 readBeforeWrite = readCount.load();

    // 쓰는 동안 겹친 읽기가 충분해야 한다 — 1000 번을 쓰고도 모자라면 읽기가 채워질 때까지 더 쓴다.
    // 끝나는 조건은 쓴 횟수가 아니라 읽기의 진행이다(횟수 상한이면 -j 부하에서 읽는 스레드가 못 돌 때 쓰기가 먼저 바닥나 읽기가 0 이었다).
    // 읽는 스레드가 CPU 를 얻도록 쓸 때마다 양보하고, 멈춘 읽기를 잡는 그물은 시각 상한(실패로 보고)이다.
    constexpr uint32   kMinOverlappedRead = 100;
    const sw::Deadline overlapDeadline    = sw::Deadline::after( sw::ClockReference::realTime(), sw::Duration::fromMilliseconds( 60000 ) );
    for ( uint32 iter = 0;; ++iter )
    {
        const bool bEnoughWrites = iter >= 1000;
        const bool bEnoughReads  = readCount.load() - readBeforeWrite >= kMinOverlappedRead;
        const bool bOverlapOver  = bEnoughReads || overlapDeadline.isExpired();
        if ( bEnoughWrites && bOverlapOver )
            break;
        sw::StringBuilder<sw::constant::buffer::kMax256> textBuilder;
        textBuilder.appendFormat( "Value_%#", iter );
        (void)fixture._manager.setValueFromString( "gv_testString", textBuilder.toString() );
        sw::ThreadUtil::yield();
    }
    const uint32 overlappedRead = readCount.load() - readBeforeWrite;
    bWriterDone.store( true, std::memory_order_release );
    reader.join();

    SW_EXPECT_EQUAL( 0u, badReadCount.load() );
    SW_EXPECT_TRUE_MSG( overlappedRead >= kMinOverlappedRead, "읽기가 쓰기와 거의 겹치지 않았다 — 아무것도 테스트하지 않은 것이다" );
}

/**
 * @brief 다른 스레드가 `GlobalString` 값을 바꾸는 동안 읽은 사본(`get`)은 늘 온전한 한 값이다
 * @details 코드가 전역 글 변수를 읽는 길은 `get` 하나다(참조 · 뷰를 내주지 않는다 — 직접 참조는 컴파일이 막는다). 두 값은 작은 글 최적화를 넘는 길이라
 *          쓸 때마다 버퍼를 다시 잡는다 — 잠금 없이 읽으면 해제된 버퍼나 반쯤 쓴 글을 본다. 쓰는 스레드가 돈 뒤에 읽고, 읽는 동안 쓰기가 겹친 횟수를 단언한다.
 */
SW_TEST_CASE( GlobalVariableTest, GlobalStringCopyStaysWholeWhileAnotherThreadWrites, ._timeout = sw::Duration::fromSeconds( 120 ) )
{
    const sw::string kFirst( 96, 'A' );
    const sw::string kSecond( 160, 'B' );
    sw::GlobalString value;
    value.set( kFirst );

    sw::atomic<bool>   bReaderDone{ false };
    sw::atomic<uint32> writeCount{ 0 };
    sw::thread         writer( sw::ThreadTestAccess::getKey(), "TestWorker", [&]()
            {
        for ( uint32 iter = 0; bReaderDone.load( std::memory_order_acquire ) == false; ++iter )
        {
            value.set( ( iter & 1u ) == 0u ? kSecond : kFirst );
            writeCount.fetch_add( 1 );
            sw::ThreadUtil::yield();
        }
    } );

    (void)sw::test::TestRunner::waitUntil( [&writeCount]() { return writeCount.load() != 0; } ); // 판정은 아래 겹친 쓰기 수다
    const uint32 writeBeforeRead = writeCount.load();

    constexpr uint32   kMinOverlappedWrite = 100;
    const sw::Deadline overlapDeadline     = sw::Deadline::after( sw::ClockReference::realTime(), sw::Duration::fromMilliseconds( 60000 ) );
    uint32             badReadCount        = 0;
    for ( uint32 iter = 0;; ++iter )
    {
        const bool bEnoughReads  = iter >= 2000;
        const bool bEnoughWrites = writeCount.load() - writeBeforeRead >= kMinOverlappedWrite;
        const bool bOverlapOver  = bEnoughWrites || overlapDeadline.isExpired();
        if ( bEnoughReads && bOverlapOver )
            break;
        const sw::string copy = value.get();
        if ( copy != kFirst && copy != kSecond )
            ++badReadCount;
    }
    const uint32 overlappedWrite = writeCount.load() - writeBeforeRead;
    bReaderDone.store( true, std::memory_order_release );
    writer.join();

    SW_EXPECT_EQUAL( 0u, badReadCount );
    SW_EXPECT_TRUE_MSG( overlappedWrite >= kMinOverlappedWrite, "쓰기가 읽기와 거의 겹치지 않았다 — 아무것도 테스트하지 않은 것이다" );
}

/** @brief [GlobalVariableTest] `GlobalString` 의 세대는 값을 쓸 때마다 오른다 — 사본을 캐시한 쪽이 글 대신 세대만 견준다 */
SW_TEST_CASE( GlobalVariableTest, GlobalStringGenerationRisesOnEveryWrite )
{
    sw::GlobalString value( "a" );
    const uint32     first = value.getGeneration();
    value.set( "b" );
    const uint32 afterChange = value.getGeneration();
    SW_EXPECT_TRUE( afterChange != first );
    value.set( "b" ); // 같은 글이라도 쓰기는 쓰기다 — 캐시가 다시 읽을 뿐 틀리지 않는다
    SW_EXPECT_TRUE( value.getGeneration() != afterChange );
    SW_EXPECT_EQUAL( sw::string( "b" ), value.get() );
}

/**
 * @brief `findVariable` 이 준 포인터는 다른 변수를 등록·해제해도 살아 있다
 * @details 패널은 이름을 훑어 포인터를 모아 두었다가 한 번에 그린다 — 헤더가 권하는 사용법이다.
 *          그런데 `sw::unordered_map` 은 밀집 배열이라 삽입하면 재할당으로 모든 원소가, 삭제하면
 *          swap-and-pop 으로 마지막 원소가 옮겨 간다. 값을 그대로 담고 그 주소를 내주면 그 포인터가
 *          조용히 다른 변수를 가리키거나 죽은 자리를 가리킨다. 그래서 값을 `unique_ptr` 로 든다.
 */
SW_TEST_CASE( GlobalVariableTest, FoundPointerSurvivesOtherRegistrations )
{
    sw::GlobalVariableManager gvm;

    sw::GlobalValue<int32> watched{ 11 };
    SW_REQUIRE_TRUE( sw::GlobalVariableManagerTestAccess::registerVariable( gvm, "gv_watched", watched, int32{ 11 }, "" ) );

    sw::GlobalVariableInfo* pWatched = gvm.findVariable( "gv_watched" );
    SW_REQUIRE_NOT_NULL( pWatched );

    // 맵을 여러 번 재할당시킨다 — 값이 밀집 배열 안에 있었다면 pWatched 는 여기서 죽는다.
    constexpr size_t                                     kFillCount = 256;
    sw::vector<sw::unique_ptr<sw::GlobalValue<int32>>> listStorage;
    for ( size_t fillIndex = 0; fillIndex < kFillCount; ++fillIndex )
    {
        sw::StringBuilder<sw::constant::buffer::kMax256> nameBuilder;
        nameBuilder.appendFormat( "gv_filler%#", fillIndex );
        const sw::string name{ nameBuilder.view() };
        listStorage.push_back( sw::make_unique<sw::GlobalValue<int32>>( 0 ) );
        SW_REQUIRE_TRUE( sw::GlobalVariableManagerTestAccess::registerVariable( gvm, name, *listStorage.back(), int32{ 0 }, "" ) );
    }

    SW_EXPECT_TRUE_MSG( pWatched == gvm.findVariable( "gv_watched" ),
                        "등록을 반복했더니 같은 변수의 주소가 바뀌었다 — 먼저 받아 둔 포인터가 죽는다" );
    SW_EXPECT_EQUAL( sw::string( "gv_watched" ), pWatched->_name );
    SW_EXPECT_EQUAL( 11, pWatched->getValue<int32>() );

    // 모듈 언로드가 하는 일 — 다른 변수들을 걷어낸다. swap-and-pop 이 도는 자리다.
    gvm.unregisterVariablesByModule( "" );

    // 위 등록들은 모듈 이름이 비어 있어 전부 걷힌다. 걷힌 뒤에는 없어야 한다.
    SW_EXPECT_TRUE( gvm.findVariable( "gv_watched" ) == nullptr );
    sw::vector<sw::GlobalVariableInfo*> listRemaining;
    gvm.collectVariables( listRemaining );
    SW_EXPECT_TRUE( listRemaining.empty() );
}

/**
 * @brief 등록 세대는 등록과 모듈 해제에서만 오르고 값 변경에서는 그대로다 — 목록을 캐시하는 전역 변수 창이 이것만 보고 다시 짓는다.
 */
SW_TEST_CASE( GlobalVariableTest, RegistrationGenerationTracksRegisterAndUnload )
{
    sw::GlobalVariableManager gvm;
    const uint64              generationEmpty = gvm.getRegistrationGeneration();

    sw::GlobalValue<int32> gameValue{ 1 };
    sw::GlobalValue<int32> coreValue{ 2 };
    SW_REQUIRE_TRUE( sw::GlobalVariableManagerTestAccess::registerVariable( gvm, "gv_genGame", gameValue, int32{ 1 }, "", "", "Game" ) );
    SW_REQUIRE_TRUE( sw::GlobalVariableManagerTestAccess::registerVariable( gvm, "gv_genCore", coreValue, int32{ 2 }, "" ) );
    const uint64 generationRegistered = gvm.getRegistrationGeneration();
    SW_EXPECT_TRUE( generationRegistered > generationEmpty );

    sw::vector<sw::GlobalVariableInfo*> listVariable;
    gvm.collectVariables( listVariable );
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( listVariable.size() ) );

    SW_REQUIRE_TRUE( gvm.setValueFromString( "gv_genGame", "7" ) );
    SW_EXPECT_EQUAL( generationRegistered, gvm.getRegistrationGeneration() );

    gvm.unregisterVariablesByModule( "Game" );
    SW_EXPECT_TRUE( gvm.getRegistrationGeneration() > generationRegistered );
    gvm.collectVariables( listVariable );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( listVariable.size() ) );
    SW_EXPECT_EQUAL( sw::string( "gv_genCore" ), listVariable[0]->_name );
}

/**
 * @brief 명령줄 파싱 뒤에 등록한 모듈 변수의 보류 값이 형식에 맞지 않으면 경고하고, 그 경고는 관리자 잠금 밖에서 남긴다
 * @details 관리자 잠금은 잎 잠금이다. 잠금을 쥔 채 경고를 남기면 검사 구성의 로그 백엔드가 "Logged while holding a sw::mutex" 로 단언한다.
 */
SW_TEST_CASE( GlobalVariableTest, ModulePendingValueOfWrongTypeWarnsOutsideTheLock )
{
    SW_EXPECT_LOG( "GlobalVariableManager.Ignored" ); // 정수 변수에 글을 줬다
    sw::GlobalVariableManager manager;
    sw::CommandLine           cmd;
    cmd.initialize();
    manager.registerToCommandLine( &cmd );
    utf8  argument0[] = "CoreTest";
    utf8  argument1[] = "-gv_testModuleLate=notANumber";
    utf8  argument2[] = "-gv_testModuleLateGood=5";
    utf8* argv[]      = { argument0, argument1, argument2 };
    cmd.parse( 3, argv, sw::test::TestRunner::makeScratchPath( "base" ) );

    sw::GlobalValue<int32> lateValue{ 1 };
    sw::GlobalValue<int32> lateGoodValue{ 1 };
    SW_EXPECT_TRUE( sw::GlobalVariableManagerTestAccess::registerVariable( manager, "gv_testModuleLate", lateValue, int32{ 1 }, "", "", "Game" ) );
    SW_EXPECT_TRUE( sw::GlobalVariableManagerTestAccess::registerVariable( manager, "gv_testModuleLateGood", lateGoodValue, int32{ 1 }, "", "", "Game" ) );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( lateValue ) );
    SW_EXPECT_EQUAL( 5, static_cast<int32>( lateGoodValue ) );
}

#if defined( SW_DO_CHECKS )
namespace
{
    sw::GlobalVariableManager* s_pManagerToUnregisterFrom = nullptr;

    /** @brief 변경 콜백 안에서 다른 모듈의 변수를 내립니다(방송 중 등록 해제). */
    void unregisterOtherModuleOnValueChanged( sw::GlobalVariableInfo* /*pInfo*/ )
    {
        s_pManagerToUnregisterFrom->unregisterVariablesByModule( "Other" );
    }
} // namespace

/**
 * @brief 방송(`resetAllToDefault`) 중에 등록을 해제하면 단언한다
 * @details 방송은 잠금을 놓고 정보 포인터로 값을 쓰고 콜백을 부른다. 그 사이에 해제된 정보는 해제된 칸이 된다.
 */
SW_TEST_CASE( GlobalVariableTest, UnregisterDuringBroadcastAsserts )
{
    sw::GlobalVariableManager manager;
    sw::GlobalValue<int32>    watchedValue{ 1 };
    sw::GlobalValue<int32>    otherValue{ 2 };
    SW_REQUIRE_TRUE( sw::GlobalVariableManagerTestAccess::registerVariable( manager, "gv_testBroadcastWatched", watchedValue, int32{ 1 }, "", "", "Game" ) );
    SW_REQUIRE_TRUE( sw::GlobalVariableManagerTestAccess::registerVariable( manager, "gv_testBroadcastOther", otherValue, int32{ 2 }, "", "", "Other" ) );
    sw::GlobalVariableInfo* pWatched = manager.findVariable( "gv_testBroadcastWatched" );
    SW_REQUIRE_NOT_NULL( pWatched );
    const sw::Subscription subscription = pWatched->registerValueChanged( SW_DELEGATE_FUNCTION( sw::GlobalVariableChangedDelegate, &unregisterOtherModuleOnValueChanged ) );

    s_pManagerToUnregisterFrom = &manager;
    {
        const sw::test::ScopedAssertCapture capture;
        SW_EXPECT_LOG( SW_ASSERT_LOG_ID ); // 방송 중 등록 해제가 이 테스트가 보려는 단언이다
        sw::GlobalVariableManagerTestAccess::resetAllToDefault( manager );
        SW_EXPECT_EQUAL( 1u, capture.getCount() );
    }
    s_pManagerToUnregisterFrom = nullptr;

    // 방송이 끝난 뒤의 해제는 단언하지 않는다.
    manager.unregisterVariablesByModule( "Game" );
    sw::vector<sw::GlobalVariableInfo*> listRemaining;
    manager.collectVariables( listRemaining );
    SW_EXPECT_TRUE( listRemaining.empty() );
}
#endif

/** @brief [GlobalSecretTest] 비밀 값은 글로 바꾸면 가린 글이고, 빈 값은 빈 글이다. 가린 글을 도로 쓰면 거절해 값이 그대로다 */
SW_TEST_CASE( GlobalSecretTest, TextFormIsMaskedAndMaskIsRejected )
{
    sw::GlobalVariableManager manager;
    sw::GlobalSecret          value;
    SW_REQUIRE_TRUE( sw::GlobalVariableManagerTestAccess::registerVariable( manager, "gv_testSecret", value, sw::string{}, "test" ) );
    const sw::GlobalVariableInfo* pInfo = manager.findVariable( "gv_testSecret" );
    SW_REQUIRE_NOT_NULL( pInfo );
    SW_EXPECT_TRUE( pInfo->getValueAsString().empty() );
    SW_EXPECT_TRUE( pInfo->isAtDefault() );
    SW_REQUIRE_TRUE( manager.setValueFromString( "gv_testSecret", "token-1" ) );
    SW_EXPECT_EQUAL( sw::string( "***" ), pInfo->getValueAsString() );
    SW_EXPECT_FALSE( pInfo->isAtDefault() );
    SW_EXPECT_FALSE( manager.setValueFromString( "gv_testSecret", pInfo->getValueAsString() ) );
    SW_EXPECT_EQUAL( sw::string_view( "token-1" ), value.reveal().view() );
    SW_EXPECT_FALSE( value.isEmpty() );
}

/**
 * @brief 범위를 선언한 수 변수는 입구(콘솔 글 · 명령줄 · 값 쓰기)마다 범위 밖 값을 거절하고 값을 그대로 둔다. 양 끝 값은 받는다
 * @details 읽는 쪽이 자르지 않으므로(`SW_GLOBAL_VARIABLE_RANGE`) 입구 하나라도 새면 범위 밖 값이 그대로 쓰인다.
 *          변이: `GlobalVariableScalarOps::isOutOfRange` 가 늘 false 면 첫 거절 단언이 진다.
 */
SW_TEST_CASE( GlobalVariableTest, DeclaredRangeRejectsOutsideValuesAtEveryInput )
{
    SW_EXPECT_LOG( "GlobalVariableManager.OutOfRange" ); // 엔진 명령줄의 범위 밖 값을 오류로 알린다
    sw::GlobalVariableManager    manager;
    sw::GlobalRangedValue<int32> count{
        2, sw::GlobalVariableRange{ 1.0, 4.0 }
    };
    sw::GlobalRangedValue<float32> opacity{
        0.5f, sw::GlobalVariableRange{ 0.0, 1.0 }
    };
    SW_REQUIRE_TRUE( sw::GlobalVariableManagerTestAccess::registerVariable( manager, "gv_testRangeCount", count, int32{ 2 }, "" ) ); // 범위는 칸에서 읽는다
    SW_REQUIRE_TRUE( sw::GlobalVariableManagerTestAccess::registerVariable( manager, "gv_testRangeOpacity", opacity, 0.5f, "" ) );
    sw::GlobalVariableInfo* pCount   = manager.findVariable( "gv_testRangeCount" );
    sw::GlobalVariableInfo* pOpacity = manager.findVariable( "gv_testRangeOpacity" );
    SW_REQUIRE_NOT_NULL( pCount );
    SW_REQUIRE_NOT_NULL( pOpacity );

    SW_EXPECT_FALSE( manager.setValueFromString( "gv_testRangeCount", "0" ) );
    SW_EXPECT_FALSE( manager.setValueFromString( "gv_testRangeCount", "5" ) );
    SW_EXPECT_FALSE( pCount->setValue( int32{ -1 } ) );
    SW_EXPECT_EQUAL( 2, static_cast<int32>( count ) );
    SW_EXPECT_TRUE( manager.setValueFromString( "gv_testRangeCount", "4" ) );
    SW_EXPECT_EQUAL( 4, static_cast<int32>( count ) );
    SW_EXPECT_TRUE( pCount->setValue( int32{ 1 } ) );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( count ) );

    const sw::expected<void> rejected = pOpacity->setValueFromCommandLine( "1.5" );
    SW_REQUIRE_FALSE( rejected.has_value() );
    SW_EXPECT_TRUE( rejected.error().type() == sw::ErrorType::InvalidArgument );
    SW_EXPECT_FALSE( pOpacity->setValue( -0.25f ) );
    SW_EXPECT_NEAR( 0.5f, static_cast<float32>( opacity ), 1e-6f );
    SW_EXPECT_TRUE( pOpacity->setValueFromCommandLine( "1" ).has_value() );
    SW_EXPECT_NEAR( 1.0f, static_cast<float32>( opacity ), 1e-6f );

    // 엔진 변수처럼 명령줄 파싱 전에 등록한 변수는 `updateFromCommandLine` 이 읽는다 — 같은 거절을 지난다.
    sw::CommandLine cmd;
    cmd.initialize();
    manager.registerToCommandLine( &cmd );
    utf8  argument0[] = "CoreTest";
    utf8  argument1[] = "-gv_testRangeCount=9";
    utf8* argv[]      = { argument0, argument1 };
    cmd.parse( 2, argv, sw::test::TestRunner::makeScratchPath( "base" ) );
    manager.updateFromCommandLine( &cmd );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( count ) );
}

// 범위 변수는 대입이 컴파일되지 않는다(쓰기는 `trySet` 하나). 범위 없는 변수의 대입은 그대로다.
static_assert( std::is_assignable_v<sw::GlobalRangedValue<int32>&, int32> == false, "a ranged global variable must not take a plain assignment" );
static_assert( std::is_assignable_v<sw::GlobalRangedValue<float32>&, float32> == false, "a ranged global variable must not take a plain assignment" );
static_assert( std::is_assignable_v<sw::GlobalValue<int32>&, int32>, "an unranged global variable keeps its assignment" );
// 칸 바탕의 열쇠 없는 쓰기가 열려 있으면 `gv_x.storeBits( v )` 가 `trySet` 의 범위 검사를 비켜 간다. 쓰기 열쇠는 관리자 .cpp 만 낸다.
static_assert( HasOpenStoreBits<sw::GlobalRangedValue<int32>>::value == false, "a ranged global variable must not take a key-less store" );
static_assert( HasOpenStoreBits<sw::GlobalValueStorage<int32>>::value == false, "the storage base must not take a key-less store" );
static_assert( std::is_constructible_v<sw::GlobalValueStoreKey> == false, "only the manager issues the store key" );

/**
 * @brief 코드가 범위 변수에 쓰는 길(`trySet`)은 범위 밖 값과 NaN 을 거절하고 값을 그대로 둔다. 양 끝 값은 받고, 등록한 정보도 칸의 범위를 읽는다
 * @details 대입(`gv_x = 값`)이 열려 있으면 코드가 입구의 범위 검사를 비켜 간다. 변이: `trySet` 이 범위를 보지 않으면 첫 거절 단언이 진다.
 */
SW_TEST_CASE( GlobalVariableTest, RangedValueSetRejectsOutsideValues )
{
    sw::GlobalRangedValue<int32>   count{ 2, sw::GlobalVariableRange{ 1.0, 4.0 } };
    sw::GlobalRangedValue<float32> opacity{ 0.5f, sw::GlobalVariableRange{ 0.0, 1.0 } };

    SW_EXPECT_FALSE( count.trySet( 0 ) );
    SW_EXPECT_FALSE( count.trySet( 5 ) );
    SW_EXPECT_EQUAL( 2, static_cast<int32>( count ) );
    SW_EXPECT_TRUE( count.trySet( 4 ) );
    SW_EXPECT_EQUAL( 4, static_cast<int32>( count ) );

    SW_EXPECT_FALSE( opacity.trySet( 1.5f ) );
    SW_EXPECT_FALSE( opacity.trySet( std::numeric_limits<float32>::quiet_NaN() ) );
    SW_EXPECT_NEAR( 0.5f, static_cast<float32>( opacity ), 1e-6f );
    SW_EXPECT_TRUE( opacity.trySet( 0.0f ) );
    SW_EXPECT_NEAR( 0.0f, static_cast<float32>( opacity ), 1e-6f );

    sw::GlobalVariableManager manager;
    SW_REQUIRE_TRUE( sw::GlobalVariableManagerTestAccess::registerVariable( manager, "gv_testRangedSet", count, int32{ 2 }, "" ) );
    const sw::GlobalVariableInfo* pInfo = manager.findVariableOf( count );
    SW_REQUIRE_NOT_NULL( pInfo );
    SW_EXPECT_NEAR( 1.0, pInfo->_range._minValue, 1e-9 );
    SW_EXPECT_NEAR( 4.0, pInfo->_range._maxValue, 1e-9 );
}

SW_TEST_FILE_END()
