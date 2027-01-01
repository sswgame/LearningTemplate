// HubProfileRecordTest: 허브 진행 레코드는 진행 표(`HubProfileStore::getTable`)의 형식이다. 칸 선언(`HubProfile` 의 범위)이 쓰기와 읽기를 막는다.
// 레코드는 왕복하고, 깨진 바이트 · 범위 밖 값은 쓰지도 읽지도 않는다(nogpu, 에셋 없음).
#include "pch.h"

#include "Core/Serialization/BitWriter.h"

#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Samples/Hub/Server/HubProfileStore.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/ServiceStoreEntryTestUtil.h"

SW_TEST_FILE_BEGIN( TestHubProfileRecord )

using namespace sw;

/** @brief [HubProfileRecordTest] 레코드가 같은 값으로 돌아오고, 깨진 바이트와 범위 밖 진행은 거절된다. */
SW_TEST_CASE( HubProfileRecordTest, RecordRoundTripsAndRefusesCorruption )
{
    HubProfile saved;
    saved._level       = 7;
    saved._experience  = 1234;
    saved._coins       = 56;
    saved._herbCount   = 3;
    saved._defeatCount = 21;
    saved._position    = float3{ -12.5f, 0.0f, 40.25f };
    saved._bag         = { uint8{ 0 }, uint8{ 255 }, uint8{ 7 } };
    MemoryServiceDatabase database;
    ServiceTransaction    transaction;
    transaction.put( HubProfileStore::getTable(), "a1", saved );
    SW_REQUIRE_TRUE( ServiceCommitRunner::commitOnce( database, transaction ) == ServiceStoreResult::Ok );
    HubProfile loaded;
    SW_REQUIRE_TRUE( HubProfileStore::getTable().read( database, "a1", loaded ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 7, loaded._level );
    SW_EXPECT_EQUAL( 1234, loaded._experience );
    SW_EXPECT_EQUAL( 56, loaded._coins );
    SW_EXPECT_EQUAL( 3, loaded._herbCount );
    SW_EXPECT_EQUAL( 21, loaded._defeatCount );
    SW_EXPECT_TRUE( loaded._position == saved._position );
    SW_EXPECT_TRUE( loaded._bag == saved._bag );

    SW_EXPECT_LOG( "ServiceRecordUtil.DurableRecordVersionBytes" );
    ServiceTransaction broken;
    ServiceStoreTestAccess::putBytes( broken, HubProfileStore::getTable(), "a2", vector<uint8>{ uint8( 0xFF ) } );
    SW_REQUIRE_TRUE( ServiceCommitRunner::commitOnce( database, broken ) == ServiceStoreResult::Ok );
    HubProfile untouched;
    untouched._coins = 5;
    SW_EXPECT_TRUE( HubProfileStore::getTable().read( database, "a2", untouched ) == ServiceStoreResult::Corrupt );
    SW_EXPECT_EQUAL( 5, untouched._coins );

    SW_EXPECT_LOG( "ServiceRecordUtil.RecordVersionNotWritten" );
    HubProfile levelZero;
    levelZero._level = 0; // `Min = 1` 밖
    vector<uint8> refused;
    SW_EXPECT_FALSE( HubProfileStore::encodeRecord( levelZero, refused ) );
    SW_EXPECT_TRUE( refused.empty() );
}

/** @brief [HubProfileRecordTest] 가방 바이트는 레코드 방어 상한까지 저장소를 왕복하고(예전 가방 상한 32 KB · 레코드 상한 64 KB 를 넘는다), 넘으면 레코드를 쓰지 않는다 */
SW_TEST_CASE( HubProfileRecordTest, BagBytesAreLimited )
{
    HubProfile    profile;
    vector<uint8> bytes;
    profile._bag.assign( static_cast<size_t>( HubProfile::kMaxBagBytes ), uint8{ 1 } );
    SW_REQUIRE_TRUE( profile._bag.size() > size_t{ 64 * 1024 } );
    SW_EXPECT_TRUE( HubProfileStore::encodeRecord( profile, bytes ) );
    MemoryServiceDatabase database;
    ServiceTransaction    transaction;
    transaction.put( HubProfileStore::getTable(), "a1", profile );
    SW_REQUIRE_TRUE( ServiceCommitRunner::commitOnce( database, transaction ) == ServiceStoreResult::Ok );
    HubProfile loaded;
    SW_REQUIRE_TRUE( HubProfileStore::getTable().read( database, "a1", loaded ) == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( loaded._bag == profile._bag );
    SW_EXPECT_LOG( "ServiceRecordUtil.RecordVersionNotWritten" );
    profile._bag.push_back( uint8{ 1 } );
    SW_EXPECT_FALSE( HubProfileStore::encodeRecord( profile, bytes ) );
}

SW_TEST_FILE_END()
