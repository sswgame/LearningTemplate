#include "pch.h"

#include "Game/Framework/Kits/Feature/Storage/SQLStore/Runtime/SQLDriverRegistry.h"
#include "Game/Framework/Kits/Feature/Storage/SQLStore/Server/PostgresCodec.h"

#include "Core/Registry/RegistrationList.h"

#include "Framework/ScopedEnvironmentVariable.h"
#include "Framework/TestCaseRegistration.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestPostgresCodec )

// PostgresCodecTest — PostgreSQL 드라이버의 변환을 DB 없이 본다: 자리표시자 바꾸기, 매개변수 인코딩(NUL · 자리 수 · 빈 바이트), 이진 칸 읽기(길이는 믿지 않는다), SQLSTATE 분류, 전송 보안 판정(nogpu).

/**
 * @brief [PostgresCodecTest] 이 기계 안의 host(루프백 · 소켓 폴더)는 sslmode 를 묻지 않고, 밖의 host 는 verify-full 만 받는다. host 를 비우면 환경 변수가 고르므로 거절한다
 * @details 변이: 드라이버가 sslmode 를 보지 않던 모양이다. libpq 기본 prefer 는 인증서를 보지 않고 거절되면 평문으로 내려간다.
 */
SW_TEST_CASE( PostgresCodecTest, RemoteHostNeedsVerifyFull )
{
    using sw::PostgresCodec;
    SW_EXPECT_TRUE( PostgresCodec::validateTransportSecurity( "127.0.0.1", "", "" ).has_value() );
    SW_EXPECT_TRUE( PostgresCodec::validateTransportSecurity( "localhost", "", "disable" ).has_value() );
    SW_EXPECT_TRUE( PostgresCodec::validateTransportSecurity( "/var/run/postgresql", "", "" ).has_value() );
    SW_EXPECT_TRUE( PostgresCodec::validateTransportSecurity( "db.example", "", "verify-full" ).has_value() );
    SW_EXPECT_TRUE( PostgresCodec::validateTransportSecurity( "db.example", "127.0.0.1", "" ).has_value() ); // 망 주소는 hostaddr 다

    for ( const utf8* pMode : { "", "prefer", "require", "verify-ca", "disable" } )
    {
        SW_EXPECT_TRUE_MSG( PostgresCodec::validateTransportSecurity( "db.example", "", pMode ).has_value() == false, pMode );
    }
    SW_EXPECT_FALSE( PostgresCodec::validateTransportSecurity( "127.0.0.1,db.example", "", "require" ).has_value() ); // 하나라도 밖이면
    SW_EXPECT_FALSE( PostgresCodec::validateTransportSecurity( "127.0.0.1.example", "", "" ).has_value() );           // 이름이지 루프백이 아니다
    SW_EXPECT_FALSE( PostgresCodec::validateTransportSecurity( "localhost", "10.0.0.5", "" ).has_value() );           // hostaddr 가 밖이다
    SW_EXPECT_FALSE( PostgresCodec::validateTransportSecurity( "", "", "verify-full" ).has_value() );                 // PGHOST 가 고른다
    SW_EXPECT_FALSE( PostgresCodec::validateTransportSecurity( "127.0.0.1,", "", "" ).has_value() );                  // 빈 항목도 환경 변수가 채운다
    // 첫 묶음이 한 자리인 IPv6 는 드라이브 경로(`a:`)가 아니다. 밖 주소라 verify-full 이 있어야 한다
    SW_EXPECT_FALSE( PostgresCodec::validateTransportSecurity( "a::1", "", "" ).has_value() );
    SW_EXPECT_FALSE( PostgresCodec::validateTransportSecurity( "db.example", "2::1", "require" ).has_value() );
    SW_EXPECT_TRUE( PostgresCodec::validateTransportSecurity( "C:/pg/socket", "", "" ).has_value() );
    SW_EXPECT_TRUE( PostgresCodec::validateTransportSecurity( "::1", "", "" ).has_value() );
}

using namespace sw;

namespace
{
    constexpr uint32 kOidBool    = 16;
    constexpr uint32 kOidBytea   = 17;
    constexpr uint32 kOidInt8    = 20;
    constexpr uint32 kOidInt2    = 21;
    constexpr uint32 kOidInt4    = 23;
    constexpr uint32 kOidText    = 25;
    constexpr uint32 kOidVarchar = 1043;
    constexpr uint32 kOidFloat8  = 701;
} // namespace

SW_TEST_CASE( PostgresCodecTest, PlaceholdersAreNumberedInOrder )
{
    int32 count = -1;
    SW_EXPECT_EQUAL( string( "SELECT a FROM t" ), PostgresCodec::convertPlaceholders( "SELECT a FROM t", count ) );
    SW_EXPECT_EQUAL( 0, count );
    SW_EXPECT_EQUAL( string( "INSERT INTO t VALUES ( $1, $2, $3 )" ), PostgresCodec::convertPlaceholders( "INSERT INTO t VALUES ( ?, ?, ? )", count ) );
    SW_EXPECT_EQUAL( 3, count );
    SW_EXPECT_EQUAL( string( "$1$2" ), PostgresCodec::convertPlaceholders( "??", count ) );
    SW_EXPECT_EQUAL( 2, count );
    SW_EXPECT_EQUAL( string(), PostgresCodec::convertPlaceholders( "", count ) );
    SW_EXPECT_EQUAL( 0, count );
}

SW_TEST_CASE( PostgresCodecTest, QuotedQuestionMarksAreData )
{
    int32 count = -1;
    SW_EXPECT_EQUAL( string( "SELECT 'a?b', \"c?\", $1" ), PostgresCodec::convertPlaceholders( "SELECT 'a?b', \"c?\", ?", count ) );
    SW_EXPECT_EQUAL( 1, count );
    SW_EXPECT_EQUAL( string( "SELECT 'it''s?', $1" ), PostgresCodec::convertPlaceholders( "SELECT 'it''s?', ?", count ) ); // 겹친 따옴표는 닫혔다 다시 열린다
    SW_EXPECT_EQUAL( 1, count );
    SW_EXPECT_EQUAL( string( "SELECT '?" ), PostgresCodec::convertPlaceholders( "SELECT '?", count ) ); // 닫히지 않은 따옴표는 서버가 거절한다 — 넘치지 않는다
    SW_EXPECT_EQUAL( 0, count );
}

/**
 * @brief 주석 안의 `?` 는 자리가 아니다.
 * @details 결함: 주석을 몰라 `-- what?` 이 자리 하나로 세어지고, `-- it's` 의 따옴표는 뒤의 진짜 자리를 삼켰다. 값 수가 어긋나 빈 칸을 NULL 로 채운 채 돌았다.
 */
SW_TEST_CASE( PostgresCodecTest, CommentsAreSkipped )
{
    int32 count = -1;
    SW_EXPECT_EQUAL( string( "SELECT $1 -- what? it's\n, $2" ), PostgresCodec::convertPlaceholders( "SELECT ? -- what? it's\n, ?", count ) );
    SW_EXPECT_EQUAL( 2, count );
    SW_EXPECT_EQUAL( string( "SELECT /* a? /* b? */ c' */ $1" ), PostgresCodec::convertPlaceholders( "SELECT /* a? /* b? */ c' */ ?", count ) ); // 블록 주석은 겹친다
    SW_EXPECT_EQUAL( 1, count );
    SW_EXPECT_EQUAL( string( "SELECT 1 -- ?" ), PostgresCodec::convertPlaceholders( "SELECT 1 -- ?", count ) );
    SW_EXPECT_EQUAL( 0, count );
    SW_EXPECT_EQUAL( string( "/* ?" ), PostgresCodec::convertPlaceholders( "/* ?", count ) ); // 닫히지 않은 주석
    SW_EXPECT_EQUAL( 0, count );
    SW_EXPECT_EQUAL( string( "$1 - $2 / $3" ), PostgresCodec::convertPlaceholders( "? - ? / ?", count ) ); // 연산자는 주석이 아니다
    SW_EXPECT_EQUAL( 3, count );
}

SW_TEST_CASE( PostgresCodecTest, ParametersKeepTheirFormats )
{
    const uint8        arrByte[]  = { 0x00, 0xFF };
    const SQLValue     arrParam[] = { SQLValue{}, SQLValue::makeInt64( std::numeric_limits<int64>::min() ), SQLValue::makeText( "key'; DROP TABLE t; --" ), SQLValue::makeBlob( arrByte, 2 ),
                                      SQLValue::makeBlob( nullptr, 0 ), SQLValue::makeText( "" ) };
    PostgresCodec::Parameters parameters;
    string             error;
    SW_REQUIRE_TRUE( PostgresCodec::encodeParameters( arrParam, 6, 6, parameters ) );
    SW_EXPECT_NULL( parameters._listValue[0] ); // NULL
    SW_EXPECT_EQUAL( string( "-9223372036854775808" ), string( parameters._listValue[1] ) );
    SW_EXPECT_EQUAL( PostgresCodec::kFormatText, parameters._listFormat[1] );
    SW_EXPECT_EQUAL( string( "key'; DROP TABLE t; --" ), string( parameters._listValue[2] ) ); // 값 칸으로 간다 — SQL 문에 이어 붙이지 않는다
    SW_EXPECT_EQUAL( PostgresCodec::kFormatText, parameters._listFormat[2] );
    SW_EXPECT_TRUE( parameters._listValue[3] == arrParam[3]._bytes.revealText().data() );
    SW_EXPECT_EQUAL( 2, parameters._listLength[3] );
    SW_EXPECT_EQUAL( PostgresCodec::kFormatBinary, parameters._listFormat[3] );
    SW_EXPECT_NOT_NULL( parameters._listValue[4] ); // 빈 바이트는 NULL 이 아니다(NOT NULL 칸에 들어간다)
    SW_EXPECT_EQUAL( 0, parameters._listLength[4] );
    SW_EXPECT_NOT_NULL( parameters._listValue[5] ); // 빈 글도 NULL 이 아니다
}

/**
 * @brief 값 수가 자리 수와 다르면 오류다.
 * @details 결함: 모자란 칸을 NULL 로 채우고 남는 값을 버려 다른 문장이 말없이 돌았다(주석에 "덜 주면 NULL 로 채운다" 라고 적혀 있었다).
 */
SW_TEST_CASE( PostgresCodecTest, ParameterCountMustMatch )
{
    const SQLValue     arrParam[] = { SQLValue::makeInt64( 1 ), SQLValue::makeInt64( 2 ) };
    PostgresCodec::Parameters parameters;
    string             error;
    error = test::TestRunner::describeError( PostgresCodec::encodeParameters( arrParam, 1, 2, parameters ) );
    SW_EXPECT_FALSE( error.empty() );
    SW_EXPECT_TRUE( error.empty() == false );
    error.clear();
    error = test::TestRunner::describeError( PostgresCodec::encodeParameters( arrParam, 2, 1, parameters ) );
    SW_EXPECT_FALSE( error.empty() );
    SW_EXPECT_TRUE( error.empty() == false );
    SW_EXPECT_TRUE( PostgresCodec::encodeParameters( nullptr, 0, 0, parameters ) );
}

/**
 * @brief 글에 NUL 이 있으면 오류다.
 * @details 결함: 텍스트 형식은 NUL 로 끝나 뒤가 말없이 잘렸다 — `victim\0x` 가 `victim` 을 읽고 지웠다. 키 규칙을 지나지 않는 값(목록 접두어 · 커서)이 닿는 길이다.
 */
SW_TEST_CASE( PostgresCodecTest, TextWithNulIsRefusedNotTruncated )
{
    const string_view  withNul( "victim\0x", 8 );
    const SQLValue     arrParam[] = { SQLValue::makeText( withNul ) };
    PostgresCodec::Parameters parameters;
    string             error;
    error = test::TestRunner::describeError( PostgresCodec::encodeParameters( arrParam, 1, 1, parameters ) );
    SW_EXPECT_FALSE( error.empty() );
    SW_EXPECT_TRUE( error.empty() == false );
}

SW_TEST_CASE( PostgresCodecTest, IntegersDecodeBigEndianWithSign )
{
    string      error;
    SQLValue    value;
    const uint8 arrMinusOne2[] = { 0xFF, 0xFF };
    SW_REQUIRE_TRUE( PostgresCodec::decodeColumn( kOidInt2, arrMinusOne2, 2, value ) );
    SW_EXPECT_TRUE( value._type == SQLValueType::Int64 );
    SW_EXPECT_EQUAL( int64( -1 ), value._integer );

    const uint8 arrInt4[] = { 0x01, 0x02, 0x03, 0x04 };
    SW_REQUIRE_TRUE( PostgresCodec::decodeColumn( kOidInt4, arrInt4, 4, value ) );
    SW_EXPECT_EQUAL( int64( 0x01020304 ), value._integer );

    const uint8 arrMin8[] = { 0x80, 0, 0, 0, 0, 0, 0, 0 };
    SW_REQUIRE_TRUE( PostgresCodec::decodeColumn( kOidInt8, arrMin8, 8, value ) );
    SW_EXPECT_EQUAL( std::numeric_limits<int64>::min(), value._integer );

    const uint8 arrTrue[] = { 1 };
    SW_REQUIRE_TRUE( PostgresCodec::decodeColumn( kOidBool, arrTrue, 1, value ) );
    SW_EXPECT_EQUAL( int64( 1 ), value._integer ); // bool 이 부호 확장으로 -1 이 되지 않는다(값이 1 이다)
}

/**
 * @brief 정수 칸의 길이는 타입과 맞아야 한다.
 * @details 결함: 길이를 그대로 믿어 0 바이트면 64 비트 자리 이동(정의되지 않은 동작), 9 바이트 이상이면 앞 바이트가 말없이 사라졌다. 서버가 준 값이다.
 */
SW_TEST_CASE( PostgresCodecTest, IntegerLengthIsNotTrusted )
{
    string      error;
    SQLValue    value;
    const uint8 arrByte[16] = {};
    error                   = test::TestRunner::describeError( PostgresCodec::decodeColumn( kOidInt8, arrByte, 0, value ) );
    SW_EXPECT_FALSE( error.empty() );
    SW_EXPECT_TRUE( error.empty() == false );
    SW_EXPECT_FALSE( PostgresCodec::decodeColumn( kOidInt8, arrByte, 16, value ) );
    SW_EXPECT_FALSE( PostgresCodec::decodeColumn( kOidInt4, arrByte, 8, value ) );
    SW_EXPECT_FALSE( PostgresCodec::decodeColumn( kOidBool, arrByte, 2, value ) );
}

SW_TEST_CASE( PostgresCodecTest, TextAndBytesKeepTheirTypes )
{
    string      error;
    const uint8 arrByte[] = { 'a', 0x00, 'b' };
    SQLValue    text;
    SW_REQUIRE_TRUE( PostgresCodec::decodeColumn( kOidText, arrByte, 3, text ) );
    SW_EXPECT_TRUE( text._type == SQLValueType::Text && text._bytes.size() == 3 );
    SQLValue varchar;
    SW_REQUIRE_TRUE( PostgresCodec::decodeColumn( kOidVarchar, arrByte, 1, varchar ) );
    SW_EXPECT_TRUE( varchar._type == SQLValueType::Text && varchar.getText() == "a" );
    SQLValue bytes;
    SW_REQUIRE_TRUE( PostgresCodec::decodeColumn( kOidBytea, arrByte, 3, bytes ) );
    SW_EXPECT_TRUE( bytes._type == SQLValueType::Blob && bytes._bytes.reveal() == vector<uint8>( arrByte, arrByte + 3 ) );
    SQLValue empty;
    SW_REQUIRE_TRUE( PostgresCodec::decodeColumn( kOidBytea, arrByte, 0, empty ) );
    SW_EXPECT_TRUE( empty._type == SQLValueType::Blob && empty._bytes.empty() );
}

/**
 * @brief 모르는 타입은 오류다.
 * @details 결함: 모르는 타입의 이진 표현을 바이트로 그대로 건네 float8 이 8 바이트 쓰레기로 읽혔다. SQLite 드라이버의 REAL 거절과 같은 규칙이다.
 */
SW_TEST_CASE( PostgresCodecTest, UnknownTypeIsRefused )
{
    string      error;
    SQLValue    value;
    const uint8 arrByte[8] = {};
    error                  = test::TestRunner::describeError( PostgresCodec::decodeColumn( kOidFloat8, arrByte, 8, value ) );
    SW_EXPECT_FALSE( error.empty() );
    SW_EXPECT_TRUE( error.empty() == false );
}

/**
 * @brief SQLSTATE 분류입니다.
 * @details 결함: 서버 내려감(57P01 · 57P02 · 57P03)이 Error 라 그 연결을 끊김으로 보지 않았다. 다시 여는 것이 답인 경우다.
 */
SW_TEST_CASE( PostgresCodecTest, SQLStatesClassify )
{
    SW_EXPECT_TRUE( PostgresCodec::classifySQLState( "23505" ) == SQLResult::Constraint );
    SW_EXPECT_TRUE( PostgresCodec::classifySQLState( "40001" ) == SQLResult::SerializationFailure );
    SW_EXPECT_TRUE( PostgresCodec::classifySQLState( "40P01" ) == SQLResult::SerializationFailure );
    SW_EXPECT_TRUE( PostgresCodec::classifySQLState( "08006" ) == SQLResult::ConnectionLost );
    SW_EXPECT_TRUE( PostgresCodec::classifySQLState( "08000" ) == SQLResult::ConnectionLost );
    SW_EXPECT_TRUE( PostgresCodec::classifySQLState( "57P01" ) == SQLResult::ConnectionLost );
    SW_EXPECT_TRUE( PostgresCodec::classifySQLState( "57P03" ) == SQLResult::ConnectionLost );
    SW_EXPECT_TRUE( PostgresCodec::classifySQLState( "55P03" ) == SQLResult::Busy );
    SW_EXPECT_TRUE( PostgresCodec::classifySQLState( "23502" ) == SQLResult::Error ); // NOT NULL 은 다시 해도 같다
    SW_EXPECT_TRUE( PostgresCodec::classifySQLState( "42601" ) == SQLResult::Error ); // 문법
    SW_EXPECT_TRUE( PostgresCodec::classifySQLState( "08" ) == SQLResult::Error );    // 다섯 자가 아니다
    SW_EXPECT_TRUE( PostgresCodec::classifySQLState( "" ) == SQLResult::Error );
}

/**
 * @brief 빈 접속 문자열은 어디에도 붙지 않는다.
 * @details 결함: 빈 글을 libpq 에 넘기면 환경 변수 · 기본값(localhost, OS 사용자)으로 어딘가에 붙었다 — 설정을 빠뜨린 서버가 엉뚱한 DB 를 쓴다. 네트워크를 쓰지 않는 길이다.
 */
SW_TEST_CASE( PostgresCodecTest, EmptyConnectionStringIsRefused )
{
    string      error;
    ISQLDriver* pDriver = SQLDriverRegistry::findDriver( "postgres" ).value_or( nullptr );
    SW_REQUIRE_NOT_NULL( pDriver );
    error = test::TestRunner::describeError( pDriver->openConnection( "", "" ) );
    SW_EXPECT_FALSE( error.empty() );
    SW_EXPECT_TRUE( error.empty() == false );
}

/**
 * @brief [PostgresCodecTest] 접속 문자열 밖(환경 변수 · 서비스 파일)에서 온 주소도 전송 보안 판정을 지난다
 * @details 결함: `hostaddr` 를 적지 않으면 libpq 가 `PGHOSTADDR` 로 채워 `host=127.0.0.1` 로 통과한 평문 연결이 밖의 주소로 나갔다. 판정이 연결보다 먼저라 네트워크를 쓰지 않는다.
 */
SW_TEST_CASE( PostgresCodecTest, AddressFromOutsideTheConnectionStringIsChecked )
{
    ISQLDriver* pDriver = SQLDriverRegistry::findDriver( "postgres" ).value_or( nullptr );
    SW_REQUIRE_NOT_NULL( pDriver );
    string error;
    {
        const test::ScopedEnvironmentVariable address{ "PGHOSTADDR", "10.0.0.5" };
        error = test::TestRunner::describeError( pDriver->openConnection( "host=127.0.0.1 dbname=game user=game", "" ) );
        SW_EXPECT_TRUE_MSG( error.find( "verify-full" ) != string::npos, error );
    }
    error = test::TestRunner::describeError( pDriver->openConnection( "host=127.0.0.1 service=live", "" ) );
    SW_EXPECT_TRUE_MSG( error.find( "must not name a service" ) != string::npos, error );
}

SW_TEST_FILE_END()
