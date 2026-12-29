#include "pch.h"

#include "Core/Serialization/BitWriter.h"

#include "Engine/Data/Serialization/Serializer/BinarySerializer.h"

#include "Game/Framework/Runtime/Online/Sanction/Server/ServiceSanctionStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/ServiceStoreEntryTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestServiceSanctionStore )
using namespace sw;

namespace
{
    /** @struct ServiceSanctionStoreTestAccess @brief `ServiceSanctionStore` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ServiceSanctionStoreTestAccess
    {
        static constexpr const utf8* kGetTable = "getTable";

        static const ServiceRecordTable<ServiceSanctionState>& getTable() { return test::ReflectedMethod<const ServiceRecordTable<ServiceSanctionState>&()>::callStatic<ServiceSanctionStore>( kGetTable ); }
    };
} // namespace

// ServiceSanctionTest — 제재 레코드의 왕복과 로그인 차단(정지 · 영구 정지는 막고 채팅 금지는 막지 않는다), 상한 그대로인 사유,
// 깨진 레코드 거절, 모두 풀면 지우기(nogpu).

namespace
{
    constexpr uint64               kAccount = 22;
    constexpr uint64               kOther   = 11;
    constexpr sw::UnixMilliseconds kNow{ 1700000000000ll };
} // namespace

/**
 * @brief [ServiceSanctionTest] 제재 레코드는 왕복하고, 기간 정지는 그때까지 · 영구 정지는 영원히 로그인을 막으며, 채팅 금지는 로그인을 막지 않는다
 */
SW_TEST_CASE( ServiceSanctionTest, SanctionsBlockLogin )
{
    sw::MemoryServiceDatabase database;
    sw::ServiceSanctionState  state;
    state._reasonCode                                  = "sanction.spam";
    state._arrUntilByType[sw::ServiceSanctionType::ChatMute] = kNow + sw::Duration::fromMilliseconds( 1000 );
    sw::ServiceTransaction transaction;
    sw::ServiceSanctionStore::stageWrite( transaction, kAccount, state );
    SW_REQUIRE_TRUE( database.commit( transaction ) == sw::ServiceStoreResult::Ok );

    sw::ServiceSanctionState read;
    SW_REQUIRE_TRUE( sw::ServiceSanctionStore::readState( database, kAccount, read ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( state._reasonCode, read._reasonCode );
    SW_EXPECT_TRUE( sw::ServiceSanctionStore::isActive( read, sw::ServiceSanctionType::ChatMute, kNow ) );
    SW_EXPECT_FALSE( sw::ServiceSanctionStore::isActive( read, sw::ServiceSanctionType::ChatMute, kNow + sw::Duration::fromMilliseconds( 1000 ) ) );
    SW_EXPECT_TRUE( sw::ServiceSanctionStore::getLoginBlockedUntil( read, kNow ) == sw::UnixMilliseconds{} );

    read._arrUntilByType[sw::ServiceSanctionType::Suspend] = kNow + sw::Duration::fromMilliseconds( 5000 );
    SW_EXPECT_TRUE( sw::ServiceSanctionStore::getLoginBlockedUntil( read, kNow ) == kNow + sw::Duration::fromMilliseconds( 5000 ) );
    read._arrUntilByType[sw::ServiceSanctionType::Ban] = sw::ServiceSanctionState::kPermanent;
    SW_EXPECT_TRUE( sw::ServiceSanctionStore::getLoginBlockedUntil( read, kNow ) == sw::ServiceSanctionState::kPermanent );

    sw::ServiceSanctionState none;
    SW_REQUIRE_TRUE( sw::ServiceSanctionStore::readState( database, kOther, none ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( uint64( 0 ), none._version );
}

/**
 * @brief [ServiceSanctionTest] 상태 타입의 상한(관리자 프로토콜이 받는 길이) 그대로인 사유도 쓴 뒤 다시 읽힌다
 * @details 결함: 읽기가 따로 둔 상한(64)이 쓰기 · 프로토콜 상한(256)보다 작아, GM 이 65 바이트 이상 사유로 건 제재 레코드는 다시는 읽히지 않았다(Unavailable).
 */
SW_TEST_CASE( ServiceSanctionTest, ReasonAtTheStateLimitRoundTrips )
{
    // 틀리면: 읽기 상한이 쓰기 상한보다 작으면 readState 가 Unavailable 이라 두 번째 REQUIRE 가 진다.
    sw::MemoryServiceDatabase database;
    sw::ServiceSanctionState  state;
    state._reasonCode.assign( static_cast<size_t>( sw::ServiceSanctionState::kMaxReasonCodeSize ), 'r' );
    state._arrUntilByType[sw::ServiceSanctionType::Suspend] = kNow + sw::Duration::fromMilliseconds( 1000 );
    sw::ServiceTransaction transaction;
    sw::ServiceSanctionStore::stageWrite( transaction, kAccount, state );
    SW_REQUIRE_TRUE( database.commit( transaction ) == sw::ServiceStoreResult::Ok );

    sw::ServiceSanctionState read;
    SW_REQUIRE_TRUE( sw::ServiceSanctionStore::readState( database, kAccount, read ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( state._reasonCode, read._reasonCode );
    SW_EXPECT_TRUE( sw::ServiceSanctionStore::getLoginBlockedUntil( read, kNow ) == kNow + sw::Duration::fromMilliseconds( 1000 ) );
}

/** @brief [ServiceSanctionTest] 저장소 바이트는 믿지 않는다: 모르는 형식 · 잘린 몸 · 상한을 넘는 사유는 빈 제재(Ok)가 아니라 Unavailable 이고, 계정 0 은 Invalid 다 */
SW_TEST_CASE( ServiceSanctionTest, CorruptRecordIsNotReadAsNoSanction )
{
    // 틀리면: 깨진 레코드를 "제재 없음" 으로 읽으면 정지된 계정이 들어온다 — 해당 Unavailable 단언이, 계정 0 검사를 빼면 Invalid 단언이 진다.
    SW_EXPECT_LOG( "ServiceRecordUtil.DurableRecordVersionBytes" );
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    sw::MemoryServiceDatabase database;
    const sw::string          key      = sw::ServiceKeyUtil::makeHex64( kAccount );
    auto                      readWith = [&]( sw::vector<uint8> bytes )
    {
        sw::ServiceTransaction transaction;
        sw::ServiceStoreTestAccess::putBytes( transaction, ServiceSanctionStoreTestAccess::getTable(), key, std::move( bytes ) );
        SW_EXPECT_TRUE( database.commit( transaction ) == sw::ServiceStoreResult::Ok );
        sw::ServiceSanctionState read;
        return sw::ServiceSanctionStore::readState( database, kAccount, read );
    };
    SW_EXPECT_TRUE( readWith( sw::vector<uint8>{ 9 } ) == sw::ServiceStoreResult::Unavailable ); // 이 빌드가 모르는 형식
    SW_EXPECT_TRUE( readWith( sw::vector<uint8>{ 0 } ) == sw::ServiceStoreResult::Unavailable ); // 형식 머리만 있고 몸이 잘렸다

    sw::ServiceSanctionState overlong; // 형식은 맞고 사유 길이만 상한 + 1 — 선언 범위(MaxCount)로 거절한다
    overlong._reasonCode = sw::string( static_cast<size_t>( sw::ServiceSanctionState::kMaxReasonCodeSize ) + 1, 'r' );
    sw::vector<uint8> overlongBytes;
    SW_REQUIRE_TRUE( sw::BinarySerializer::serialize( &overlong, *sw::ServiceSanctionState::StaticType(), overlongBytes, sw::SerializeWriteParams::versioned( 0 ) ) );
    SW_EXPECT_TRUE( readWith( overlongBytes ) == sw::ServiceStoreResult::Unavailable );

    sw::ServiceSanctionState none;
    SW_EXPECT_TRUE( sw::ServiceSanctionStore::readState( database, 0, none ) == sw::ServiceStoreResult::Invalid );
}

/** @brief [ServiceSanctionTest] 모든 종류를 풀면 레코드를 지우고, 레코드가 없던 계정(버전 0)에는 아무것도 쓰지 않는다. 범위 밖 종류는 걸려 있지 않다 */
SW_TEST_CASE( ServiceSanctionTest, LiftingEverythingErasesTheRecord )
{
    // 틀리면: 빈 상태를 지우지 않고 쓰면 countRecords 단언이, 버전 0 에 지우기를 넣으면 isEmpty 단언이, 종류 범위 검사를 빼면 Count 단언이 진다.
    sw::MemoryServiceDatabase database;
    sw::ServiceSanctionState  state;
    state._arrUntilByType[sw::ServiceSanctionType::Ban] = sw::ServiceSanctionState::kPermanent;
    sw::ServiceTransaction write;
    sw::ServiceSanctionStore::stageWrite( write, kAccount, state );
    SW_REQUIRE_TRUE( database.commit( write ) == sw::ServiceStoreResult::Ok );

    sw::ServiceSanctionState read;
    SW_REQUIRE_TRUE( sw::ServiceSanctionStore::readState( database, kAccount, read ) == sw::ServiceStoreResult::Ok );
    SW_REQUIRE_TRUE( read._version != 0 );
    read._arrUntilByType[sw::ServiceSanctionType::Ban] = sw::UnixMilliseconds{};
    sw::ServiceTransaction lift;
    sw::ServiceSanctionStore::stageWrite( lift, kAccount, read );
    SW_REQUIRE_TRUE( database.commit( lift ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 0, database.countRecords( ServiceSanctionStoreTestAccess::getTable() ) );

    sw::ServiceTransaction nothing;
    sw::ServiceSanctionStore::stageWrite( nothing, kOther, sw::ServiceSanctionState{} );
    SW_EXPECT_TRUE( nothing.isEmpty() );

    SW_EXPECT_FALSE( sw::ServiceSanctionStore::isActive( state, sw::ServiceSanctionType::Count, kNow ) );
}

/** @brief [ServiceSanctionTest] 범위 제재는 왕복하고 그 범위 · 종류에만 걸리며, 채널 입장 금지는 로그인을 막지 않고 서버 입장 금지는 그 서버의 로그인을 막는다 */
SW_TEST_CASE( ServiceSanctionTest, ScopedSanctionAppliesOnlyToItsScope )
{
    sw::MemoryServiceDatabase  database;
    sw::ServiceSanctionState   state;
    const sw::UnixMilliseconds until = kNow + sw::Duration::fromMilliseconds( 1000 );
    SW_REQUIRE_TRUE( sw::ServiceSanctionStore::setScoped( state, sw::ServiceScopedSanctionType::EntryBan, "channel.1", until, kNow ) );
    sw::ServiceTransaction transaction;
    sw::ServiceSanctionStore::stageWrite( transaction, kAccount, state );
    SW_REQUIRE_TRUE( database.commit( transaction ) == sw::ServiceStoreResult::Ok );

    sw::ServiceSanctionState read;
    SW_REQUIRE_TRUE( sw::ServiceSanctionStore::readState( database, kAccount, read ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( sw::ServiceSanctionStore::getScopedUntil( read, sw::ServiceScopedSanctionType::EntryBan, "channel.1", "server.1", kNow ) == until );
    SW_EXPECT_TRUE( sw::ServiceSanctionStore::getScopedUntil( read, sw::ServiceScopedSanctionType::EntryBan, "channel.2", "server.1", kNow ) == sw::UnixMilliseconds{} );
    SW_EXPECT_TRUE( sw::ServiceSanctionStore::getScopedUntil( read, sw::ServiceScopedSanctionType::ChatMute, "channel.1", "server.1", kNow ) == sw::UnixMilliseconds{} );
    SW_EXPECT_TRUE( sw::ServiceSanctionStore::getLoginBlockedUntil( read, kNow, "server.1" ) == sw::UnixMilliseconds{} );

    SW_REQUIRE_TRUE( sw::ServiceSanctionStore::setScoped( read, sw::ServiceScopedSanctionType::EntryBan, "server.1", until, kNow ) );
    SW_EXPECT_TRUE( sw::ServiceSanctionStore::getLoginBlockedUntil( read, kNow, "server.1" ) == until );
    SW_EXPECT_TRUE( sw::ServiceSanctionStore::getLoginBlockedUntil( read, kNow, "server.2" ) == sw::UnixMilliseconds{} );
}

SW_TEST_FILE_END()
