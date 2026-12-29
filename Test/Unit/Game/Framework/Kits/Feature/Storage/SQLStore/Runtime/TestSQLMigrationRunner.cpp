#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Time/TimePoint.h"
#include "Core/Time/TimePointFwd.h"

#include "Framework/TestCaseRegistration.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처가 엔진 서비스(`AssetPaths`)를 직접 쓴다
#include "Game/Framework/Kits/Feature/Storage/SQLStore/Runtime/SQLDriverRegistry.h"
#include "Game/Framework/Kits/Feature/Storage/SQLStore/Runtime/SQLMigrationRunner.h"
#include "Game/Framework/Runtime/Base/SQL/ISQLDriver.h"

#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Game/Framework/Runtime/Base/SQL/FakeSQLDriver.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestSQLMigrationRunner )

// SQLMigrationRunnerTest — 마이그레이션: 목록 읽기 규칙(번호, 방언 분기, 목록에 없는 파일), 토큰 치환, 체크섬, 적용 순서와 실패 때의 되돌리기(가짜 드라이버), 실제 SQLite 의 원자성(nogpu).

using namespace sw;

namespace
{
    /** @struct SQLMigrationRunnerTestAccess @brief `SQLMigrationRunner` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SQLMigrationRunnerTestAccess
    {
        static constexpr const utf8* kApply = "apply";
        static constexpr const utf8* kSubstituteTokens = "substituteTokens";
        static constexpr const utf8* kComputeChecksum = "computeChecksum";

        static expected<void> apply( ISQLConnection& connection, const vector<SQLMigrationRunner::Migration>& listMigration, UnixMilliseconds now ) { return test::ReflectedMethod<expected<void>( ISQLConnection&, const vector<SQLMigrationRunner::Migration>&, UnixMilliseconds )>::callStatic<SQLMigrationRunner>( kApply, connection, listMigration, now ); }
        static string         substituteTokens( string_view sql, const SQLDialect& dialect ) { return test::ReflectedMethod<string( string_view, const SQLDialect& )>::callStatic<SQLMigrationRunner>( kSubstituteTokens, sql, dialect ); }
        static string         computeChecksum( string_view sql ) { return test::ReflectedMethod<string( string_view )>::callStatic<SQLMigrationRunner>( kComputeChecksum, sql ); }
    };

    /** @brief 케이스 폴더를 에셋 폴더 `testproject/sql` 로 붙이고 파일을 씁니다. */
    struct MigrationFolderFixture
    {
        test::ScopedScratchDomain _domain{};
        AbsolutePath              _diskFolder{};
        string                    _folderID{};

        MigrationFolderFixture()
            : _diskFolder{ _domain.makeDiskFolder( "sql" ) }
        {
            StringBuilder<constant::buffer::kMax128> folderID;
            folderID.appendFormat( "%#/sql", test::ScopedScratchDomain::kDomain );
            _folderID = folderID.toString();
        }

        void write( string_view fileName, string_view text ) const { SW_EXPECT_TRUE( FileUtil::writeFile( _diskFolder.join( fileName ), text ).has_value() ); }

        /** @brief `<Migration name="…" />` 를 이름마다 적은 목록 파일을 씁니다. */
        void writeList( std::initializer_list<const utf8*> listName )
        {
            StringBuilder<constant::buffer::kMax1024> text;
            text.append( "<SQLMigrationList>" );
            for ( const utf8* pName : listName )
            {
                text.appendFormat( "<Migration name=\"%#\" compatibility=\"Backward\" />", pName );
            }
            text.append( "</SQLMigrationList>" );
            write( SQLMigrationRunner::kListFileName, text.view() );
        }

        expected<void> load( string_view driverName, vector<SQLMigrationRunner::Migration>& outListMigration ) const
        {
            return SQLMigrationRunner::loadMigrations( _folderID, driverName, outListMigration );
        }
    };

    struct SQLMigrationRunnerTestUtil
    {
        static vector<SQLMigrationRunner::Migration> makeTwoMigrations()
        {
            vector<SQLMigrationRunner::Migration> listMigration;
            SQLMigrationRunner::Migration&        first = listMigration.emplace_back();
            first._version             = 1;
            first._name                = "first";
            first._sql                 = "CREATE FIRST {{blob}}";
            SQLMigrationRunner::Migration& second       = listMigration.emplace_back();
            second._version            = 2;
            second._name               = "second";
            second._sql                = "CREATE SECOND";
            return listMigration;
        }

        static vector<SQLValue> makeHistoryRow( int32 version, string_view sql ) { return vector<SQLValue>{ SQLValue::makeInt64( version ), SQLValue::makeText( SQLMigrationRunnerTestAccess::computeChecksum( sql ) ) }; }

        /** @brief @p driver 의 연결로 두 마이그레이션을 적용합니다. */
        static expected<void> applyTwo( test::FakeSQLDriver& driver )
        {
            expected<unique_ptr<ISQLConnection>> connection = driver.openConnection( "", "" );
            if ( connection.has_value() == false )
                return sw::unexpected( connection.error() );
            return SQLMigrationRunnerTestAccess::apply( **connection, makeTwoMigrations(), UnixMilliseconds{ 1234 } );
        }

        static unique_ptr<ISQLConnection> openSQLite()
        {
            ISQLDriver* pDriver = SQLDriverRegistry::findDriver( "sqlite" ).value_or( nullptr );
            return pDriver != nullptr ? pDriver->openConnection( ":memory:", "" ).value_or( nullptr ) : nullptr;
        }
    };
} // namespace

SW_TEST_CASE( SQLMigrationRunnerTest, TokensBecomeTheDialectsTypes )
{
    const SQLDialect& dialect = test::FakeSQLDriver::getDialect();
    SW_EXPECT_EQUAL( string( "a BLOBTYPE KEYTEXT AUTOID BLOBTYPE {{other}}" ), SQLMigrationRunnerTestAccess::substituteTokens( "a {{blob}} {{keytext}} {{autoid}} {{blob}} {{other}}", dialect ) );
}

SW_TEST_CASE( SQLMigrationRunnerTest, ChecksumSeesEveryByte )
{
    SW_EXPECT_EQUAL( SQLMigrationRunnerTestAccess::computeChecksum( "CREATE" ), SQLMigrationRunnerTestAccess::computeChecksum( "CREATE" ) );
    SW_EXPECT_TRUE( SQLMigrationRunnerTestAccess::computeChecksum( "CREATE" ) != SQLMigrationRunnerTestAccess::computeChecksum( "create" ) ); // 대소문자를 가린다
    SW_EXPECT_TRUE( SQLMigrationRunnerTestAccess::computeChecksum( "CREATE" ) != SQLMigrationRunnerTestAccess::computeChecksum( "CREATE " ) );
}

// ---------------------------------------------------------------------------------------------------------------------
// 적용 — 가짜 드라이버로 문장 순서와 실패 처리를 본다
// ---------------------------------------------------------------------------------------------------------------------

SW_TEST_CASE( SQLMigrationRunnerTest, AppliesEverythingInOneTransaction )
{
    test::FakeSQLDriver driver;
    string              error;
    {
        const expected<void> result = SQLMigrationRunnerTestUtil::applyTwo( driver );
        SW_REQUIRE_TRUE_MSG( result.has_value(), result.has_value() ? string_view{} : result.error().message() );
    }
    const vector<string> listSQL = driver.getSQLLog();
    SW_REQUIRE_EQUAL( size_t( 9 ), listSQL.size() );
    SW_EXPECT_TRUE( listSQL[0].find( "CREATE TABLE IF NOT EXISTS sw_schema_migration" ) != string::npos );
    SW_EXPECT_EQUAL( string( "BEGIN WRITE" ), listSQL[1] );
    SW_EXPECT_EQUAL( string( "LOCK HISTORY" ), listSQL[2] );
    SW_EXPECT_TRUE( listSQL[3].find( "SELECT version, checksum" ) != string::npos );
    SW_EXPECT_EQUAL( string( "CREATE FIRST BLOBTYPE" ), listSQL[4] ); // 토큰을 치환한 글이 돈다
    SW_EXPECT_TRUE( listSQL[5].find( "INSERT INTO sw_schema_migration" ) != string::npos );
    SW_EXPECT_EQUAL( string( "CREATE SECOND" ), listSQL[6] );
    SW_EXPECT_TRUE( listSQL[7].find( "INSERT INTO sw_schema_migration" ) != string::npos );
    SW_EXPECT_EQUAL( string( "COMMIT" ), listSQL[8] );
}

/** @brief 기록은 치환 전 원문의 체크섬이다 — 드라이버가 달라도 같은 파일이면 같은 값이고, 값은 묶은 매개변수로만 간다. */
SW_TEST_CASE( SQLMigrationRunnerTest, HistoryRecordsTheOriginalChecksumAsParameters )
{
    test::FakeSQLDriver driver;
    string              error;
    {
        const expected<void> result = SQLMigrationRunnerTestUtil::applyTwo( driver );
        SW_REQUIRE_TRUE_MSG( result.has_value(), result.has_value() ? string_view{} : result.error().message() );
    }
    const vector<test::FakeSQLDriver::Statement> listStatement = driver.getStatements();
    SW_REQUIRE_TRUE( listStatement.size() > 5 );
    const vector<SQLValue>& listParam = listStatement[5]._listParam;
    SW_REQUIRE_EQUAL( size_t( 4 ), listParam.size() );
    SW_EXPECT_EQUAL( int64( 1 ), listParam[0]._integer );
    SW_EXPECT_TRUE( listParam[1].getText() == "first" );
    SW_EXPECT_TRUE( listParam[2].getText() == SQLMigrationRunnerTestAccess::computeChecksum( "CREATE FIRST {{blob}}" ) );
    SW_EXPECT_EQUAL( int64( 1234 ), listParam[3]._integer );
}

SW_TEST_CASE( SQLMigrationRunnerTest, AppliedMigrationIsSkipped )
{
    test::FakeSQLDriver driver;
    driver.addRows( "SELECT version, checksum", { SQLMigrationRunnerTestUtil::makeHistoryRow( 1, "CREATE FIRST {{blob}}" ) } );
    string error;
    {
        const expected<void> result = SQLMigrationRunnerTestUtil::applyTwo( driver );
        SW_REQUIRE_TRUE_MSG( result.has_value(), result.has_value() ? string_view{} : result.error().message() );
    }
    SW_EXPECT_EQUAL( 0, driver.countSQL( "CREATE FIRST" ) );
    SW_EXPECT_EQUAL( 1, driver.countSQL( "CREATE SECOND" ) );
    SW_EXPECT_EQUAL( 1, driver.countSQL( "COMMIT" ) );
}

SW_TEST_CASE( SQLMigrationRunnerTest, EditedAppliedMigrationIsRefused )
{
    test::FakeSQLDriver driver;
    driver.addRows( "SELECT version, checksum", { SQLMigrationRunnerTestUtil::makeHistoryRow( 1, "the file used to say this" ) } );
    string error;
    error = test::TestRunner::describeError( SQLMigrationRunnerTestUtil::applyTwo( driver ) );
    SW_EXPECT_FALSE( error.empty() );
    SW_EXPECT_TRUE( error.find( "changed after it was applied" ) != string::npos );
    SW_EXPECT_EQUAL( 1, driver.countSQL( "ROLLBACK" ) );
    SW_EXPECT_EQUAL( 0, driver.countSQL( "COMMIT" ) );
}

/**
 * @brief 이 빌드가 모르는 번호가 Breaking 으로 적용돼 있으면 거절한다.
 * @details 결함: 적용 기록 쪽의 번호를 보지 않아, 새 빌드가 스키마를 올린 DB 에 옛 서버가 말없이 붙어 썼다.
 */
SW_TEST_CASE( SQLMigrationRunnerTest, NewerBreakingDatabaseIsRefused )
{
    test::FakeSQLDriver driver;
    driver.addRows( "SELECT version, checksum", { SQLMigrationRunnerTestUtil::makeHistoryRow( 1, "CREATE FIRST {{blob}}" ), SQLMigrationRunnerTestUtil::makeHistoryRow( 2, "CREATE SECOND" ),
                                                  SQLMigrationRunnerTestUtil::makeHistoryRow( 3, "from a newer build" ), SQLMigrationRunnerTestUtil::makeHistoryRow( 4, "also newer" ) } );
    driver.addRows( "SELECT version FROM sw_schema_breaking", { { SQLValue::makeInt64( 4 ) } } );
    string error;
    error = test::TestRunner::describeError( SQLMigrationRunnerTestUtil::applyTwo( driver ) );
    SW_EXPECT_FALSE( error.empty() );
    SW_EXPECT_TRUE( error.find( "newer" ) != string::npos );
    SW_EXPECT_EQUAL( 1, driver.countSQL( "ROLLBACK" ) );
    SW_EXPECT_EQUAL( 0, driver.countSQL( "COMMIT" ) );
}

/**
 * @brief 모르는 번호가 모두 Backward 면 옛 빌드가 돈다(순차 배포 — 새 빌드가 스키마를 올린 뒤 옛 빌드가 다시 떠도 막히지 않는다).
 * @details 결함: 모르는 번호면 늘 거절해 순차 배포 중 옛 서버가 다시 뜨지 못했다(Flyway 는 future 마이그레이션을 기본으로 넘긴다).
 */
SW_TEST_CASE( SQLMigrationRunnerTest, NewerBackwardDatabaseRuns )
{
    SW_EXPECT_LOG( "SQLMigrationRunner.NewerBackwardSchema" ); // 더 새 빌드의 호환 판은 막지 않고 경고만 남긴다
    test::FakeSQLDriver driver;
    driver.addRows( "SELECT version, checksum", { SQLMigrationRunnerTestUtil::makeHistoryRow( 1, "CREATE FIRST {{blob}}" ), SQLMigrationRunnerTestUtil::makeHistoryRow( 2, "CREATE SECOND" ),
                                                  SQLMigrationRunnerTestUtil::makeHistoryRow( 3, "from a newer build" ) } );
    driver.addRows( "SELECT version FROM sw_schema_breaking", { { SQLValue::makeInt64( 2 ) } } ); // 이 빌드가 아는 Breaking 은 막지 않는다
    SW_EXPECT_TRUE( SQLMigrationRunnerTestUtil::applyTwo( driver ) );
    SW_EXPECT_EQUAL( 0, driver.countSQL( "CREATE FIRST" ) );
    SW_EXPECT_EQUAL( 0, driver.countSQL( "CREATE SECOND" ) );
    SW_EXPECT_EQUAL( 1, driver.countSQL( "COMMIT" ) );
}

/** @brief 더 새 DB 인데 이 빌드의 앞 번호가 빠져 있으면 목록이 갈라진 것이다 — 채우지 않고 거절한다. */
SW_TEST_CASE( SQLMigrationRunnerTest, NewerDatabaseMissingAKnownMigrationIsRefused )
{
    test::FakeSQLDriver driver;
    driver.addRows( "SELECT version, checksum", { SQLMigrationRunnerTestUtil::makeHistoryRow( 1, "CREATE FIRST {{blob}}" ), SQLMigrationRunnerTestUtil::makeHistoryRow( 3, "from a newer build" ) } );
    const string error = test::TestRunner::describeError( SQLMigrationRunnerTestUtil::applyTwo( driver ) );
    SW_EXPECT_TRUE( error.find( "diverged" ) != string::npos );
    SW_EXPECT_EQUAL( 0, driver.countSQL( "CREATE SECOND" ) );
    SW_EXPECT_EQUAL( 0, driver.countSQL( "COMMIT" ) );
}

/** @brief Breaking 마이그레이션을 적용하면 그 번호를 Breaking 표에 남긴다 — 옛 빌드가 읽을 유일한 단서다. Backward 는 남기지 않는다. */
SW_TEST_CASE( SQLMigrationRunnerTest, BreakingMigrationIsRecorded )
{
    test::FakeSQLDriver                  driver;
    expected<unique_ptr<ISQLConnection>> connection = driver.openConnection( "", "" );
    SW_REQUIRE_TRUE( connection.has_value() );
    vector<SQLMigrationRunner::Migration> listMigration = SQLMigrationRunnerTestUtil::makeTwoMigrations();
    listMigration[1]._bBreaking        = SW_TRUE;
    SW_REQUIRE_TRUE( SQLMigrationRunnerTestAccess::apply( **connection, listMigration, UnixMilliseconds{ 1 } ) );
    SW_REQUIRE_EQUAL( 1, driver.countSQL( "INSERT INTO sw_schema_breaking" ) );
    for ( const test::FakeSQLDriver::Statement& statement : driver.getStatements() )
    {
        if ( statement._sql.find( "INSERT INTO sw_schema_breaking" ) == string::npos )
            continue;
        SW_REQUIRE_EQUAL( size_t( 1 ), statement._listParam.size() );
        SW_EXPECT_EQUAL( int64( 2 ), statement._listParam[0]._integer );
    }
}

/** @brief 실제 SQLite: Breaking 표가 기록 표와 함께 생기고, 다음 기동(같은 목록)은 그대로 돈다. */
SW_TEST_CASE( SQLMigrationRunnerTest, SQLiteRecordsBreakingAndRestarts )
{
    unique_ptr<ISQLConnection> connection = SQLMigrationRunnerTestUtil::openSQLite();
    SW_REQUIRE_NOT_NULL( connection );
    vector<SQLMigrationRunner::Migration> listMigration;
    SQLMigrationRunner::Migration&        first = listMigration.emplace_back();
    first._version             = 1;
    first._name                = "first";
    first._sql                 = "CREATE TABLE made_by_first ( x INTEGER );";
    first._bBreaking           = SW_TRUE;
    SW_REQUIRE_TRUE( SQLMigrationRunnerTestAccess::apply( *connection, listMigration, UnixMilliseconds{ 1 } ) );
    SW_REQUIRE_TRUE( SQLMigrationRunnerTestAccess::apply( *connection, listMigration, UnixMilliseconds{ 2 } ) );
    SQLRowSet rowSet;
    SW_REQUIRE_TRUE( connection->execute( "SELECT version FROM sw_schema_breaking", nullptr, 0, &rowSet ) == SQLResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), rowSet._listRow.size() );
    SW_EXPECT_EQUAL( int64( 1 ), rowSet._listRow[0][0]._integer );
}

/**
 * @brief 기록 표를 만들다 고유 키 위반을 받으면 다른 서버가 방금 만든 것이다 — 계속한다.
 * @details 결함: PostgreSQL 의 `CREATE TABLE IF NOT EXISTS` 는 동시에 돌면 진 쪽이 23505 를 받는다. 서버 여럿이 함께 뜰 때 하나가 기동에 실패했다. 머리말의 "서버 여러 대가 동시에 시작해도" 와 어긋났다.
 */
SW_TEST_CASE( SQLMigrationRunnerTest, LostHistoryTableRaceIsNotAFailure )
{
    test::FakeSQLDriver driver;
    driver.addResult( "CREATE TABLE IF NOT EXISTS", SQLResult::Constraint );
    string error;
    SW_EXPECT_TRUE( SQLMigrationRunnerTestUtil::applyTwo( driver ) );
    SW_EXPECT_EQUAL( 1, driver.countSQL( "COMMIT" ) );
}

/** @brief 트랜잭션을 열기 전의 실패는 되돌릴 것이 없다. 연 뒤의 실패는 모두 되돌리고 커밋하지 않는다. */
SW_TEST_CASE( SQLMigrationRunnerTest, FailuresRollBackOnlyWhatWasOpened )
{
    struct FailureCase
    {
        const utf8* _pFragment;
        int32       _expectedRollbackCount;
        int32       _expectedCommitCount;
    };
    const FailureCase arrCase[] = {
        {"CREATE TABLE IF NOT EXISTS", 0, 0},
        {               "BEGIN WRITE", 0, 0},
        {              "LOCK HISTORY", 1, 0},
        {  "SELECT version, checksum", 1, 0},
        {             "CREATE SECOND", 1, 0},
        {     "INSERT INTO sw_schema", 1, 0},
        {                    "COMMIT", 1, 1},
    };
    for ( const FailureCase& failure : arrCase )
    {
        test::FakeSQLDriver driver;
        driver.addResult( failure._pFragment, SQLResult::Error );
        string error;
        error = test::TestRunner::describeError( SQLMigrationRunnerTestUtil::applyTwo( driver ) );
        SW_EXPECT_FALSE( error.empty() );
        SW_EXPECT_TRUE_MSG( error.empty() == false, failure._pFragment );
        SW_EXPECT_EQUAL( failure._expectedRollbackCount, driver.countSQL( "ROLLBACK" ) );
        SW_EXPECT_EQUAL( failure._expectedCommitCount, driver.countSQL( "COMMIT" ) );
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// 실제 SQLite — 되돌리기가 정말 되돌린다
// ---------------------------------------------------------------------------------------------------------------------

SW_TEST_CASE( SQLMigrationRunnerTest, FailedRunLeavesTheSQLiteDatabaseUntouched )
{
    unique_ptr<ISQLConnection> connection = SQLMigrationRunnerTestUtil::openSQLite();
    SW_REQUIRE_NOT_NULL( connection );
    vector<SQLMigrationRunner::Migration> listMigration;
    SQLMigrationRunner::Migration&        good = listMigration.emplace_back();
    good._version             = 1;
    good._name                = "good";
    good._sql                 = "CREATE TABLE made_by_good ( x {{blob}} );";
    SQLMigrationRunner::Migration& bad         = listMigration.emplace_back();
    bad._version              = 2;
    bad._name                 = "bad";
    bad._sql                  = "THIS IS NOT SQL;";

    string error;
    error = test::TestRunner::describeError( SQLMigrationRunnerTestAccess::apply( *connection, listMigration, UnixMilliseconds{ 1 } ) );
    SW_EXPECT_FALSE( error.empty() );
    SW_EXPECT_TRUE( error.empty() == false );
    SQLRowSet rowSet;
    SW_REQUIRE_TRUE( connection->execute( "SELECT count( * ) FROM sqlite_master WHERE name = 'made_by_good'", nullptr, 0, &rowSet ) == SQLResult::Ok );
    SW_EXPECT_EQUAL( int64( 0 ), rowSet._listRow[0][0]._integer );
    SW_REQUIRE_TRUE( connection->execute( "SELECT count( * ) FROM sw_schema_migration", nullptr, 0, &rowSet ) == SQLResult::Ok );
    SW_EXPECT_EQUAL( int64( 0 ), rowSet._listRow[0][0]._integer );

    listMigration.pop_back();
    {
        const expected<void> result = SQLMigrationRunnerTestAccess::apply( *connection, listMigration, UnixMilliseconds{ 1 } );
        SW_REQUIRE_TRUE_MSG( result.has_value(), result.has_value() ? string_view{} : result.error().message() ); // 트랜잭션을 남기지 않았으니 다시 된다
    }
    {
        const expected<void> result = SQLMigrationRunnerTestAccess::apply( *connection, listMigration, UnixMilliseconds{ 2 } );
        SW_REQUIRE_TRUE_MSG( result.has_value(), result.has_value() ? string_view{} : result.error().message() ); // 두 번째는 할 일이 없다
    }
    SW_REQUIRE_TRUE( connection->execute( "SELECT count( * ) FROM sw_schema_migration", nullptr, 0, &rowSet ) == SQLResult::Ok );
    SW_EXPECT_EQUAL( int64( 1 ), rowSet._listRow[0][0]._integer );

    listMigration[0]._sql += " -- edited";
    SW_EXPECT_FALSE( SQLMigrationRunnerTestAccess::apply( *connection, listMigration, UnixMilliseconds{ 3 } ) );
}

// ---------------------------------------------------------------------------------------------------------------------
// 목록 읽기
// ---------------------------------------------------------------------------------------------------------------------

/** @brief 저장소의 실제 폴더가 두 드라이버 모두에서 읽힌다. 방언 분기는 그 드라이버 파일을 쓴다. */
SW_TEST_CASE( SQLMigrationRunnerTest, ShippedFoldersLoad )
{
    string               error;
    vector<SQLMigrationRunner::Migration> listSQLite;
    {
        const expected<void> result = SQLMigrationRunner::loadMigrations( "common/sql/service_store", "sqlite", listSQLite );
        SW_REQUIRE_TRUE_MSG( result.has_value(), result.has_value() ? string_view{} : result.error().message() );
    }
    vector<SQLMigrationRunner::Migration> listPostgres;
    {
        const expected<void> result = SQLMigrationRunner::loadMigrations( "common/sql/service_store", "postgres", listPostgres );
        SW_REQUIRE_TRUE_MSG( result.has_value(), result.has_value() ? string_view{} : result.error().message() );
    }
    SW_REQUIRE_EQUAL( size_t( 1 ), listSQLite.size() ); // 첫 판 하나
    SW_REQUIRE_EQUAL( size_t( 1 ), listPostgres.size() );
    SW_EXPECT_TRUE( listSQLite[0]._sql != listPostgres[0]._sql ); // 방언 분기

    vector<SQLMigrationRunner::Migration> listLocal;
    SW_EXPECT_TRUE( SQLMigrationRunner::loadMigrations( "common/sql/local_store", "sqlite", listLocal ) );
    vector<string> listDriverName;
    {
        const expected<void> result = SQLMigrationRunner::collectDialectDriverNames( "common/sql/service_store", listDriverName );
        SW_REQUIRE_TRUE_MSG( result.has_value(), result.has_value() ? string_view{} : result.error().message() );
    }
    SW_EXPECT_EQUAL( size_t( 2 ), listDriverName.size() );
}

SW_TEST_CASE( SQLMigrationRunnerTest, ListPicksDialectFileAndNormalizesLineEnds )
{
    MigrationFolderFixture fixture;
    fixture.writeList( { "0000_a", "0001_b" } );
    fixture.write( "0000_a.sql", "COMMON\r\nA" );
    fixture.write( "0000_a.alpha.sql", "ALPHA A" );
    fixture.write( "0001_b.sql", "COMMON B" );

    string               error;
    vector<SQLMigrationRunner::Migration> listAlpha;
    {
        const expected<void> result = fixture.load( "alpha", listAlpha );
        SW_REQUIRE_TRUE_MSG( result.has_value(), result.has_value() ? string_view{} : result.error().message() );
    }
    SW_REQUIRE_EQUAL( size_t( 2 ), listAlpha.size() );
    SW_EXPECT_EQUAL( string( "ALPHA A" ), listAlpha[0]._sql );
    SW_EXPECT_EQUAL( 0, listAlpha[0]._version );
    SW_EXPECT_EQUAL( string( "a" ), listAlpha[0]._name );
    SW_EXPECT_EQUAL( string( "COMMON B" ), listAlpha[1]._sql );

    vector<SQLMigrationRunner::Migration> listBeta;
    {
        const expected<void> result = fixture.load( "beta", listBeta );
        SW_REQUIRE_TRUE_MSG( result.has_value(), result.has_value() ? string_view{} : result.error().message() );
    }
    SW_REQUIRE_EQUAL( size_t( 2 ), listBeta.size() );
    SW_EXPECT_EQUAL( string( "COMMON\nA" ), listBeta[0]._sql ); // 체크아웃의 줄 끝이 체크섬을 바꾸지 않는다
}

SW_TEST_CASE( SQLMigrationRunnerTest, ListRejectsBadShapes )
{
    SW_EXPECT_LOG( "Serialization.UnknownEnumerator" ); // 모르는 호환성 `Maybe`
    MigrationFolderFixture fixture;
    fixture.write( "0000_a.sql", "A" );
    string               error;
    vector<SQLMigrationRunner::Migration> listMigration;

    fixture.write( SQLMigrationRunner::kListFileName, "<Other />" );
    error = test::TestRunner::describeError( fixture.load( "alpha", listMigration ) );
    SW_EXPECT_FALSE( error.empty() );
    fixture.write( SQLMigrationRunner::kListFileName, "<SQLMigrationList extra=\"1\"><Migration name=\"0000_a\" /></SQLMigrationList>" );
    error = test::TestRunner::describeError( fixture.load( "alpha", listMigration ) );
    SW_EXPECT_FALSE( error.empty() );
    fixture.write( SQLMigrationRunner::kListFileName, "<SQLMigrationList></SQLMigrationList>" );
    error = test::TestRunner::describeError( fixture.load( "alpha", listMigration ) );
    SW_EXPECT_FALSE( error.empty() );
    fixture.write( SQLMigrationRunner::kListFileName, "<SQLMigrationList><Other name=\"0000_a\" /></SQLMigrationList>" );
    error = test::TestRunner::describeError( fixture.load( "alpha", listMigration ) );
    SW_EXPECT_FALSE( error.empty() );
    fixture.write( SQLMigrationRunner::kListFileName, "<SQLMigrationList><Migration name=\"0000_a\" more=\"x\" /></SQLMigrationList>" );
    error = test::TestRunner::describeError( fixture.load( "alpha", listMigration ) );
    SW_EXPECT_FALSE( error.empty() );
    // 호환성은 기본값이 없다 — 빠지거나 모르는 값이면 오류다.
    fixture.write( SQLMigrationRunner::kListFileName, "<SQLMigrationList><Migration name=\"0000_a\" /></SQLMigrationList>" );
    error = test::TestRunner::describeError( fixture.load( "alpha", listMigration ) );
    SW_EXPECT_TRUE( error.find( "compatibility" ) != string::npos );
    fixture.write( SQLMigrationRunner::kListFileName, "<SQLMigrationList><Migration name=\"0000_a\" compatibility=\"Maybe\" /></SQLMigrationList>" );
    error = test::TestRunner::describeError( fixture.load( "alpha", listMigration ) );
    SW_EXPECT_FALSE( error.empty() );
    fixture.write( SQLMigrationRunner::kListFileName, "<SQLMigrationList><Migration name=\"0000_a\" compatibility=\"Backward\" more=\"x\" /></SQLMigrationList>" );
    error = test::TestRunner::describeError( fixture.load( "alpha", listMigration ) );
    SW_EXPECT_FALSE( error.empty() );
    fixture.writeList( { "first" } ); // 번호가 없는 이름
    error = test::TestRunner::describeError( fixture.load( "alpha", listMigration ) );
    SW_EXPECT_FALSE( error.empty() );
    fixture.writeList( { "0000_a.alpha" } ); // 목록에는 방언을 적지 않는다
    SW_EXPECT_FALSE( fixture.load( "alpha", listMigration ) );
}

SW_TEST_CASE( SQLMigrationRunnerTest, NumbersMustRunWithoutGaps )
{
    MigrationFolderFixture fixture;
    fixture.writeList( { "0000_a", "0002_c" } );
    fixture.write( "0000_a.sql", "A" );
    fixture.write( "0002_c.sql", "C" );
    string               error;
    vector<SQLMigrationRunner::Migration> listMigration;
    error = test::TestRunner::describeError( fixture.load( "alpha", listMigration ) );
    SW_EXPECT_FALSE( error.empty() );
    SW_EXPECT_TRUE( error.find( "without gaps" ) != string::npos );
}

/** @brief 목록에 빠뜨린 파일은 조용히 건너뛰지 않는다. */
SW_TEST_CASE( SQLMigrationRunnerTest, FileMissingFromTheListIsRefused )
{
    MigrationFolderFixture fixture;
    fixture.writeList( { "0000_a" } );
    fixture.write( "0000_a.sql", "A" );
    fixture.write( "0001_forgotten.sql", "B" );
    string               error;
    vector<SQLMigrationRunner::Migration> listMigration;
    error = test::TestRunner::describeError( fixture.load( "alpha", listMigration ) );
    SW_EXPECT_FALSE( error.empty() );
    SW_EXPECT_TRUE( error.find( "0001_forgotten" ) != string::npos );
}

/** @brief 이름이 틀린 파일도 건너뛰지 않는다. */
SW_TEST_CASE( SQLMigrationRunnerTest, BadlyNamedFileIsRefused )
{
    MigrationFolderFixture fixture;
    fixture.writeList( { "0000_a" } );
    fixture.write( "0000_a.sql", "A" );
    fixture.write( "notes.sql", "B" );
    string               error;
    vector<SQLMigrationRunner::Migration> listMigration;
    error = test::TestRunner::describeError( fixture.load( "alpha", listMigration ) );
    SW_EXPECT_FALSE( error.empty() );
    SW_EXPECT_TRUE( error.find( "notes.sql" ) != string::npos );
}

SW_TEST_CASE( SQLMigrationRunnerTest, DriverWithoutItsFileIsRefusedAndNamesAreCollected )
{
    MigrationFolderFixture fixture;
    fixture.writeList( { "0000_a" } );
    fixture.write( "0000_a.alpha.sql", "ALPHA" );
    fixture.write( "0000_a.beta.sql", "BETA" );
    string               error;
    vector<SQLMigrationRunner::Migration> listMigration;
    error = test::TestRunner::describeError( fixture.load( "gamma", listMigration ) ); // 공통 파일도 없다 — 다른 방언으로 대신하지 않는다
    SW_EXPECT_FALSE( error.empty() );
    SW_EXPECT_TRUE( error.find( "gamma" ) != string::npos );

    vector<string> listDriverName{ "alpha" };
    {
        const expected<void> result = SQLMigrationRunner::collectDialectDriverNames( fixture._folderID, listDriverName );
        SW_REQUIRE_TRUE_MSG( result.has_value(), result.has_value() ? string_view{} : result.error().message() );
    }
    SW_EXPECT_EQUAL( size_t( 2 ), listDriverName.size() ); // 겹치지 않게 더한다
}

SW_TEST_FILE_END()
