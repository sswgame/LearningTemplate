#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/UserDataPath.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"

#include "Game/Framework/Runtime/Base/Save/Local/FileLocalStoreBackend.h"
#include "Game/Framework/Runtime/Base/Save/Local/LocalDeviceKeyProvider.h"
#include "Game/Framework/Runtime/Base/Save/Local/LocalStoreBackendDesc.h"
#include "Game/Framework/Runtime/Base/Save/Local/MemoryLocalStoreBackend.h"
#include "Game/Framework/Runtime/Base/Save/Local/ThreadedLocalStore.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/File/LocalStoreLocationTestAccess.h"
#include "Unit/Game/Framework/Runtime/Base/Save/Local/FileLocalStoreBackendTestAccess.h"
#include "Unit/Game/Framework/Runtime/Base/Save/Local/ImmediateLocalStore.h"
#include "Unit/Game/Framework/Runtime/Base/Save/Local/LocalStoreContract.h"
#include "Unit/Game/Framework/Runtime/Base/Save/Local/MemoryLocalStoreBackendTestAccess.h"

SW_TEST_FILE_BEGIN( TestLocalStore )

// LocalStoreMemoryTest · LocalStoreFileTest — 로컬 저장: 메모리 저장소와 파일 저장소(전용 스레드 + 파일 바닥)가 같은 계약 열(왕복 · 나열 · 압축 · 봉인 넷 · 이름 ·
// 순서 · 내리기)을 지킨다. 메모리는 쓰기 도중 꺼짐 · 슬롯 이름 규칙, 파일은 슬롯 → 파일 경로, 공장(file · memory · 모르는 이름 · 기반 이름 덮기)(nogpu).
// LocalDeviceKeyTest — 장치 키: 0 바이트 · 쓰레기 키 파일은 옆에 남기고 새 키로 기동한다(nogpu).

using namespace sw;

namespace
{
    struct MemoryLocalFixture
    {
        test::LocalStoreSealParts             _seal{};
        MemoryLocalStoreBackend               _database{};
        unique_ptr<test::ImmediateLocalStore> _store{};

        MemoryLocalFixture() { restart(); }

        ILocalStore&             getStore() const { return *_store; }
        ILocalStoreBackend&      getStorage() { return _database; }
        test::LocalStoreTestKey& getKey() { return _seal._key; }
        void                     restart() { _store = make_unique<test::ImmediateLocalStore>( &_database, _seal.makeSealContext() ); }
    };

    struct FileLocalFixture
    {
        test::LocalStoreSealParts      _seal{};
        AbsolutePath                   _root{ test::TestRunner::makeScratchPath( "local_store_file" ) };
        FileLocalStoreBackend          _directStorage{ _root }; ///< 같은 폴더의 두 번째 바닥 — 저장소가 쉬는 동안 봉투를 직접 본다
        unique_ptr<ThreadedLocalStore> _store{};

        FileLocalFixture() { restart(); }

        ILocalStore&             getStore() const { return *_store; }
        ILocalStoreBackend&      getStorage() { return _directStorage; }
        test::LocalStoreTestKey& getKey() { return _seal._key; }

        void restart()
        {
            _store.reset();
            _store = make_unique<ThreadedLocalStore>( make_unique<FileLocalStoreBackend>( _root ), _seal.makeSealContext() );
        }
    };

    /** @brief 기반 이름을 덮으려는 등록에 쓰는 만들기 함수입니다. 등록이 거절되므로 불리지 않습니다. */
    expected<unique_ptr<ILocalStoreBackend>> createNeverUsedLocalStorage( const LocalStoreLocation& /*location*/, string_view /*gameName*/ )
    {
        return sw::unexpected( Error{ ErrorType::Unsupported, "never used" } );
    }

    /** @brief 키 파일 @p keyBytes 를 두고 장치 키를 얻은 뒤, 풀리지 않던 파일이 옆에 남고 새 키가 다음 기동에도 같은지 봅니다. */
    void expectUnreadableKeyFileIsReplaced( string_view caseName, const string& keyBytes )
    {
        OpenSSLNetSecurityProvider provider;
        const AbsolutePath         keyPath = test::TestRunner::makeScratchPath( caseName ).join( LocalDeviceKeyProvider::kKeyFileName );
        SW_REQUIRE_TRUE( FileUtil::writeFile( keyPath, keyBytes ).has_value() );

        uint8 arrKey[ILocalStoreKeyProvider::kKeySize]{};
        {
            LocalDeviceKeyProvider keyProvider{ keyPath, &provider };
            SW_EXPECT_LOG( "LocalDeviceKeyProvider.UnreadableKeyReplaced" );
            SW_REQUIRE_TRUE( keyProvider.tryGetSealKey( arrKey ) ); // 예전에는 IOError 로 멈춰 사용자가 파일을 지울 때까지 저장 · 읽기가 막혔다
        }
        StringBuilder<constant::buffer::kMax512> setAsidePath;
        setAsidePath.appendFormat( "%#%#", keyPath.str(), LocalDeviceKeyProvider::kUnreadableKeySuffix );
        string keptBytes;
        SW_REQUIRE_TRUE( FileUtil::readTextFile( FileUtil::toDiskPath( setAsidePath.view() ), keptBytes ).has_value() );
        SW_EXPECT_TRUE( keptBytes == keyBytes ); // 지우지 않는다 — 다른 사용자의 파일이었으면 되돌려 놓을 수 있다

        uint8                  arrReloadedKey[ILocalStoreKeyProvider::kKeySize]{};
        LocalDeviceKeyProvider restarted{ keyPath, &provider };
        SW_REQUIRE_TRUE( restarted.tryGetSealKey( arrReloadedKey ) );
        SW_EXPECT_TRUE( Memory::compare( arrKey, arrReloadedKey, sizeof( arrKey ) ) == 0 );
    }
} // namespace

SW_LOCAL_STORE_CONTRACT_SUITE( LocalStoreMemoryTest, MemoryLocalFixture )
SW_LOCAL_STORE_CONTRACT_SUITE( LocalStoreFileTest, FileLocalFixture )

/** @brief [LocalStoreMemoryTest] 쓰기 도중 꺼지면 앞 내용이 그대로 남는다(원자적 바꿔치기) */
SW_TEST_CASE( LocalStoreMemoryTest, WriteInterruptedMidwayLeavesTheOldContent )
{
    MemoryLocalFixture fixture;
    SW_EXPECT_TRUE( test::LocalStoreContract::write( fixture.getStore(), "save/slot0", test::LocalStoreContract::makeText( "old" ) ) == LocalStoreResult::Ok );
    MemoryLocalStoreBackendTestAccess::failNextWrite( fixture._database ); // 다음 쓰기 도중 꺼짐
    SW_EXPECT_TRUE( test::LocalStoreContract::write( fixture.getStore(), "save/slot0", test::LocalStoreContract::makeText( "new" ) ) == LocalStoreResult::IOError );
    fixture.restart();
    SW_EXPECT_TRUE( test::LocalStoreContract::read( fixture.getStore(), "save/slot0" )._bytes == test::LocalStoreContract::makeText( "old" ) );
}

/** @brief [LocalStoreMemoryTest] 슬롯은 `[0-9a-z._-]` 마디 하나나 둘(`묶음/이름`), 64 B 이하이고, 그룹 접두는 빈 글이나 `묶음/` 이다 */
SW_TEST_CASE( LocalStoreMemoryTest, SlotNameRules )
{
    SW_EXPECT_TRUE( ILocalStore::isValidSlotName( "save/slot0" ) );
    SW_EXPECT_TRUE( ILocalStore::isValidSlotName( "profile.v2-a_b" ) );
    SW_EXPECT_TRUE( ILocalStore::isValidSlotName( string( ILocalStore::kMaxSlotNameSize, 'a' ) ) );
    SW_EXPECT_FALSE( ILocalStore::isValidSlotName( string( ILocalStore::kMaxSlotNameSize + 1, 'a' ) ) );
    SW_EXPECT_FALSE( ILocalStore::isValidSlotName( "save/Slot0" ) );
    SW_EXPECT_FALSE( ILocalStore::isValidSlotName( "save\\slot0" ) );
    SW_EXPECT_FALSE( ILocalStore::isValidSlotName( "/slot" ) );
    SW_EXPECT_FALSE( ILocalStore::isValidSlotName( "save/.." ) );
    SW_EXPECT_TRUE( ILocalStore::isValidGroupPrefix( "" ) );
    SW_EXPECT_TRUE( ILocalStore::isValidGroupPrefix( "save/" ) );
    SW_EXPECT_FALSE( ILocalStore::isValidGroupPrefix( "save" ) );
    SW_EXPECT_FALSE( ILocalStore::isValidGroupPrefix( "a/b/" ) );
}

/** @brief [LocalStoreFileTest] 슬롯은 뿌리 아래 `<슬롯>.swls` 파일이고, 나열은 슬롯 파일만 본다(옆의 임시 꼴 사용자 파일은 슬롯이 아니고 지우지도 않는다) */
SW_TEST_CASE( LocalStoreFileTest, SlotIsAFileUnderTheRoot )
{
    const AbsolutePath root = test::TestRunner::makeScratchPath( "local_store_layout" );
    {
        FileLocalStoreBackend storage{ root };
        const vector<uint8>   envelopeBytes{ 1, 2, 3 };
        SW_REQUIRE_TRUE( storage.writeSlot( "save/slot0", envelopeBytes ) == LocalStoreResult::Ok );
        SW_EXPECT_TRUE( FileUtil::isRegularFile( root.join( "save/slot0.swls" ) ) );
    }
    const AbsolutePath userFile = root.join( "save/notes.tmp12_3" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( userFile, reinterpret_cast<const uint8*>( "z" ), 1 ).has_value() );
    FileLocalStoreBackend restarted{ root };
    SW_EXPECT_TRUE( FileUtil::exists( userFile ) );
    vector<LocalSlotEntry> listSlotInfo;
    SW_EXPECT_TRUE( restarted.listSlots( "", listSlotInfo ) == LocalStoreResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), listSlotInfo.size() );
    SW_EXPECT_EQUAL( listSlotInfo[0]._slot, string( "save/slot0" ) );
    SW_EXPECT_EQUAL( int64( 3 ), listSlotInfo[0]._byteCount );
}

/**
 * @brief [LocalStoreFileTest] 어떤 봉투보다 큰 슬롯 파일은 읽지 않고 Corrupt 다(밖에서 바꾼 파일 하나가 크기만큼 메모리를 잡지 않는다)
 * @details 변이: 크기 검사를 지우면 바닥이 파일을 통째로 읽어 Ok 를 낸다.
 */
SW_TEST_CASE( LocalStoreFileTest, OversizedSlotFileIsCorruptWithoutReadingIt )
{
    const AbsolutePath    root = test::TestRunner::makeScratchPath( "local_store_oversized" );
    FileLocalStoreBackend storage{ root };
    const vector<uint8>   oversized( LocalSealContext::kMaxEnvelopeSize + 1, uint8{ 0 } );
    SW_REQUIRE_TRUE( storage.writeSlot( "save/huge", oversized ) == LocalStoreResult::Ok );
    vector<uint8> envelopeBytes;
    SW_EXPECT_TRUE( storage.readSlot( "save/huge", envelopeBytes ) == LocalStoreResult::Corrupt );
    SW_EXPECT_TRUE( envelopeBytes.empty() );
    SW_EXPECT_TRUE( storage.eraseSlot( "save/huge" ) == LocalStoreResult::Ok );
}

/** @brief [LocalStoreFileTest] 공장은 file · memory 를 만들고 모르는 백엔드는 이름을 담은 오류로 거절한다. 기반 이름은 키트가 덮지 못한다 */
SW_TEST_CASE( LocalStoreFileTest, FactoryBuildsFileAndMemoryAndRefusesUnknownBackends )
{
    test::LocalStoreSealParts    seal;
    const LocalSealContext       context  = seal.makeSealContext();
    const AbsolutePath           root     = test::TestRunner::makeScratchPath( "local_store_factory" );
    const optional<AbsolutePath> rootPath = AbsolutePath::tryMake( root.str() );
    SW_REQUIRE_TRUE( rootPath.has_value() );
    LocalStoreDesc                    settings{ LocalStoreBackendDesc::kFileBackendName, LocalStoreLocation::absolute( *rootPath ) };
    expected<unique_ptr<ILocalStore>> fileStore = LocalStoreBackendDesc::createLocalStore( "UnitGame", settings, context );
    SW_REQUIRE_TRUE_MSG( fileStore.has_value(), fileStore.has_value() ? string_view{} : fileStore.error().message() );
    SW_EXPECT_TRUE( test::LocalStoreContract::write( **fileStore, "cfg/a", test::LocalStoreContract::makeText( "1" ) ) == LocalStoreResult::Ok );
    SW_EXPECT_TRUE( FileUtil::isRegularFile( root.join( "cfg/a.swls" ) ) );

    LocalStoreDesc                    memorySettings{ LocalStoreBackendDesc::kMemoryBackendName, LocalStoreLocationTestAccess::memory() };
    expected<unique_ptr<ILocalStore>> memoryStore = LocalStoreBackendDesc::createLocalStore( "UnitGame", memorySettings, context );
    SW_REQUIRE_TRUE( memoryStore.has_value() );
    SW_EXPECT_TRUE( test::LocalStoreContract::read( **memoryStore, "cfg/a" )._result == LocalStoreResult::NotFound ); // 따로 사는 메모리

    LocalStoreDesc                          cloudSettings{ "cloud", LocalStoreLocationTestAccess::memory() };
    const expected<unique_ptr<ILocalStore>> cloudStore = LocalStoreBackendDesc::createLocalStore( "UnitGame", cloudSettings, context );
    SW_REQUIRE_FALSE( cloudStore.has_value() );
    SW_EXPECT_TRUE( cloudStore.error().detail() == "cloud" );
    {
        // 기반 이름은 키트가 덮지 못한다. 기반 백엔드도 같은 표에 있어 이름 중복으로 거절된다(정적 등록이면 시작 검사가 멈추고, 여기서는 손으로 올려 세지 않는다).
        SW_EXPECT_LOG( "Registration.DuplicateName" );
        const LocalStoreBackendDesc reserved{ LocalStoreBackendDesc::kFileBackendName, &createNeverUsedLocalStorage };
        const Subscription      rejected = NamedEntryRegistry<LocalStoreBackendDesc>::subscribeEntry( &reserved );
        SW_EXPECT_FALSE( rejected.isActive() );
        SW_EXPECT_TRUE( LocalStoreBackendDesc::createLocalStore( "UnitGame", settings, context ) ); // 기반 파일 백엔드가 그대로 만든다
    }
    SW_EXPECT_TRUE( LocalStoreBackendDesc::createLocalStore( "UnitGame", settings, context ) ); // 거절된 등록이 사라져도 기반 백엔드는 남는다
}

/** @brief [LocalDeviceKeyTest] 0 바이트 키 파일(전원이 나간 쓰기)로 기동해도 옆에 남기고 새 키를 만든다 */
SW_TEST_CASE( LocalDeviceKeyTest, ZeroByteKeyFileIsKeptAsideAndReplaced )
{
    expectUnreadableKeyFileIsReplaced( "device_key_empty", "" );
}

/** @brief [LocalDeviceKeyTest] 쓰레기 키 파일로 기동해도 옆에 남기고 새 키를 만든다 */
SW_TEST_CASE( LocalDeviceKeyTest, GarbageKeyFileIsKeptAsideAndReplaced )
{
    expectUnreadableKeyFileIsReplaced( "device_key_garbage", "not a key" );
}

/**
 * @brief [LocalStoreFileTest] 슬롯을 쓸 때 직전 세대(`.prev`)를 남기고, 지금 파일의 봉투 검사가 지면 그것으로 돌아가 읽고 경고한다. 둘 다 지면 Corrupt 다
 * @details 예전에는 한 세대만 있어 깨진 세이브(장치 결함 · 밖에서 고친 파일)는 그대로 잃었다.
 */
SW_TEST_CASE( LocalStoreFileTest, CorruptSlotFallsBackToThePreviousGeneration )
{
    FileLocalFixture fixture;
    using Contract = test::LocalStoreContract;
    SW_REQUIRE_TRUE( Contract::write( fixture.getStore(), "save/slot0", Contract::makeText( "first" ) ) == LocalStoreResult::Ok );
    SW_REQUIRE_TRUE( Contract::write( fixture.getStore(), "save/slot0", Contract::makeText( "second" ) ) == LocalStoreResult::Ok );
    fixture._store.reset(); // 쓰기를 마친 뒤 파일을 직접 고친다

    const AbsolutePath                       slotPath = FileLocalStoreBackendTestAccess::makeSlotPath( fixture._directStorage, "save/slot0" );
    StringBuilder<constant::buffer::kMax512> previousPath;
    previousPath.appendFormat( "%#%#", slotPath.str(), FileLocalStoreBackend::kPreviousGenerationSuffix );
    SW_REQUIRE_TRUE( FileUtil::isRegularFile( FileUtil::toDiskPath( previousPath.view() ) ) );
    const uint8 arrGarbage[4] = { 0xDE, 0xAD, 0xBE, 0xEF };
    SW_REQUIRE_TRUE( FileUtil::writeFile( slotPath, arrGarbage, sizeof( arrGarbage ) ).has_value() );

    fixture.restart();
    {
        SW_EXPECT_LOG( "LocalStore.ReadPreviousGeneration" );
        const LocalStoreCompletion recovered = Contract::read( fixture.getStore(), "save/slot0" );
        SW_EXPECT_TRUE( recovered._result == LocalStoreResult::Ok );
        SW_EXPECT_TRUE( recovered._bytes == Contract::makeText( "first" ) );
    }

    fixture._store.reset();
    SW_REQUIRE_TRUE( FileUtil::writeFile( FileUtil::toDiskPath( previousPath.view() ), arrGarbage, sizeof( arrGarbage ) ).has_value() );
    fixture.restart();
    SW_EXPECT_TRUE( Contract::read( fixture.getStore(), "save/slot0" )._result == LocalStoreResult::Corrupt );

    fixture._store.reset();
    SW_REQUIRE_TRUE( fixture._directStorage.eraseSlot( "save/slot0" ) == LocalStoreResult::Ok );
    SW_EXPECT_FALSE( FileUtil::exists( FileUtil::toDiskPath( previousPath.view() ) ) ); // 지우기는 직전 세대도 지운다
}

SW_TEST_FILE_END()
