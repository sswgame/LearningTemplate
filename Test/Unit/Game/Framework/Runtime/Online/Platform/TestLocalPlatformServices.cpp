// LocalPlatformServicesTest — SDK 없는 플랫폼: 업적 · 통계가 다음 실행에 이어지고(깨진 슬롯은 직전 세대로), 빈 이름 · 규칙 밖 슬롯 이름을 거절하며, 읽지 못한 기록을 덮어쓰지 않는다(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Path/AbsolutePath.h"

#include "Game/Framework/Runtime/Base/Save/Local/FileLocalStoreBackend.h"
#include "Game/Framework/Runtime/Base/Save/Local/ILocalStoreBackend.h"
#include "Game/Framework/Runtime/Base/Save/Local/ThreadedLocalStore.h"
#include "Game/Framework/Runtime/Online/Platform/LocalPlatformServices.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Base/Save/Local/FileLocalStoreBackendTestAccess.h"
#include "Unit/Game/Framework/Runtime/Base/Save/Local/LocalStoreContract.h"

SW_TEST_FILE_BEGIN( TestLocalPlatformServices )

using namespace sw;

namespace
{
    /** @brief 플랫폼이 가진 통계 값을 반사 개발 칸 `_mapStat` 으로 읽습니다. */
    struct LocalPlatformServicesTestAccess
    {
        static constexpr const utf8* kStatMapField = "_mapStat";

        /** @brief @p statID 의 값입니다. 없으면 0 입니다. */
        static int64 getStat( const LocalPlatformServices& platform, string_view statID )
        {
            const map<string, int64>& mapStat = test::ReflectedFieldRead::readReference<map<string, int64>>( platform, kStatMapField );
            const auto                statIt  = mapStat.find( string( statID ) );
            return statIt == mapStat.end() ? 0 : statIt->second;
        }
    };

    /** @brief 폴더 @p root 의 파일 저장소를 연 플랫폼입니다(게임이 여는 것과 같은 바닥). */
    struct LocalPlatformFixture
    {
        test::LocalStoreSealParts _seal;
        AbsolutePath              _root{ test::TestRunner::makeScratchPath( "local_platform" ) };

        unique_ptr<ILocalStore>           makeStore() { return make_unique<ThreadedLocalStore>( make_unique<FileLocalStoreBackend>( _root ), _seal.makeSealContext() ); }
        unique_ptr<LocalPlatformServices> makePlatform() { return make_unique<LocalPlatformServices>( makeStore() ); }
    };

    /**
     * @brief 쓰기는 모두 IOError 로 끝내는 저장소입니다(읽기 전용 · 가득 찬 디스크). 읽기는 없음으로 답하거나, @p bDropReads 면 답하지 않고 잃는다(계약 위반).
     * @details 맡긴 쓰기 수를 바깥 칸 @p outWriteCount 에 센다 — 플랫폼이 저장소를 가지므로 테스트는 저장소를 들 수 없다.
     */
    class FailingWriteStore final : public ILocalStore
    {
    public:
        FailingWriteStore( int32& outWriteCount, bool bDropReads )
            : _rWriteCount{ outWriteCount }
            , _bDropReads{ bDropReads ? SW_TRUE : SW_FALSE }
        {
        }

        int32 pollCompletions( vector<LocalStoreCompletion>& outListCompletion ) override
        {
            const int32 count = static_cast<int32>( _listCompletion.size() );
            for ( LocalStoreCompletion& completion : _listCompletion )
            {
                outListCompletion.push_back( std::move( completion ) );
            }
            _listCompletion.clear();
            return count;
        }
        int32 getPendingCount() const override { return static_cast<int32>( _listCompletion.size() ); }
        void  waitForCompletion( Duration /*timeout*/ ) override {} // 맡는 자리에서 답을 쌓는다 — 기다릴 것이 없다
        void  shutdown() override {}

    protected:
        /** @brief 읽기는 없음(또는 답 없음), 쓰기는 IOError 로 답하고, 지우기 · 나열은 답하지 않는다. */
        uint64 submit( LocalStoreRequest&& request ) override
        {
            const uint64 requestID = ++_lastRequestID;
            if ( request._operation == LocalStoreOperation::Write )
            {
                ++_rWriteCount;
                push( request._slot, requestID, LocalStoreOperation::Write, LocalStoreResult::IOError );
            }
            else if ( request._operation == LocalStoreOperation::Read && _bDropReads == SW_FALSE )
            {
                push( request._slot, requestID, LocalStoreOperation::Read, LocalStoreResult::NotFound );
            }
            return requestID;
        }

    private:

        void push( string_view slot, uint64 requestID, LocalStoreOperation operation, LocalStoreResult result )
        {
            LocalStoreCompletion& completion = _listCompletion.emplace_back();
            completion._slot                 = string( slot );
            completion._requestID            = requestID;
            completion._operation            = operation;
            completion._result               = result;
        }

    private:
        vector<LocalStoreCompletion> _listCompletion;
        int32&                       _rWriteCount;
        uint64                       _lastRequestID{ 0 };
        uint8                        _bDropReads : 1;
    };
} // namespace

/** @brief [LocalPlatformServicesTest] 쓰기가 잇달아 지면 `kMaxWriteRetries` 번까지만 다시 쓰고 멈춘다. 다음 바뀜은 다시 쓴다(예전에는 완료마다 다시 쓰고 경고를 쌓았다) */
SW_TEST_CASE( LocalPlatformServicesTest, PersistentWriteFailureStopsRetrying )
{
    SW_EXPECT_LOG( "LocalPlatformServices.SlotNotSaved" );
    SW_EXPECT_LOG( "LocalPlatformServices.SlotWritesGaveUp" );
    int32                 writeCount = 0;
    LocalPlatformServices platform{ make_unique<FailingWriteStore>( writeCount, false ) };
    SW_REQUIRE_TRUE( platform.setStat( "kills", 1 ) );
    for ( int32 frame = 0; frame < 10; ++frame )
    {
        platform.update();
    }
    SW_EXPECT_EQUAL( static_cast<int32>( LocalPlatformServices::kMaxWriteRetries ), writeCount ); // 첫 쓰기 + 다시 쓰기 둘
    SW_REQUIRE_TRUE( platform.setStat( "kills", 2 ) );
    platform.update();
    platform.update();
    SW_EXPECT_EQUAL( static_cast<int32>( LocalPlatformServices::kMaxWriteRetries ) + 1, writeCount );
}

/** @brief [LocalPlatformServicesTest] 저장소가 읽기 답을 잃으면(남은 일 0) 기다리지 않고 읽지 못한 슬롯으로 본다 — 그 실행은 그 슬롯을 쓰지 않는다 */
SW_TEST_CASE( LocalPlatformServicesTest, DroppedReadIsAnIOError )
{
    SW_EXPECT_LOG( "LocalPlatformServices.SlotReadLost" );
    SW_EXPECT_LOG( "LocalPlatformServices.SlotUnreadable" );
    int32                 writeCount = 0;
    LocalPlatformServices platform{ make_unique<FailingWriteStore>( writeCount, true ) };
    SW_REQUIRE_TRUE( platform.unlockAchievement( "first_blood" ) );
    SW_REQUIRE_TRUE( platform.setStat( "kills", 1 ) );
    platform.update();
    SW_EXPECT_EQUAL( 0, writeCount );
}

/** @brief [LocalPlatformServicesTest] 푼 업적과 통계는 `update` 뒤 다음 실행이 이어 읽는다. 이미 푼 업적을 다시 풀어도 하나다 */
SW_TEST_CASE( LocalPlatformServicesTest, ProgressSurvivesARestart )
{
    LocalPlatformFixture fixture;
    {
        const unique_ptr<LocalPlatformServices> platform = fixture.makePlatform();
        SW_EXPECT_TRUE( platform->unlockAchievement( "first_blood" ) );
        SW_EXPECT_TRUE( platform->unlockAchievement( "first_blood" ) );
        SW_EXPECT_TRUE( platform->unlockAchievement( "long run" ) );
        SW_EXPECT_TRUE( platform->setStat( "kills", 12 ) );
        SW_EXPECT_TRUE( platform->setStat( "kills", -3 ) );
        platform->update();
    }
    const unique_ptr<LocalPlatformServices> restarted = fixture.makePlatform();
    SW_REQUIRE_EQUAL( size_t{ 2 }, restarted->getUnlockedAchievements().size() );
    SW_EXPECT_EQUAL( string( "first_blood" ), restarted->getUnlockedAchievements()[0] );
    SW_EXPECT_EQUAL( string( "long run" ), restarted->getUnlockedAchievements()[1] );
    SW_EXPECT_EQUAL( int64{ -3 }, LocalPlatformServicesTestAccess::getStat( *restarted, "kills" ) );
    SW_EXPECT_EQUAL( int64{ 0 }, LocalPlatformServicesTestAccess::getStat( *restarted, "deaths" ) );
}

/** @brief [LocalPlatformServicesTest] 통계 슬롯을 두 번 쓰고 지금 파일을 깨뜨리면 다음 실행은 첫 세대 값으로 잇는다(예전 글 파일 쓰기는 봉투가 없어 깨진 파일을 잡지 못했다) */
SW_TEST_CASE( LocalPlatformServicesTest, CorruptSlotLoadsThePreviousGeneration )
{
    LocalPlatformFixture fixture;
    {
        const unique_ptr<LocalPlatformServices> platform = fixture.makePlatform();
        SW_REQUIRE_TRUE( platform->setStat( "kills", 3 ) );
        platform->update();
        SW_REQUIRE_TRUE( platform->setStat( "kills", 7 ) );
        platform->update();
    } // 소멸이 남은 쓰기를 마친다
    const uint8 arrGarbage[4] = { 0xDE, 0xAD, 0xBE, 0xEF };
    SW_REQUIRE_TRUE( FileUtil::writeFile( FileLocalStoreBackendTestAccess::makeSlotPath( FileLocalStoreBackend{ fixture._root }, LocalPlatformServices::kStatsSlot ), arrGarbage, sizeof( arrGarbage ) ).has_value() );
    unique_ptr<LocalPlatformServices> restarted;
    {
        SW_EXPECT_LOG( "LocalStore.ReadPreviousGeneration" );
        restarted = fixture.makePlatform();
    }
    SW_EXPECT_EQUAL( int64{ 3 }, LocalPlatformServicesTestAccess::getStat( *restarted, "kills" ) );
}

/** @brief [LocalPlatformServicesTest] 빈 이름은 거절하고, 줄바꿈 · `=` · 앞뒤 공백이 든 이름도 바이너리 슬롯이라 그대로 왕복한다(글 줄 형식은 다른 이름으로 읽었다) */
SW_TEST_CASE( LocalPlatformServicesTest, RefusesEmptyNamesAndKeepsOtherNamesVerbatim )
{
    LocalPlatformFixture fixture;
    {
        const unique_ptr<LocalPlatformServices> platform = fixture.makePlatform();
        SW_EXPECT_FALSE( platform->unlockAchievement( "" ) );
        SW_EXPECT_FALSE( platform->setStat( "", 1 ) );
        SW_EXPECT_TRUE( platform->unlockAchievement( "a\nb" ) );
        SW_EXPECT_TRUE( platform->unlockAchievement( " padded" ) );
        SW_EXPECT_TRUE( platform->setStat( "kills=99", 5 ) );
        platform->update();
    }
    const unique_ptr<LocalPlatformServices> restarted = fixture.makePlatform();
    SW_REQUIRE_EQUAL( size_t{ 2 }, restarted->getUnlockedAchievements().size() );
    SW_EXPECT_EQUAL( string( "a\nb" ), restarted->getUnlockedAchievements()[0] );
    SW_EXPECT_EQUAL( string( " padded" ), restarted->getUnlockedAchievements()[1] );
    SW_EXPECT_EQUAL( int64{ 5 }, LocalPlatformServicesTestAccess::getStat( *restarted, "kills=99" ) );
}

/** @brief [LocalPlatformServicesTest] 클라우드 파일은 왕복하고, 슬롯 이름 규칙 밖(폴더 밖 · 드라이브 · 대체 스트림 · 대문자)은 읽기 · 쓰기 모두 거절한다 */
SW_TEST_CASE( LocalPlatformServicesTest, CloudFilesStayInTheFolder )
{
    LocalPlatformFixture                    fixture;
    const unique_ptr<LocalPlatformServices> platform = fixture.makePlatform();
    const vector<uint8>                     bytes{ 1, 2, 3 };
    vector<uint8>                           read{ 9 };
    SW_EXPECT_TRUE( platform->readCloudFile( "save.bin", read ) == ReadResult::Missing );
    SW_EXPECT_TRUE( read.empty() );
    SW_REQUIRE_TRUE( platform->writeCloudFile( "save.bin", bytes ) );
    SW_REQUIRE_TRUE( platform->readCloudFile( "save.bin", read ) == ReadResult::Read ); // 읽기는 앞서 맡긴 쓰기 뒤에 돈다
    SW_EXPECT_TRUE( read == bytes );
    const utf8* arrOutside[] = { "", "../save.bin", "a/b", "a\\b", "C:save.bin", "save.bin:stream", "..", "Save.bin" };
    for ( const utf8* pName : arrOutside )
    {
        SW_EXPECT_FALSE_MSG( platform->writeCloudFile( pName, bytes ), pName );
        SW_EXPECT_TRUE_MSG( platform->readCloudFile( pName, read ) == ReadResult::Invalid, pName ); // 없는 파일(Missing)로 접지 않는다
    }
}

/** @brief [LocalPlatformServicesTest] 봉투는 맞지만 틀이 다른 바이트(옛 글 줄 형식 · 잘린 머리)는 읽지 않고, 그 슬롯을 이 실행이 덮지 않는다 */
SW_TEST_CASE( LocalPlatformServicesTest, RefusesSlotBytesOfAnotherFormat )
{
    using Contract = test::LocalStoreContract;
    LocalPlatformFixture fixture;
    {
        const unique_ptr<ILocalStore> store    = fixture.makeStore();
        const string_view             stats    = "wins=7\n";
        const string_view             unlocked = "one\ntwo\n";
        SW_REQUIRE_TRUE( Contract::write( *store, LocalPlatformServices::kStatsSlot, vector<uint8>( stats.begin(), stats.end() ) ) == LocalStoreResult::Ok );
        SW_REQUIRE_TRUE( Contract::write( *store, LocalPlatformServices::kAchievementsSlot, vector<uint8>( unlocked.begin(), unlocked.end() ) ) == LocalStoreResult::Ok );
    }
    SW_EXPECT_LOG( "Format.HeadRefused" );
    const unique_ptr<LocalPlatformServices> platform = fixture.makePlatform();
    SW_EXPECT_EQUAL( int64{ 0 }, LocalPlatformServicesTestAccess::getStat( *platform, "wins" ) );
    SW_EXPECT_TRUE( platform->getUnlockedAchievements().empty() );
}

/** @brief [LocalPlatformServicesTest] 있지만 빈 슬롯은 처음 실행이 아니라 틀이 다른 바이트다 — 그 실행은 덮지 않는다 */
SW_TEST_CASE( LocalPlatformServicesTest, EmptySlotIsNotTakenAsAFirstRun )
{
    using Contract = test::LocalStoreContract;
    LocalPlatformFixture fixture;
    {
        const unique_ptr<ILocalStore> store = fixture.makeStore();
        SW_REQUIRE_TRUE( Contract::write( *store, LocalPlatformServices::kAchievementsSlot, vector<uint8>{} ) == LocalStoreResult::Ok );
    }
    SW_EXPECT_LOG( "Format.HeadRefused" );
    {
        const unique_ptr<LocalPlatformServices> platform = fixture.makePlatform();
        SW_REQUIRE_TRUE( platform->unlockAchievement( "first_blood" ) );
        platform->update();
    } // 덮었다면 소멸이 그 쓰기를 마쳤다
    const unique_ptr<ILocalStore> store = fixture.makeStore();
    const LocalStoreCompletion    kept  = Contract::read( *store, LocalPlatformServices::kAchievementsSlot );
    SW_EXPECT_TRUE( kept._result == LocalStoreResult::Ok );
    SW_EXPECT_TRUE( kept._bytes.empty() );
}

SW_TEST_FILE_END()
