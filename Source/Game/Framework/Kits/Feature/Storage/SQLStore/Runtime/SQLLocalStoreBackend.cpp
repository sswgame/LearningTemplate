#include "pch.h"

#include "Game/Framework/Kits/Feature/Storage/SQLStore/Runtime/SQLLocalStoreBackend.h"

#include "Core/File/FileUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Time/WallClock.h"

#include "Game/Framework/Kits/Feature/Storage/SQLStore/Runtime/SQLDriverRegistry.h"
#include "Game/Framework/Kits/Feature/Storage/SQLStore/Runtime/SQLMigrationRunner.h"
#include "Game/Framework/Runtime/Base/SQL/ISQLDriver.h"
#include "Game/Framework/Runtime/Base/Save/Local/LocalSealContext.h"
#include "Game/Framework/Runtime/Base/Save/Local/LocalStoreBackendDesc.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

namespace sw
{
    namespace
    {
        struct SQLLocalStoreBackendInternal
        {
            /** @brief 로컬 슬롯이 쓰는 드라이버의 등록 이름입니다. 제품 이름은 드라이버 폴더만 알며, 레지스트리(`SQLDriverRegistry`)가 드라이버를 고릅니다. */
            static constexpr string_view kLocalSlotDriverName = "sqlite";

            /** @brief 슬롯의 쓴 시각입니다 — 파일 백엔드와 같은 파일 시계(1601 기원)라 유닉스 시각이 아니다(마이그레이션 기록은 `WallClock`). */
            static FileTimeMilliseconds makeNow() { return FileUtil::toFileTimeMilliseconds( FileUtil::getCurrentFileWriteTime() ); }

            /** @brief 팩토리가 부르는 생성 함수입니다. 디스크 자리면 `<자리>/localstore.db`, 메모리 자리면 SQLite 메모리 데이터베이스를 엽니다. */
            static expected<unique_ptr<ILocalStoreBackend>> createForLocation( const LocalStoreLocation& location, string_view gameName )
            {
                // 메모리 자리는 SQLite 의 메모리 데이터베이스다 - 그 약속(`:memory:`)은 이 바닥만 안다(예전에는 경로 글로 모든 바닥에 통했다).
                const bool                       bMemory      = location.getType() == LocalStoreLocation::Type::Memory;
                const string                     databasePath = bMemory ? string( SQLLocalStoreBackend::kMemoryDatabasePath ) : location.resolveDiskPath( gameName ).join( SQLLocalStoreBackend::kDatabaseFileName ).str();
                unique_ptr<SQLLocalStoreBackend> storage      = sw::make_unique<SQLLocalStoreBackend>();
                expected<void>                   initialized  = storage->initialize( databasePath );
                if ( initialized.has_value() == false )
                    return unexpected( initialized.error() );
                return unique_ptr<ILocalStoreBackend>( std::move( storage ) );
            }
        };
    } // namespace

    SQLLocalStoreBackend::SQLLocalStoreBackend()
        : _connection{}
    {
    }

    SQLLocalStoreBackend::~SQLLocalStoreBackend() = default;

    expected<void> SQLLocalStoreBackend::initialize( string_view databasePath )
    {
        const expected<ISQLDriver*> found = SQLDriverRegistry::findDriver( SQLLocalStoreBackendInternal::kLocalSlotDriverName );
        if ( found.has_value() == false )
            return unexpected( found.error() );
        if ( databasePath != kMemoryDatabasePath )
            (void)FileUtil::ensureParentFolderExists( FileUtil::toDiskPath( databasePath ) ); // 못 만들면 ensure 가 알리고 연결 열기가 오류로 답한다
        expected<unique_ptr<ISQLConnection>> connection = SQLMigrationRunner::openAndApply( **found, kMigrationFolder, databasePath, "", WallClock::nowUnixMilliseconds() );
        if ( connection.has_value() == false )
            return unexpected( connection.error() );
        _connection = std::move( *connection );
        return {};
    }

    LocalStoreResult SQLLocalStoreBackend::readSlot( const string& slot, vector<uint8>& outEnvelopeBytes )
    {
        return readEnvelopeColumn( "SELECT bytes IS NULL, CASE WHEN length( bytes ) <= ? THEN bytes END FROM sw_local_slot WHERE slot = ?", slot, outEnvelopeBytes );
    }

    LocalStoreResult SQLLocalStoreBackend::readPreviousSlot( const string& slot, vector<uint8>& outEnvelopeBytes )
    {
        return readEnvelopeColumn( "SELECT previous_bytes IS NULL, CASE WHEN length( previous_bytes ) <= ? THEN previous_bytes END FROM sw_local_slot WHERE slot = ?", slot,
                                   outEnvelopeBytes );
    }

    LocalStoreResult SQLLocalStoreBackend::readEnvelopeColumn( string_view query, const string& slot, vector<uint8>& outEnvelopeBytes )
    {
        // 어떤 봉투보다 큰 값은 DB 에서 꺼내지 않는다(파일 바닥과 같은 상한 — 밖에서 고친 DB 파일 하나가 크기만큼 메모리를 잡지 않게). 큰 값은 NULL 로 온다.
        const SQLValue arrParam[2] = { SQLValue::makeInt64( static_cast<int64>( LocalSealContext::kMaxEnvelopeSize ) ), SQLValue::makeText( slot ) };
        SQLRowSet      rowSet;
        if ( _connection->execute( query, arrParam, 2, &rowSet ) != SQLResult::Ok )
            return LocalStoreResult::IOError;
        if ( rowSet._listRow.empty() || rowSet._listRow[0][0]._integer != 0 )
            return LocalStoreResult::NotFound;
        if ( rowSet._listRow[0][1]._type == SQLValueType::Null )
            return LocalStoreResult::Corrupt;
        outEnvelopeBytes = rowSet._listRow[0][1]._bytes.release(); // 봉투는 이미 봉인된 바이트라 사본 없이 블록째 넘긴다
        return LocalStoreResult::Ok;
    }

    LocalStoreResult SQLLocalStoreBackend::writeSlot( const string& slot, const vector<uint8>& envelopeBytes )
    {
        const SQLValue  arrParam[3] = { SQLValue::makeText( slot ), SQLValue::makeBlob( envelopeBytes.data(), envelopeBytes.size() ),
                                        SQLValue::makeInt64( SQLLocalStoreBackendInternal::makeNow().count() ) };
        const SQLResult result      = _connection->execute( "INSERT INTO sw_local_slot ( slot, bytes, written_at_ms ) VALUES ( ?, ?, ? ) "
                                                            "ON CONFLICT ( slot ) DO UPDATE SET previous_bytes = sw_local_slot.bytes, bytes = excluded.bytes, written_at_ms = excluded.written_at_ms",
                                                            arrParam, 3, nullptr );
        return result == SQLResult::Ok ? LocalStoreResult::Ok : LocalStoreResult::IOError;
    }

    LocalStoreResult SQLLocalStoreBackend::eraseSlot( const string& slot )
    {
        const SQLValue arrParam[1] = { SQLValue::makeText( slot ) };
        SQLRowSet      rowSet;
        if ( _connection->execute( "DELETE FROM sw_local_slot WHERE slot = ?", arrParam, 1, &rowSet ) != SQLResult::Ok )
            return LocalStoreResult::IOError;
        return rowSet._affectedRowCount > 0 ? LocalStoreResult::Ok : LocalStoreResult::NotFound;
    }

    LocalStoreResult SQLLocalStoreBackend::listSlots( const string& groupPrefix, vector<LocalSlotEntry>& outListSlotInfo )
    {
        // 접두어는 슬롯 규칙에 맞는 ASCII 글자뿐이므로 LIKE 의 와일드카드(% _)를 피해 범위 [접두어, 범위 끝)로 조회한다.
        const string   upperBound  = ServiceKeyUtil::makePrefixUpperBound( groupPrefix );
        const SQLValue arrParam[2] = { SQLValue::makeText( groupPrefix ), SQLValue::makeText( upperBound ) };
        SQLRowSet      rowSet;
        if ( _connection->execute( "SELECT slot, length( bytes ), written_at_ms FROM sw_local_slot WHERE slot >= ? AND slot < ? ORDER BY slot", arrParam, 2, &rowSet ) !=
             SQLResult::Ok )
            return LocalStoreResult::IOError;
        for ( const vector<SQLValue>& listRow : rowSet._listRow )
        {
            LocalSlotEntry& slotInfo = outListSlotInfo.emplace_back();
            slotInfo._slot           = string( listRow[0].getText() );
            slotInfo._byteCount      = listRow[1]._integer;
            slotInfo._writtenAt      = FileTimeMilliseconds{ listRow[2]._integer }; // 열 `written_at_ms` 는 파일 시계 밀리초다
        }
        return LocalStoreResult::Ok;
    }

    // 모듈이 로드되면 "sqlite" 바닥을 기반 공장에 올리고, 언로드되면 내린다.
    const LocalStoreFactoryRegistration s_sqliteLocalStoreFactoryRegistration{ SQLLocalStoreBackend::kBackendName, SQLLocalStoreBackendInternal::createForLocation };
} // namespace sw
