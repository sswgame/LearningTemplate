/**
 * @file SQLiteDriver.cpp
 * @brief SQLite 드라이버입니다. 이 키트의 이 파일만 sqlite3 를 압니다. 접속 문자열은 DB 파일 경로이며 작업 폴더 기준 상대 경로와 절대 경로를 모두 쓸 수 있습니다.
 * @details 연결마다 WAL, synchronous FULL, busy_timeout 5초를 설정한다. 준비된 문장은 SQL 문마다 캐시한다. 비밀은 쓰지 않으며 접근 제어는 파일 권한이 맡는다.
 *          드라이버는 레지스트리 등록(`OwnedSQLDriverRegistration`)으로만 닿고 이름으로 부르는 곳이 없어 헤더를 두지 않는다.
 */
#include "pch.h"

#include "Core/Container/unordered_map.h"
#include "Core/File/FileUtil.h"
#include "Core/File/FileWriteTarget.h"
#include "Core/Memory/Int32MemoryCallbacks.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Kits/Feature/Storage/SQLStore/Runtime/SQLConnectionState.h"
#include "Game/Framework/Kits/Feature/Storage/SQLStore/Runtime/SQLDriverRegistry.h"
#include "Game/Framework/Runtime/Base/SQL/ISQLDriver.h"

#include <limits>
#include <sqlite3.h>

namespace sw
{
    /**
     * @class SQLiteDriver
     * @brief SQLite 드라이버입니다. 상태가 없으므로 모든 워커가 하나를 같이 씁니다.
     */
    class SQLiteDriver final : public ISQLDriver
    {
    private:
        /** @brief 다른 연결의 잠금을 기다리는 시한입니다. `sqlite3_busy_timeout` 으로 열자마자 건다 - 설정 문장에 섞어 적으면 순서에 기대게 된다. */
        static constexpr int32 kBusyTimeoutMilliseconds = 5000;

        /** @brief 파일이 아닌 메모리 DB 의 연결 이름입니다(SQLite 규약). */
        static constexpr string_view kMemoryDatabase = ":memory:";

        /** @brief 연결마다 한 번 도는 설정 문장입니다(잠금 시한은 이미 걸려 있어 이 문장들의 순서와 무관하게 지켜진다). WAL 은 읽기와 쓰기가 서로 막지 않게 하고, synchronous FULL 은 거래의 커밋이 정전에도 남게 한다. */
        /// 로컬 슬롯 DB 는 사용자 폴더의 파일이라 밖에서 고칠 수 있다. `trusted_schema = OFF` 는 그 파일의 뷰 · 트리거 · CHECK · 기본값이 검증 안 된 SQL 함수를 부르지 못하게 한다(마이그레이션은 테이블과 행만 만든다).
        /// https://www.sqlite.org/pragma.html#pragma_trusted_schema
        static constexpr const utf8* kSetupSQL = "PRAGMA trusted_schema = OFF; PRAGMA journal_mode = WAL; PRAGMA synchronous = FULL; PRAGMA foreign_keys = ON;";

        static constexpr SQLDialect kDialect{ "sqlite",
                                              "BLOB",
                                              "TEXT",
                                              "INTEGER PRIMARY KEY AUTOINCREMENT",
                                              "BEGIN IMMEDIATE",
                                              "UPDATE sw_store_counter SET value = value + 1 WHERE name = 'commit_version' RETURNING value",
                                              "",
                                              "BEGIN DEFERRED" }; // WAL 의 읽기 트랜잭션은 첫 읽기의 시점을 끝까지 본다

        static SQLResult toSQLResult( int32 code )
        {
            // 고유 키 · 기본 키만 Constraint 다(`SQLResult::Constraint` · PostgreSQL 23505 와 같다). NOT NULL · CHECK · 외래 키는 다시 해도 같은 오류인데 Conflict 로 올라가 재시도를 돌게 했다.
            const bool bKeyConstraint = code == SQLITE_CONSTRAINT_UNIQUE || code == SQLITE_CONSTRAINT_PRIMARYKEY || code == SQLITE_CONSTRAINT_ROWID;
            if ( bKeyConstraint )
                return SQLResult::Constraint;
            switch ( code & 0xFF ) // 확장 코드에서 기본 코드를 뽑는다
            {
                case SQLITE_OK:
                case SQLITE_DONE:
                case SQLITE_ROW:
                    return SQLResult::Ok;
                case SQLITE_BUSY:
                case SQLITE_LOCKED:
                    return SQLResult::Busy;
                case SQLITE_IOERR:
                case SQLITE_CANTOPEN:
                case SQLITE_CORRUPT:
                case SQLITE_NOTADB:
                    return SQLResult::ConnectionLost;
                default:
                    return SQLResult::Error;
            }
        }

        /** @brief 연결 하나입니다. 연 워커 스레드 하나만 쓰며 SQLITE_OPEN_NOMUTEX 로 엽니다. */
        class SQLiteConnection final : public ISQLConnection
        {
        public:
            explicit SQLiteConnection( sqlite3* pDatabase )
                : _cache{}
                , _state{}
                , _pDatabase{ pDatabase }
            {
            }

            ~SQLiteConnection() override
            {
                for ( auto& [sql, pStatement] : _cache )
                {
                    sqlite3_finalize( pStatement );
                }
                sqlite3_close_v2( _pDatabase );
            }

            SQLResult execute( string_view sql, const SQLValue* pParam, int32 paramCount, SQLRowSet* pOutRowSet ) override
            {
                _state.beginCall();
                if ( pOutRowSet != nullptr )
                    pOutRowSet->clear();
                SQLResult     prepareResult = SQLResult::Ok;
                sqlite3_stmt* pStatement    = getOrPrepare( sql, prepareResult );
                if ( pStatement == nullptr )
                    return finish( prepareResult );
                // 자리 수가 다른 호출은 고칠 수 없는 잘못이다 - 예전에는 모자란 칸이 NULL 로, 남는 값은 버려져 다른 문장이 말없이 돌았다.
                if ( sqlite3_bind_parameter_count( pStatement ) != paramCount )
                {
                    _state.setError( "the statement and the parameter list differ in length" );
                    return finish( SQLResult::Error );
                }
                for ( int32 paramIndex = 0; paramIndex < paramCount; ++paramIndex )
                {
                    const int32 bindCode = bindValue( pStatement, paramIndex + 1, pParam[paramIndex] );
                    if ( bindCode != SQLITE_OK )
                    {
                        _state.setError( sqlite3_errstr( bindCode ) );
                        sqlite3_clear_bindings( pStatement );
                        return finish( toSQLResult( bindCode ) );
                    }
                }
                bool  bColumnsReadable = true;
                int32 code             = sqlite3_step( pStatement );
                while ( code == SQLITE_ROW )
                {
                    if ( pOutRowSet != nullptr && bColumnsReadable )
                        bColumnsReadable = readRow( pStatement, pOutRowSet->_listRow.emplace_back() );
                    code = sqlite3_step( pStatement );
                }
                SQLResult result = toSQLResult( code );
                if ( result != SQLResult::Ok )
                {
                    _state.setError( sqlite3_errmsg( _pDatabase ) ); // 아래 `sqlite3_reset` 이 글을 바꾸기 전에 복사한다
                }
                else if ( bColumnsReadable == false )
                {
                    result = SQLResult::Error;
                    _state.setError( "a column holds a REAL value and SQLValue has no floating type" );
                    pOutRowSet->clear();
                }
                // 읽기 문은 행을 바꾸지 않는다 - `sqlite3_changes64` 는 앞선 쓰기의 수를 그대로 돌려주어 SELECT 의 바뀐 행 수가 낡은 값이었다.
                if ( pOutRowSet != nullptr && result == SQLResult::Ok )
                    pOutRowSet->_affectedRowCount = sqlite3_stmt_readonly( pStatement ) != 0 ? 0 : sqlite3_changes64( _pDatabase );
                sqlite3_reset( pStatement );
                sqlite3_clear_bindings( pStatement );
                return finish( result );
            }

            SQLResult executeScript( string_view sql ) override
            {
                _state.beginCall();
                if ( sql.empty() )
                    return SQLResult::Ok;
                utf8*        pError = nullptr;
                const string text( sql );
                const int32  code = sqlite3_exec( _pDatabase, text.c_str(), nullptr, nullptr, &pError );
                if ( pError != nullptr )
                {
                    _state.setError( pError );
                    sqlite3_free( pError );
                }
                return finish( toSQLResult( code ) );
            }

            const SQLDialect& getDialect() const override { return kDialect; }
            const utf8*       getLastErrorText() const override { return _state.getLastErrorText(); }
            bool              isAlive() const override { return _state.isAlive(); }

        private:
            /** @brief 준비된 문장을 찾거나 만듭니다. 못 만들면 nullptr 과 까닭(@p outFailure)입니다 - 끊김 · 잠금을 문법 오류로 뭉개면 풀이 다시 열지 못한다. */
            sqlite3_stmt* getOrPrepare( string_view sql, SQLResult& outFailure )
            {
                sqlite3_stmt** const ppCached = _cache.find( sql );
                if ( ppCached != nullptr )
                    return *ppCached;
                sqlite3_stmt* pStatement = nullptr;
                const utf8*   pTail      = nullptr;
                const int32   code       = sqlite3_prepare_v3( _pDatabase, sql.data(), static_cast<int32>( sql.size() ), SQLITE_PREPARE_PERSISTENT, &pStatement, &pTail );
                if ( code != SQLITE_OK )
                {
                    _state.setError( sqlite3_errmsg( _pDatabase ) );
                    outFailure = toSQLResult( code );
                    return nullptr;
                }
                // 문 하나만 받는다 - 예전에는 첫 문 뒤를 말없이 버려 적은 SQL 과 다른 일을 했다(PostgreSQL 의 PQprepare 는 거절한다). 여러 문은 `executeScript` 다.
                const bool bSingleStatement = pStatement != nullptr && StringUtil::trim( string_view( pTail, static_cast<size_t>( sql.data() + sql.size() - pTail ) ) ).empty(); // `sql` 은 NUL 로 끝나지 않을 수 있다
                if ( bSingleStatement == false )
                {
                    sqlite3_finalize( pStatement );
                    _state.setError( "execute takes exactly one statement" );
                    outFailure = SQLResult::Error;
                    return nullptr;
                }
                _cache.insert( sql, pStatement );
                return pStatement;
            }

            [[nodiscard]] static int32 bindValue( sqlite3_stmt* pStatement, int32 position, const SQLValue& value )
            {
                // 빈 문자열과 빈 바이트도 NULL 이 아니다. 데이터 포인터가 nullptr 이면 sqlite3 가 NULL 로 바인딩하므로 따로 바인딩한다.
                // 글 · 바이트는 SQLITE_STATIC 으로 빌려 준다. SQLITE_TRANSIENT 는 sqlite 가 제 사본을 만들고 지우지 않은 채 놓아 비밀 칸이 힙에 남는다.
                // 빌린 값은 `execute` 가 끝나기 전에 `sqlite3_clear_bindings` 로 놓는다(모든 길이 지난다) — 그때까지 @p value 가 산다.
                // 길이 인자는 int 다. 잘라 넘기면 음수 길이가 되어 글은 NUL 까지만 묶이고 바이트는 정의되지 않은 동작이다.
                if ( value._bytes.size() > static_cast<size_t>( std::numeric_limits<int32>::max() ) )
                    return SQLITE_TOOBIG;
                switch ( value._type )
                {
                    case SQLValueType::Null:
                    {
                        return sqlite3_bind_null( pStatement, position );
                    }
                    case SQLValueType::Int64:
                    {
                        return sqlite3_bind_int64( pStatement, position, value._integer );
                    }
                    case SQLValueType::Text:
                    {
                        const utf8* pText = value._bytes.empty() ? "" : value._bytes.revealText().data();
                        return sqlite3_bind_text( pStatement, position, pText, static_cast<int32>( value._bytes.size() ), SQLITE_STATIC );
                    }
                    case SQLValueType::Blob:
                    {
                        if ( value._bytes.empty() )
                            return sqlite3_bind_zeroblob( pStatement, position, 0 );
                        return sqlite3_bind_blob( pStatement, position, value._bytes.reveal().data(), static_cast<int32>( value._bytes.size() ), SQLITE_STATIC );
                    }
                }
                return SQLITE_MISUSE;
            }

            /** @brief 행 하나를 읽습니다. `SQLValue` 로 담을 수 없는 칸(REAL)이 있으면 false 입니다 - 예전에는 NULL 로 읽혀 값이 말없이 사라졌다. */
            [[nodiscard]] static bool readRow( sqlite3_stmt* pStatement, vector<SQLValue>& outListValue )
            {
                const int32 columnCount = sqlite3_column_count( pStatement );
                for ( int32 columnIndex = 0; columnIndex < columnCount; ++columnIndex )
                {
                    SQLValue&   value      = outListValue.emplace_back();
                    const int32 columnType = sqlite3_column_type( pStatement, columnIndex );
                    switch ( columnType )
                    {
                        case SQLITE_INTEGER:
                        {
                            value._type    = SQLValueType::Int64;
                            value._integer = sqlite3_column_int64( pStatement, columnIndex );
                            break;
                        }
                        case SQLITE_TEXT:
                        case SQLITE_BLOB:
                        {
                            value._type        = columnType == SQLITE_TEXT ? SQLValueType::Text : SQLValueType::Blob;
                            const uint8* pData = static_cast<const uint8*>( sqlite3_column_blob( pStatement, columnIndex ) );
                            const int32  size  = sqlite3_column_bytes( pStatement, columnIndex );
                            if ( pData != nullptr && size > 0 )
                                value._bytes = SecretBytes( pData, static_cast<size_t>( size ) );
                            break;
                        }
                        case SQLITE_FLOAT:
                        {
                            return false;
                        }
                        default:
                        {
                            value._type = SQLValueType::Null;
                            break;
                        }
                    }
                }
                return true;
            }

            /** @brief 결과를 돌려줍니다. 실패의 오류 글은 앞서 적은 것이 없으면 `sqlite3_errmsg` 다. */
            SQLResult finish( SQLResult result ) { return _state.finish( result, sqlite3_errmsg( _pDatabase ) ); }

        private:
            SQLStatementCache<sqlite3_stmt*> _cache;
            SQLConnectionState               _state;
            sqlite3*                         _pDatabase;
        };

    public:
        /**
         * @brief SQLite 의 할당을 엔진 할당기로 돌립니다. 드라이버는 키트를 올릴 때 서므로 첫 연결보다 먼저다(초기화 뒤의 `SQLITE_CONFIG_MALLOC` 은 거절된다).
         * @details 키트를 다시 올리면 sqlite3 는 이미 초기화돼 있어 `SQLITE_MISUSE` 가 온다. 앞 판이 건 것이 Core 의 함수라 그대로 맞다.
         *          출처: https://www.sqlite.org/c3ref/c_config_covering_index_scan.html#sqliteconfigmalloc , https://www.sqlite.org/c3ref/mem_methods.html
         */
        SQLiteDriver()
        {
            sqlite3_mem_methods methods{ &Int32MemoryCallbacks::allocate, &Memory::free, &Int32MemoryCallbacks::reallocate, &Int32MemoryCallbacks::getAllocationSize,
                                         &Int32MemoryCallbacks::roundUpSize, &Int32MemoryCallbacks::initialize, &Int32MemoryCallbacks::shutdown, nullptr };
            const int32         code = sqlite3_config( SQLITE_CONFIG_MALLOC, &methods );
            if ( code != SQLITE_OK && code != SQLITE_MISUSE )
                SW_LOW_LEVEL_ERROR_ID( "SQLiteDriver.AllocatorRefused", "[SQLiteDriver] SQLite 가 엔진 할당기를 거절했습니다(%d)", code ); // 정적 등록 중이라 로거보다 아래 층으로 낸다
        }

        const utf8*                          getName() const override { return "sqlite"; }
        expected<unique_ptr<ISQLConnection>> openConnection( string_view connection, string_view secret ) override;
    };

    expected<unique_ptr<ISQLConnection>> SQLiteDriver::openConnection( string_view connection, string_view /*secret*/ )
    {
        if ( connection.empty() )
            return unexpected( Error{ Error::Type::InvalidArgument, "sqlite connection needs a database file path" } );
        const string path( connection );
        // SQLite 가 경로를 스스로 열어 만들고 쓴다 — `FileUtil` 의 쓰기 입구를 지나지 않으므로 게이트를 직접 묻는다(메모리 DB 는 파일이 아니다). 판정 뒤 링크를 바꾸는 경합은 남는다.
        if ( string_view( path ) != kMemoryDatabase && FileWriteTarget::open( FileUtil::toDiskPath( path ) ).has_value() == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "the sqlite open was refused by the file write gate", path } );
        sqlite3*    pDatabase = nullptr;
        const int32 flags     = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOMUTEX; // 연결은 한 스레드만 쓴다
        if ( sqlite3_open_v2( path.c_str(), &pDatabase, flags, nullptr ) != SQLITE_OK )
        {
            Error error{ Error::Type::ExternalFailure, "sqlite open failed", path };
            error.appendDetail( ": " ).appendDetail( pDatabase != nullptr ? sqlite3_errmsg( pDatabase ) : "out of memory" );
            sqlite3_close_v2( pDatabase );
            return unexpected( error );
        }
        // 잠금 시한을 어떤 문장보다 먼저 건다 - 새 파일을 여러 작업자가 동시에 열면 WAL 로 바꾸는 첫 문장이 서로 잠가("database is locked"), 늦게 건 시한은 그 문장을 지키지 못한다.
        // API 로 걸어 설정 문장의 순서에서 떼어 놓았다(SQLite 를 여는 곳은 이 함수 하나다).
        sqlite3_busy_timeout( pDatabase, kBusyTimeoutMilliseconds );
        sqlite3_extended_result_codes( pDatabase, 1 ); // 제약 종류를 가른다(`toSQLResult`)
        // 방어 모드는 `writable_schema` · 그림자 테이블 쓰기 같은 파일을 일부러 깨는 SQL 을 끈다. 켜지 못하면 그 연결을 쓰지 않는다(폴백 없음).
        // https://www.sqlite.org/c3ref/c_dbconfig_defensive.html
        if ( sqlite3_db_config( pDatabase, SQLITE_DBCONFIG_DEFENSIVE, 1, nullptr ) != SQLITE_OK )
        {
            Error error{ Error::Type::ExternalFailure, "sqlite defensive mode could not be enabled", path };
            sqlite3_close_v2( pDatabase );
            return unexpected( error );
        }
        utf8*       pError = nullptr;
        const int32 code   = sqlite3_exec( pDatabase, kSetupSQL, nullptr, nullptr, &pError );
        if ( code != SQLITE_OK )
        {
            Error error{ Error::Type::ExternalFailure, "sqlite setup failed", path };
            error.appendDetail( ": " ).appendDetail( pError != nullptr ? pError : sqlite3_errmsg( pDatabase ) );
            sqlite3_free( pError );
            sqlite3_close_v2( pDatabase );
            return unexpected( error );
        }
        return unique_ptr<ISQLConnection>( make_unique<SQLiteConnection>( pDatabase ) );
    }

    // 모듈이 로드되면 이 드라이버를 레지스트리에 올리고, 언로드되면 내린다.
    const OwnedSQLDriverRegistration<SQLiteDriver> s_sqliteDriverRegistration{};
} // namespace sw
