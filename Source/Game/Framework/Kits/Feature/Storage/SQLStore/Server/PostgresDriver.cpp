/**
 * @file PostgresDriver.cpp
 * @brief PostgreSQL 드라이버(libpq)입니다. 이 파일만 libpq 를 알며 서버 전용입니다(Game_Server_SQLStore).
 * @details 문장 · 값 · SQLSTATE 변환은 libpq 없이 테스트하도록 `PostgresCodec` 에 있다.
 *          접속 문자열은 libpq 의 키워드 형식(`host=127.0.0.1 port=5432 dbname=game user=game`)이나 URI(`postgresql://user@db.example:5432/db?sslmode=verify-full`)를 쓴다.
 *          이 기계 밖의 host 는 `sslmode=verify-full` 이 있어야 연다(`PostgresCodec::validateTransportSecurity`). 환경 변수가 채울 `hostaddr` 도 보고, `service` 는 받지 않는다.
 *          비밀번호는 접속 문자열이 아니라 `secret` 으로 따로 받는다. 서버 설정의 환경 변수에서 읽은 값이다.
 *          자리표시자 `?` 는 SQL 문마다 한 번 `$1..$n` 으로 바꿔 준비된 문장으로 캐시한다.
 *          결과는 이진 형식(int8, int4, int2, bytea, text)으로 받고, bytea 매개변수도 이진으로 보낸다.
 *          SQLSTATE 로 제약 위반(23505), 직렬화 실패(40001, 40P01), 연결 끊김(08xxx)을 구분한다.
 *          연결마다 `SET TIME ZONE 'UTC'` 를 실행하고 서버 알림(NOTICE)은 버린다.
 *          드라이버는 레지스트리 등록(`OwnedSQLDriverRegistration`)으로만 닿고 이름으로 부르는 곳이 없어 헤더를 두지 않는다.
 */
#include "pch.h"

#include "Core/Container/unordered_map.h"
#include "Core/Identity/IDAllocator.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Kits/Feature/Storage/SQLStore/Runtime/SQLConnectionState.h"
#include "Game/Framework/Kits/Feature/Storage/SQLStore/Runtime/SQLDriverRegistry.h"
#include "Game/Framework/Kits/Feature/Storage/SQLStore/Server/PostgresCodec.h"
#include "Game/Framework/Runtime/Base/SQL/ISQLDriver.h"

#include <cstdlib>
#include <libpq-fe.h>

namespace sw
{
    /**
     * @class PostgresDriver
     * @brief PostgreSQL 드라이버입니다. 상태가 없어 하나를 모든 워커가 같이 씁니다.
     */
    class PostgresDriver final : public ISQLDriver
    {
    private:
        /**
         * @brief 접속 문자열에 `hostaddr` 가 없을 때 libpq 가 채울 값(`PGHOSTADDR` · `PGSERVICE` 가 가리킨 서비스 파일)입니다. 없으면 빈 글입니다.
         * @details `hostaddr` 가 있으면 망 연결은 `host` 가 아니라 그리로 간다 — 접속 문자열만 보면 `host=127.0.0.1` 로 통과한 평문 연결이 환경 변수가 정한 밖의 주소로 나간다.
         *          https://www.postgresql.org/docs/current/libpq-connect.html (PQconndefaults) · https://www.postgresql.org/docs/current/libpq-pgservice.html
         */
        [[nodiscard]] static expected<string> readDefaultHostAddress()
        {
            PQconninfoOption* pDefaults = PQconndefaults();
            if ( pDefaults == nullptr )
                return unexpected( Error{ Error::Type::ExternalFailure, "postgres connection defaults could not be read: out of memory" } );
            string hostAddress;
            for ( const PQconninfoOption* pOption = pDefaults; pOption->keyword != nullptr; ++pOption )
            {
                if ( string_view( pOption->keyword ) == "hostaddr" && pOption->val != nullptr )
                    hostAddress = pOption->val;
            }
            PQconninfoFree( pDefaults );
            return hostAddress;
        }

        /** @brief 접속 문자열을 libpq 로 풀어 `host` · 실제로 쓸 `hostaddr` · `sslmode` 를 `PostgresCodec::validateTransportSecurity` 에 넘깁니다. 풀 수 없으면 그 까닭입니다. */
        [[nodiscard]] static expected<void> validateTransportSecurity( const string& connection )
        {
            const expected<string> defaultHostAddress = readDefaultHostAddress();
            if ( defaultHostAddress.has_value() == false )
                return unexpected( defaultHostAddress.error() );
            utf8*             pError   = nullptr;
            PQconninfoOption* pEntries = PQconninfoParse( connection.c_str(), &pError );
            if ( pEntries == nullptr )
            {
                const Error error{ Error::Type::InvalidArgument, "postgres connection string could not be parsed", pError != nullptr ? pError : "out of memory" };
                if ( pError != nullptr )
                    PQfreemem( pError );
                return unexpected( error );
            }
            string_view host;
            string_view hostAddress;
            string_view sslMode;
            string_view service;
            for ( const PQconninfoOption* pOption = pEntries; pOption->keyword != nullptr; ++pOption )
            {
                const string_view value = pOption->val != nullptr ? string_view( pOption->val ) : string_view{}; // 적지 않은 칸은 NULL 이다(기본값을 넣지 않는다)
                if ( string_view( pOption->keyword ) == "host" )
                    host = value;
                else if ( string_view( pOption->keyword ) == "hostaddr" )
                    hostAddress = value;
                else if ( string_view( pOption->keyword ) == "sslmode" )
                    sslMode = value;
                else if ( string_view( pOption->keyword ) == "service" )
                    service = value;
            }
            if ( hostAddress.empty() )
                hostAddress = *defaultHostAddress;
            expected<void> result = PostgresCodec::validateTransportSecurity( host, hostAddress, sslMode );
            if ( service.empty() == false ) // 서비스 파일이 정하는 주소는 접속해 봐야 안다
                result = unexpected( Error{ Error::Type::InvalidArgument, "the postgres connection string must not name a service - its file could change where the connection goes" } );
            PQconninfoFree( pEntries ); // 위 보기들이 가리키던 글을 놓는다 — 결과의 오류 글은 복사본이다
            return result;
        }

        static constexpr SQLDialect kDialect{ "postgres",
                                              "BYTEA",
                                              "TEXT COLLATE \"C\"",
                                              "BIGINT GENERATED ALWAYS AS IDENTITY PRIMARY KEY",
                                              "BEGIN ISOLATION LEVEL SERIALIZABLE",
                                              "SELECT nextval( 'sw_commit_version' )",
                                              "LOCK TABLE sw_schema_migration IN EXCLUSIVE MODE",
                                              "BEGIN ISOLATION LEVEL REPEATABLE READ READ ONLY" }; // 트랜잭션 스냅샷 하나 — 원장 감사가 쪽마다 다른 시점을 읽지 않는다

        static void ignoreNotice( void* /*pArgument*/, const utf8* /*pMessage*/ )
        {
        }

        static SQLResult toSQLResult( const PGresult* pResult, const PGconn* pConnection )
        {
            const ExecStatusType status           = PQresultStatus( pResult );
            const bool           bStatusSucceeded = status == PGRES_COMMAND_OK || status == PGRES_TUPLES_OK || status == PGRES_EMPTY_QUERY;
            if ( bStatusSucceeded )
                return SQLResult::Ok;
            if ( PQstatus( pConnection ) == CONNECTION_BAD )
                return SQLResult::ConnectionLost;
            const utf8* pState = PQresultErrorField( pResult, PG_DIAG_SQLSTATE );
            return PostgresCodec::classifySQLState( pState != nullptr ? string_view( pState ) : string_view{} );
        }

        /** @brief 결과 하나를 꺼내 반환하고 지웁니다. */
        class ScopedResult
        {
        public:
            explicit ScopedResult( PGresult* pResult )
                : _pResult{ pResult }
            {
            }

            ~ScopedResult() { PQclear( _pResult ); }

            ScopedResult( const ScopedResult& )            = delete;
            ScopedResult& operator=( const ScopedResult& ) = delete;

            PGresult* get() const { return _pResult; }

        private:
            PGresult* _pResult;
        };

        /** @brief 연결 하나입니다. 연 워커 스레드 하나만 씁니다. */
        class PostgresConnection final : public ISQLConnection
        {
        public:
            explicit PostgresConnection( PGconn* pConnection )
                : _cache{}
                , _state{}
                , _pConnection{ pConnection }
                , _statementIDs{}
                , _parameters{}
            {
            }

            ~PostgresConnection() override { PQfinish( _pConnection ); }

            SQLResult execute( string_view sql, const SQLValue* pParam, int32 paramCount, SQLRowSet* pOutRowSet ) override
            {
                _state.beginCall();
                if ( pOutRowSet != nullptr )
                    pOutRowSet->clear();
                SQLResult                prepareResult = SQLResult::Ok;
                const PreparedStatement* pStatement    = getOrPrepare( sql, prepareResult );
                if ( pStatement == nullptr )
                    return prepareResult;
                // 칸 벡터는 연결 멤버라 호출마다 다시 할당하지 않는다. 비밀 칸 사본은 쓰고 나면 바로 지운다(아래 두 길).
                PostgresCodec::Parameters& parameters = _parameters;
                const expected<void>       encoded    = PostgresCodec::encodeParameters( pParam, paramCount, pStatement->_paramCount, parameters );
                if ( encoded.has_value() == false )
                {
                    StringUtil::wipeSecret( parameters._listText );
                    _state.setError( StringUtil::toString( encoded.error() ) );
                    return SQLResult::Error;
                }
                ScopedResult result{ PQexecPrepared( _pConnection, pStatement->_name.c_str(), pStatement->_paramCount, parameters._listValue.data(), parameters._listLength.data(),
                                                     parameters._listFormat.data(), 1 ) };
                StringUtil::wipeSecret( parameters._listText );
                const SQLResult sqlResult = toSQLResult( result.get(), _pConnection );
                if ( sqlResult != SQLResult::Ok )
                    return finish( sqlResult, result.get() );
                if ( pOutRowSet != nullptr )
                {
                    const expected<void> read = readRows( result.get(), *pOutRowSet );
                    if ( read.has_value() == false )
                    {
                        _state.setError( StringUtil::toString( read.error() ) );
                        pOutRowSet->clear();
                        return SQLResult::Error;
                    }
                    // PQcmdTuples 는 행 수가 없는 명령이면 빈 글을 준다 — 그때만 0 이고, 숫자가 아닌 글은 드라이버 오류다.
                    const utf8* pAffected    = PQcmdTuples( result.get() );
                    const bool  bHasRowCount = pAffected != nullptr && pAffected[0] != '\0';
                    if ( bHasRowCount && StringUtil::parseInt64( pAffected, pOutRowSet->_affectedRowCount ) == false )
                    {
                        _state.setError( "PQcmdTuples returned a non-numeric row count" );
                        return SQLResult::Error;
                    }
                }
                return SQLResult::Ok;
            }

            SQLResult executeScript( string_view sql ) override
            {
                _state.beginCall();
                if ( sql.empty() )
                    return SQLResult::Ok;
                const string text( sql );
                ScopedResult result{ PQexec( _pConnection, text.c_str() ) };
                return finish( toSQLResult( result.get(), _pConnection ), result.get() );
            }

            const SQLDialect& getDialect() const override { return kDialect; }
            const utf8*       getLastErrorText() const override { return _state.getLastErrorText(); }
            bool              isAlive() const override { return _state.isAlive() && PQstatus( _pConnection ) == CONNECTION_OK; }

        private:
            struct PreparedStatement
            {
                string _name{};
                int32  _paramCount{ 0 };
            };

            /** @brief 준비된 문장을 찾거나 만듭니다. 못 만들면 nullptr 과 까닭(@p outFailure)입니다 - 예전에는 까닭을 버려 끊김 · 직렬화 실패가 호출한 쪽에는 Error 로 보였다. */
            const PreparedStatement* getOrPrepare( string_view sql, SQLResult& outFailure )
            {
                const PreparedStatement* pCached = _cache.find( sql );
                if ( pCached != nullptr )
                    return pCached;
                PreparedStatement                       statement;
                const string                            converted = PostgresCodec::convertPlaceholders( sql, statement._paramCount );
                StringBuilder<constant::buffer::kMax32> name;
                name.appendFormat( "sw_s%#", _statementIDs.allocate() ); // 연결 안에서만 쓰는 이름이라 1 부터 시작해도 된다
                statement._name = name.toString();
                ScopedResult    result{ PQprepare( _pConnection, statement._name.c_str(), converted.c_str(), statement._paramCount, nullptr ) };
                const SQLResult sqlResult = toSQLResult( result.get(), _pConnection );
                if ( sqlResult != SQLResult::Ok )
                {
                    outFailure = finish( sqlResult, result.get() );
                    return nullptr;
                }
                return &_cache.insert( sql, std::move( statement ) );
            }

            /** @brief 결과 행을 읽습니다. 담을 수 없는 칸(모르는 타입 · 틀린 정수 길이)이 있으면 false 와 까닭입니다 - 예전에는 모르는 타입의 이진 표현을 바이트로 그대로 건넸다. */
            [[nodiscard]] static expected<void> readRows( const PGresult* pResult, SQLRowSet& outRowSet )
            {
                const int32 rowCount    = PQntuples( pResult );
                const int32 columnCount = PQnfields( pResult );
                outRowSet._listRow.reserve( static_cast<size_t>( rowCount ) );
                for ( int32 rowIndex = 0; rowIndex < rowCount; ++rowIndex )
                {
                    vector<SQLValue>& listValue = outRowSet._listRow.emplace_back();
                    listValue.reserve( static_cast<size_t>( columnCount ) );
                    for ( int32 columnIndex = 0; columnIndex < columnCount; ++columnIndex )
                    {
                        SQLValue& value = listValue.emplace_back();
                        if ( PQgetisnull( pResult, rowIndex, columnIndex ) != 0 )
                            continue;
                        const uint8*   pData   = reinterpret_cast<const uint8*>( PQgetvalue( pResult, rowIndex, columnIndex ) );
                        const int32    size    = PQgetlength( pResult, rowIndex, columnIndex );
                        expected<void> decoded = PostgresCodec::decodeColumn( static_cast<uint32>( PQftype( pResult, columnIndex ) ), pData, size, value );
                        if ( decoded.has_value() == false )
                            return decoded;
                    }
                }
                return {};
            }

            /** @brief 결과를 돌려줍니다. 실패의 오류 글은 결과의 글이고, 결과가 없거나 글이 비면 연결의 글이다. */
            SQLResult finish( SQLResult result, const PGresult* pResult )
            {
                const utf8* pMessage = pResult != nullptr ? PQresultErrorMessage( pResult ) : nullptr;
                return _state.finish( result, ( pMessage != nullptr && pMessage[0] != '\0' ) ? pMessage : PQerrorMessage( _pConnection ) );
            }

        private:
            SQLStatementCache<PreparedStatement> _cache;
            SQLConnectionState                   _state;
            PGconn*                              _pConnection;
            IDAllocator<uint32>                  _statementIDs; ///< 준비된 문장 이름(sw_s1, sw_s2, …)의 번호
            PostgresCodec::Parameters            _parameters;   ///< `execute` 가 쓰는 칸 벡터(용량을 재사용한다). 비밀 칸 사본은 호출마다 지운다
        };

    public:
        const utf8*                          getName() const override { return "postgres"; }
        expected<unique_ptr<ISQLConnection>> openConnection( string_view connection, string_view secret ) override;
    };

    expected<unique_ptr<ISQLConnection>> PostgresDriver::openConnection( string_view connection, string_view secret )
    {
        // 빈 접속 문자열을 libpq 에 넘기면 환경 변수 · 기본값(localhost, OS 사용자)으로 어딘가에 붙는다 - SQLite 드라이버처럼 거절한다.
        if ( connection.empty() )
            return unexpected( Error{ Error::Type::InvalidArgument, "postgres connection needs a connection string" } );
        // 접속 문자열은 dbname 에 펼쳐 넘기고(expand_dbname) 비밀번호는 따로 넘긴다. 그래서 비밀이 접속 문자열이나 로그에 남지 않는다.
        // connect_timeout 은 기본값이고 뒤에 펼치는 접속 문자열이 덮는다 - libpq 기본은 무한 대기라 망이 막히면 워커와 shutdown 의 join 이 멈춘다.
        // statement_timeout 은 여기서 정하지 않는다 - 시작 옵션은 PgBouncer 가 거절할 수 있어, 운영 DB 의 `ALTER ROLE ... SET statement_timeout` 이 정할 자리다.
        const string   connectionText( connection );
        expected<void> transport = validateTransportSecurity( connectionText );
        if ( transport.has_value() == false )
            return unexpected( transport.error() );
        string      secretText( secret );
        const utf8* arrKeyword[] = { "connect_timeout", "dbname", secretText.empty() ? nullptr : "password", nullptr };
        const utf8* arrValue[]   = { "10", connectionText.c_str(), secretText.empty() ? nullptr : secretText.c_str(), nullptr };
        PGconn*     pConnection  = PQconnectdbParams( arrKeyword, arrValue, 1 );
        StringUtil::wipeSecret( secretText );
        if ( pConnection == nullptr )
            return unexpected( Error{ Error::Type::ExternalFailure, "postgres connection failed: out of memory" } );
        if ( PQstatus( pConnection ) != CONNECTION_OK )
        {
            const Error error{ Error::Type::ExternalFailure, "postgres connection failed", PQerrorMessage( pConnection ) }; // 연결을 닫기 전에 글을 복사한다
            PQfinish( pConnection );
            return unexpected( error );
        }
        PQsetNoticeProcessor( pConnection, &ignoreNotice, nullptr );
        PGresult*  pResult = PQexec( pConnection, "SET TIME ZONE 'UTC'" );
        const bool bOk     = PQresultStatus( pResult ) == PGRES_COMMAND_OK;
        PQclear( pResult );
        if ( bOk == false )
        {
            const Error error{ Error::Type::ExternalFailure, "postgres session setup failed", PQerrorMessage( pConnection ) }; // 연결을 닫기 전에 글을 복사한다
            PQfinish( pConnection );
            return unexpected( error );
        }
        return unique_ptr<ISQLConnection>( make_unique<PostgresConnection>( pConnection ) );
    }

    // 모듈이 로드되면 이 드라이버를 레지스트리에 올리고, 언로드되면 내린다.
    const OwnedSQLDriverRegistration<PostgresDriver> s_postgresDriverRegistration{};
} // namespace sw
