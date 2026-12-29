#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Game/Framework/Kits/Feature/Storage/SQLStore/Runtime/SQLLocalStoreBackend.h"
#include "Game/Framework/Runtime/Base/Save/Local/ILocalStoreBackend.h"
#include "Game/Framework/Runtime/Base/Save/Local/LocalSealContext.h"
#include "Game/Framework/Runtime/Base/Save/Local/ThreadedLocalStore.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Base/Save/Local/LocalStoreContract.h"

SW_TEST_FILE_BEGIN( TestSQLLocalStoreBackend )

// LocalStoreSQLiteTest · SQLLocalStoreBackendTest — SQLite 바닥이 메모리 · 파일 바닥과 같은 계약 아홉을 지키고(`LocalStoreContract.h` 머리말의 약속), 바닥 자체의 슬롯 왕복 · 묶음 나열 · 주입 없음을 지킨다(nogpu).

using namespace sw;

namespace
{
    /**
     * @brief 전용 스레드 앞 + SQLite 파일 바닥입니다. 바닥을 직접 보는 둘째 연결을 함께 듭니다(SQLite 는 연결마다 한 스레드라 저장소가 쉬는 동안만 쓴다).
     * @details 암호 제공자는 키트 밖에 내보내지 않으므로(`OpenSSLNetSecurityProvider` 는 export 없음) 기반이 공개한 서비스를 쓴다.
     */
    struct SQLiteLocalFixture
    {
        test::LocalStoreTestKey          _key{};
        string                           _path{ test::TestRunner::makeScratchPath( SQLLocalStoreBackend::kDatabaseFileName ).str() };
        unique_ptr<SQLLocalStoreBackend> _directStorage{};
        unique_ptr<ThreadedLocalStore>   _store{};

        SQLiteLocalFixture()
        {
            _directStorage = open( _path );
            restart();
        }

        ILocalStore&             getStore() const { return *_store; }
        ILocalStoreBackend&      getStorage() const { return *_directStorage; }
        test::LocalStoreTestKey& getKey() { return _key; }

        void restart()
        {
            _store.reset();
            LocalSealContext context;
            context._pSecurityProvider = &GameInstanceSubsystem::getSubsystem<INetSecurityProvider>();
            context._pKeyProvider      = &_key;
            _store                     = sw::make_unique<ThreadedLocalStore>( open( _path ), context );
        }

        static unique_ptr<SQLLocalStoreBackend> open( string_view path )
        {
            unique_ptr<SQLLocalStoreBackend> storage = sw::make_unique<SQLLocalStoreBackend>();
            const expected<void>             opened  = storage->initialize( path );
            SW_EXPECT_TRUE_MSG( opened.has_value(), opened.has_value() ? string_view{} : opened.error().message() );
            return storage;
        }
    };

    struct SQLLocalStoreBackendTestUtil
    {
        static vector<uint8> makeBytes( string_view text ) { return vector<uint8>( text.begin(), text.end() ); }
    };
} // namespace

SW_LOCAL_STORE_CONTRACT_SUITE( LocalStoreSQLiteTest, SQLiteLocalFixture )

SW_TEST_CASE( SQLLocalStoreBackendTest, SlotRoundTripAndMissingSlots )
{
    unique_ptr<SQLLocalStoreBackend> storage = SQLiteLocalFixture::open( SQLLocalStoreBackend::kMemoryDatabasePath );
    vector<uint8>                    bytes;
    SW_EXPECT_TRUE( storage->readSlot( "a", bytes ) == LocalStoreResult::NotFound );
    SW_EXPECT_TRUE( storage->eraseSlot( "a" ) == LocalStoreResult::NotFound );

    const vector<uint8> binary{ 0x00, 0xFF, 0x00, 0x10 };
    SW_EXPECT_TRUE( storage->writeSlot( "a", binary ) == LocalStoreResult::Ok );
    SW_REQUIRE_TRUE( storage->readSlot( "a", bytes ) == LocalStoreResult::Ok );
    SW_EXPECT_TRUE( bytes == binary );

    SW_EXPECT_TRUE( storage->writeSlot( "a", SQLLocalStoreBackendTestUtil::makeBytes( "second" ) ) == LocalStoreResult::Ok ); // upsert
    SW_REQUIRE_TRUE( storage->readSlot( "a", bytes ) == LocalStoreResult::Ok );
    SW_EXPECT_TRUE( bytes == SQLLocalStoreBackendTestUtil::makeBytes( "second" ) );

    SW_EXPECT_TRUE( storage->writeSlot( "empty", vector<uint8>{} ) == LocalStoreResult::Ok ); // 빈 몸도 슬롯이다(NOT NULL 표에 들어간다)
    SW_REQUIRE_TRUE( storage->readSlot( "empty", bytes ) == LocalStoreResult::Ok );
    SW_EXPECT_TRUE( bytes.empty() );

    SW_EXPECT_TRUE( storage->eraseSlot( "a" ) == LocalStoreResult::Ok );
    SW_EXPECT_TRUE( storage->readSlot( "a", bytes ) == LocalStoreResult::NotFound );
}

/** @brief 쓸 때 덮인 봉투를 직전 세대로 남기고, 지금 봉투의 검사가 지면 그것으로 돌아가 읽고 경고한다. 둘 다 지면 Corrupt 이고, 지우면 직전 세대도 없다. */
SW_TEST_CASE( SQLLocalStoreBackendTest, CorruptSlotFallsBackToThePreviousGeneration )
{
    SQLiteLocalFixture fixture;
    vector<uint8>      bytes;
    SW_REQUIRE_TRUE( test::LocalStoreContract::write( fixture.getStore(), "save/a", SQLLocalStoreBackendTestUtil::makeBytes( "first" ) ) == LocalStoreResult::Ok );
    SW_EXPECT_TRUE( fixture.getStorage().readPreviousSlot( "save/a", bytes ) == LocalStoreResult::NotFound ); // 한 번만 썼다
    vector<uint8> damagedBytes;
    SW_REQUIRE_TRUE( fixture.getStorage().readSlot( "save/a", damagedBytes ) == LocalStoreResult::Ok );
    damagedBytes[LocalSealContext::kHeaderSize] ^= 0x20;
    SW_REQUIRE_TRUE( fixture.getStorage().writeSlot( "save/a", damagedBytes ) == LocalStoreResult::Ok ); // 직전 세대는 온전한 "first" 다
    {
        SW_EXPECT_LOG( "LocalStore.ReadPreviousGeneration" );
        const LocalStoreCompletion recovered = test::LocalStoreContract::read( fixture.getStore(), "save/a" );
        SW_EXPECT_TRUE( recovered._result == LocalStoreResult::Ok );
        SW_EXPECT_TRUE( recovered._bytes == SQLLocalStoreBackendTestUtil::makeBytes( "first" ) );
    }
    SW_REQUIRE_TRUE( fixture.getStorage().writeSlot( "save/a", damagedBytes ) == LocalStoreResult::Ok ); // 두 세대가 모두 깨졌다
    SW_EXPECT_TRUE( test::LocalStoreContract::read( fixture.getStore(), "save/a" )._result == LocalStoreResult::Corrupt );

    SW_REQUIRE_TRUE( fixture.getStorage().eraseSlot( "save/a" ) == LocalStoreResult::Ok );
    SW_EXPECT_TRUE( fixture.getStorage().readPreviousSlot( "save/a", bytes ) == LocalStoreResult::NotFound );
}

/** @brief 나열은 묶음 접두어의 범위다 — 접두어가 같은 다른 묶음(`save2/`)이나 LIKE 와일드카드 글자가 끼지 않고, 크기와 쓴 시각을 채운다. */
SW_TEST_CASE( SQLLocalStoreBackendTest, ListIsARangeInNameOrder )
{
    unique_ptr<SQLLocalStoreBackend> storage = SQLiteLocalFixture::open( SQLLocalStoreBackend::kMemoryDatabasePath );
    SW_REQUIRE_TRUE( storage->writeSlot( "save/b", SQLLocalStoreBackendTestUtil::makeBytes( "bbb" ) ) == LocalStoreResult::Ok );
    SW_REQUIRE_TRUE( storage->writeSlot( "save/a", SQLLocalStoreBackendTestUtil::makeBytes( "a" ) ) == LocalStoreResult::Ok );
    SW_REQUIRE_TRUE( storage->writeSlot( "save2/x", SQLLocalStoreBackendTestUtil::makeBytes( "x" ) ) == LocalStoreResult::Ok );
    SW_REQUIRE_TRUE( storage->writeSlot( "cfg", SQLLocalStoreBackendTestUtil::makeBytes( "c" ) ) == LocalStoreResult::Ok );

    vector<LocalSlotEntry> listInfo;
    SW_REQUIRE_TRUE( storage->listSlots( "save/", listInfo ) == LocalStoreResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 2 ), listInfo.size() );
    SW_EXPECT_EQUAL( string( "save/a" ), listInfo[0]._slot );
    SW_EXPECT_EQUAL( string( "save/b" ), listInfo[1]._slot );
    SW_EXPECT_EQUAL( int64( 3 ), listInfo[1]._byteCount );
    SW_EXPECT_TRUE( listInfo[1]._writtenAt > FileTimeMilliseconds{} );

    listInfo.clear();
    SW_REQUIRE_TRUE( storage->listSlots( "", listInfo ) == LocalStoreResult::Ok );
    SW_EXPECT_EQUAL( size_t( 4 ), listInfo.size() );

    listInfo.clear();
    SW_REQUIRE_TRUE( storage->listSlots( "%", listInfo ) == LocalStoreResult::Ok );
    SW_EXPECT_TRUE( listInfo.empty() );
}

/** @brief 슬롯 이름은 바닥까지 값으로 간다 — 앞의 이름 규칙을 지나지 않고 바닥을 직접 불러도 표가 그대로다. */
SW_TEST_CASE( SQLLocalStoreBackendTest, HostileSlotNameStaysData )
{
    unique_ptr<SQLLocalStoreBackend> storage = SQLiteLocalFixture::open( SQLLocalStoreBackend::kMemoryDatabasePath );
    const string                     hostile = "x'; DROP TABLE sw_local_slot; --";
    SW_EXPECT_TRUE( storage->writeSlot( hostile, SQLLocalStoreBackendTestUtil::makeBytes( "v" ) ) == LocalStoreResult::Ok );
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( storage->readSlot( hostile, bytes ) == LocalStoreResult::Ok );
    SW_EXPECT_TRUE( bytes == SQLLocalStoreBackendTestUtil::makeBytes( "v" ) );
    SW_EXPECT_TRUE( storage->eraseSlot( hostile ) == LocalStoreResult::Ok );
}

/**
 * @brief 어떤 봉투보다 큰 값은 꺼내지 않고 Corrupt 다(파일 바닥과 같은 상한). 상한 안의 값은 그대로 읽힌다.
 * @details 변이: 쿼리의 길이 조건을 지우면 큰 값이 Ok 로 꺼내진다.
 */
SW_TEST_CASE( SQLLocalStoreBackendTest, OversizedValueIsCorruptWithoutFetchingIt )
{
    unique_ptr<SQLLocalStoreBackend> storage = SQLiteLocalFixture::open( SQLLocalStoreBackend::kMemoryDatabasePath );
    const vector<uint8>              oversized( LocalSealContext::kMaxEnvelopeSize + 1, uint8{ 0 } );
    SW_REQUIRE_TRUE( storage->writeSlot( "huge", oversized ) == LocalStoreResult::Ok );
    vector<uint8> bytes;
    SW_EXPECT_TRUE( storage->readSlot( "huge", bytes ) == LocalStoreResult::Corrupt );
    SW_EXPECT_TRUE( bytes.empty() );

    const vector<uint8> largest( LocalSealContext::kMaxEnvelopeSize, uint8{ 7 } );
    SW_REQUIRE_TRUE( storage->writeSlot( "huge", largest ) == LocalStoreResult::Ok );
    SW_REQUIRE_TRUE( storage->readSlot( "huge", bytes ) == LocalStoreResult::Ok );
    SW_EXPECT_EQUAL( largest.size(), bytes.size() );
}

/** @brief 없는 폴더는 바닥이 만들고, 다시 열면 데이터가 남고 마이그레이션은 다시 돌지 않는다. */
SW_TEST_CASE( SQLLocalStoreBackendTest, FileDatabaseSurvivesReopening )
{
    const AbsolutePath path = test::TestRunner::makeScratchPath( "nested" ).join( SQLLocalStoreBackend::kDatabaseFileName );
    {
        unique_ptr<SQLLocalStoreBackend> storage = SQLiteLocalFixture::open( path.str() );
        SW_REQUIRE_TRUE( storage->writeSlot( "kept", SQLLocalStoreBackendTestUtil::makeBytes( "v" ) ) == LocalStoreResult::Ok );
    }
    unique_ptr<SQLLocalStoreBackend> storage = SQLiteLocalFixture::open( path.str() );
    vector<uint8>                    bytes;
    SW_REQUIRE_TRUE( storage->readSlot( "kept", bytes ) == LocalStoreResult::Ok );
    SW_EXPECT_TRUE( bytes == SQLLocalStoreBackendTestUtil::makeBytes( "v" ) );
}

SW_TEST_FILE_END()
