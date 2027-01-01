#include "pch.h"

#include "Core/Base/Constants.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/ServiceIdempotency.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Kits/Feature/Online/OnlineCore/Server/ServiceIdempotencyTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/MemoryServiceDatabaseTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/ServiceStoreEntryTestUtil.h"

SW_TEST_FILE_BEGIN( TestServiceStore )

// ServiceStoreTest — 서비스 저장소 트랜잭션의 약속(원장 · 우편 · 거래가 기대는 것): "없어야 한다" 조건, 버전 조건, 원자성, 키 규칙,
// 그리고 그 위의 멱등 기록(응답 재생 · TTL 만료 · 탈퇴 정리). 메모리 구현으로 본다(SQL 구현도 같은 약속을 지킨다)(nogpu).

namespace
{
    const sw::hashed_string    kTable{ "test_table" };
    constexpr sw::AccountID    kOwner   = 0xA1;
    constexpr uint64           kHash    = 0x77;
    const sw::UnixMilliseconds kWritten = sw::UnixMilliseconds{ 1'700'000'000'000 };

    sw::vector<uint8> makeBytesOf( sw::string_view text )
    {
        return sw::vector<uint8>( text.begin(), text.end() );
    }

    /** @brief 멱등 요청(키 위 64 비트는 7)입니다. */
    sw::ServiceIdempotency::IdempotentRequest makeRequest( sw::AccountID ownerID, sw::string_view scope, uint64 keyLow, uint64 requestHash )
    {
        return sw::ServiceIdempotency::IdempotentRequest{
            ownerID, scope, sw::NetIdempotencyKey{ 7, keyLow },
            requestHash
        };
    }

    /** @brief 효과 없이 멱등 기록 하나(범위 `scope`, 키 7 / @p keyLow)를 `kWritten` 시각으로 넣습니다. */
    sw::ServiceStoreResult commitIdempotency( sw::IServiceStoreConnection& connection, sw::AccountID ownerID, uint64 keyLow )
    {
        return sw::ServiceCommitRunner::run<sw::ServiceStoreResult>( connection, "Test.Idempotency", [&]( sw::ServiceCommitAttempt& attempt ) -> sw::optional<sw::ServiceStoreResult>
        {
            sw::ServiceTransaction transaction;
            return sw::ServiceIdempotency::commit( attempt, transaction, makeRequest( ownerID, "scope", keyLow, kHash ), kWritten, makeBytesOf( "ok" ) );
        } );
    }
} // namespace

/**
 * @brief [ServiceStoreTest] "없어야 한다" 조건은 한 번만 이기고, 읽은 버전으로 건 조건은 그 사이 다른 커밋이 있으면 Conflict 다
 */
SW_TEST_CASE( ServiceStoreTest, VersionConditions )
{
    sw::MemoryServiceDatabase database;
    sw::ServiceTransaction    create;
    sw::ServiceStoreTestAccess::putBytes( create, kTable, "a", makeBytesOf( "1" ), sw::ServiceRecord::kAbsentVersion );
    SW_REQUIRE_TRUE( database.commit( create ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( database.commit( create ) == sw::ServiceStoreResult::Conflict );

    sw::ServiceRecord read;
    SW_REQUIRE_TRUE( database.readRecord( kTable, "a", read ) == sw::ServiceStoreResult::Ok );
    sw::ServiceTransaction other;
    sw::ServiceStoreTestAccess::putBytes( other, kTable, "a", makeBytesOf( "2" ) );
    SW_REQUIRE_TRUE( database.commit( other ) == sw::ServiceStoreResult::Ok );

    sw::ServiceTransaction stale;
    sw::ServiceStoreTestAccess::putBytes( stale, kTable, "a", makeBytesOf( "3" ), read._version );
    sw::ServiceCommitResult info;
    SW_EXPECT_TRUE( sw::ServiceCommitRunner::commitOnce( database, stale, &info ) == sw::ServiceStoreResult::Conflict );
    SW_EXPECT_EQUAL( 0, info._conflictIndex );
    SW_REQUIRE_TRUE( database.readRecord( kTable, "a", read ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( sw::ServiceStoreTestAccess::getBytes( read ) == makeBytesOf( "2" ) );
    SW_EXPECT_TRUE( database.readRecord( kTable, "missing", read ) == sw::ServiceStoreResult::NotFound );
}

/**
 * @brief [ServiceStoreTest] 쓰기 하나의 조건이 어긋나면 트랜잭션의 어떤 쓰기도 적용되지 않는다. 틀린 키 · 같은 키 둘은 Invalid 다
 */
SW_TEST_CASE( ServiceStoreTest, CommitsAreAtomic )
{
    sw::MemoryServiceDatabase database;
    sw::ServiceTransaction    seed;
    sw::ServiceStoreTestAccess::putBytes( seed, kTable, "taken", makeBytesOf( "x" ) );
    SW_REQUIRE_TRUE( database.commit( seed ) == sw::ServiceStoreResult::Ok );
    const uint64 hashBefore = sw::MemoryServiceDatabaseTestAccess::computeContentHash( database );

    sw::ServiceTransaction mixed;
    sw::ServiceStoreTestAccess::putBytes( mixed, kTable, "fresh", makeBytesOf( "y" ), sw::ServiceRecord::kAbsentVersion );
    sw::ServiceStoreTestAccess::putBytes( mixed, kTable, "taken", makeBytesOf( "z" ), sw::ServiceRecord::kAbsentVersion ); // 어긋난다
    sw::ServiceCommitResult info;
    SW_EXPECT_TRUE( sw::ServiceCommitRunner::commitOnce( database, mixed, &info ) == sw::ServiceStoreResult::Conflict );
    SW_EXPECT_EQUAL( 1, info._conflictIndex );
    SW_EXPECT_EQUAL( hashBefore, sw::MemoryServiceDatabaseTestAccess::computeContentHash( database ) );
    sw::ServiceRecord read;
    SW_EXPECT_TRUE( database.readRecord( kTable, "fresh", read ) == sw::ServiceStoreResult::NotFound );

    sw::ServiceTransaction badKey;
    sw::ServiceStoreTestAccess::putBytes( badKey, kTable, "Upper Case", makeBytesOf( "k" ) );
    SW_EXPECT_TRUE( database.commit( badKey ) == sw::ServiceStoreResult::Invalid );
    sw::ServiceTransaction twice;
    sw::ServiceStoreTestAccess::putBytes( twice, kTable, "dup", makeBytesOf( "1" ) );
    sw::ServiceStoreTestAccess::putBytes( twice, kTable, "dup", makeBytesOf( "2" ) );
    SW_EXPECT_TRUE( database.commit( twice ) == sw::ServiceStoreResult::Invalid );
    SW_EXPECT_TRUE( database.commit( sw::ServiceTransaction{} ) == sw::ServiceStoreResult::Invalid );
    SW_EXPECT_EQUAL( hashBefore, sw::MemoryServiceDatabaseTestAccess::computeContentHash( database ) );
}

/**
 * @brief [ServiceStoreTest] 멱등 기록 — 처음은 NotFound, 효과와 같은 트랜잭션으로 넣은 뒤에는 그때의 응답을 돌려준다. 같은 키로 둘째 기록은 Conflict 다
 */
SW_TEST_CASE( ServiceStoreTest, IdempotencyRecordsTheFirstReply )
{
    sw::MemoryServiceDatabase database;
    sw::vector<uint8>         reply;
    static constexpr uint64   kRequestHash = 0x1234; // static — 캡처 없는 `write` 안의 람다가 쓴다(지역 constexpr 는 컴파일러마다 캡처 판정이 갈린다)
    SW_EXPECT_TRUE( sw::ServiceIdempotency::findReply( database, makeRequest( kOwner, "a1", 9, kRequestHash ), reply ) == sw::ServiceStoreResult::NotFound );

    const auto write = []( sw::IServiceStoreConnection& connection, const utf8* pEffect, const utf8* pReply ) -> sw::ServiceStoreResult
    {
        return sw::ServiceCommitRunner::run<sw::ServiceStoreResult>( connection, "Test.Idempotency", [&]( sw::ServiceCommitAttempt& attempt ) -> sw::optional<sw::ServiceStoreResult>
        {
            sw::ServiceTransaction transaction;
            sw::ServiceStoreTestAccess::putBytes( transaction, kTable, "effect", makeBytesOf( pEffect ) );
            return sw::ServiceIdempotency::commit( attempt, transaction, makeRequest( kOwner, "a1", 9, kRequestHash ), kWritten, makeBytesOf( pReply ) ); // 충돌도 답으로 받는다
        } );
    };
    sw::UnreliableStoreConnection lostReply( database );
    lostReply._lostReplyCount = 1;
    SW_REQUIRE_TRUE( write( lostReply, "done", "reply-1" ) == sw::ServiceStoreResult::Ok ); // 쓰고 응답을 잃었다 — 기록이 있으면 적용된 것이다
    SW_REQUIRE_TRUE( sw::ServiceIdempotency::findReply( database, makeRequest( kOwner, "a1", 9, kRequestHash ), reply ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( reply == makeBytesOf( "reply-1" ) );
    // 같은 키를 다른 내용으로 다시 쓰면 처음 요청의 응답을 받지 못한다(Stripe 는 매개변수가 다르면 거절한다)
    SW_EXPECT_TRUE( sw::ServiceIdempotency::findReply( database, makeRequest( kOwner, "a1", 9, kRequestHash + 1 ), reply ) == sw::ServiceStoreResult::Invalid );

    SW_EXPECT_TRUE( write( database, "done-again", "reply-2" ) == sw::ServiceStoreResult::Conflict ); // 다른 서버가 같은 요청을 동시에 처리했다
    lostReply._lostReplyCount = 1;
    SW_EXPECT_TRUE( write( lostReply, "done-again", "reply-2" ) == sw::ServiceStoreResult::Conflict ); // 진 커밋의 응답까지 잃어도 적용되지 않은 답을 Ok 로 내지 않는다
    sw::ServiceRecord effect;
    SW_REQUIRE_TRUE( database.readRecord( kTable, "effect", effect ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( sw::ServiceStoreTestAccess::getBytes( effect ) == makeBytesOf( "done" ) );

    SW_EXPECT_TRUE( sw::ServiceIdempotency::findReply( database, makeRequest( kOwner, "a2", 9, kRequestHash ), reply ) == sw::ServiceStoreResult::NotFound );     // 범위가 다르면 다른 요청
    SW_EXPECT_TRUE( sw::ServiceIdempotency::findReply( database, makeRequest( kOwner + 1, "a1", 9, kRequestHash ), reply ) == sw::ServiceStoreResult::NotFound ); // 주인이 다르면 다른 요청
}

/**
 * @brief [ServiceStoreTest] 멱등 기록은 TTL 규칙이 쓴 시각부터 기간이 지난 뒤에 지운다 — 기간 안에는 재시도를 가리고, 지나면 기록과 색인 줄이 함께 사라진다
 */
SW_TEST_CASE( ServiceStoreTest, IdempotencyRecordsExpireAfterTheRetention )
{
    sw::MemoryServiceDatabase database;
    SW_REQUIRE_TRUE( commitIdempotency( database, kOwner, 1 ) == sw::ServiceStoreResult::Ok );
    SW_REQUIRE_EQUAL( 1, database.countRecords( sw::ServiceIdempotencyTestAccess::getExpiryTable().getName() ) );

    const sw::Duration        retention = sw::Duration::fromSeconds( 10 * sw::constant::time::kSecondsPerDay );
    sw::ServiceTTLRule        rule      = sw::ServiceIdempotencyTestAccess::makeTTLRule( retention );
    sw::ServiceTTLRule::SweepReport report;
    SW_REQUIRE_TRUE( sw::ServiceTTLRule::sweep( database, rule, kWritten + retention - sw::Duration::fromSeconds( 1 ), 100, 100, report ) == sw::ServiceStoreResult::Ok );
    sw::vector<uint8> reply;
    SW_EXPECT_TRUE( sw::ServiceIdempotency::findReply( database, makeRequest( kOwner, "scope", 1, kHash ), reply ) == sw::ServiceStoreResult::Ok ); // 기간 안 — 재시도를 가린다

    SW_REQUIRE_TRUE( sw::ServiceTTLRule::sweep( database, rule, kWritten + retention + sw::Duration::fromSeconds( 1 ), 100, 100, report ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, report._deletedCount );
    SW_EXPECT_TRUE( sw::ServiceIdempotency::findReply( database, makeRequest( kOwner, "scope", 1, kHash ), reply ) == sw::ServiceStoreResult::NotFound );
    SW_EXPECT_EQUAL( 0, database.countRecords( sw::ServiceIdempotencyTestAccess::getTable().getName() ) );
    SW_EXPECT_EQUAL( 0, database.countRecords( sw::ServiceIdempotencyTestAccess::getExpiryTable().getName() ) );
}

/**
 * @brief [ServiceStoreTest] 탈퇴 정리(`deleteAccount`)는 그 계정이 주인인 기록과 색인 줄만 지운다 — 범위가 달라도 모두 지우고, 다른 계정의 기록은 남긴다
 */
SW_TEST_CASE( ServiceStoreTest, IdempotencyDeleteAccountRemovesOnlyThatOwner )
{
    sw::MemoryServiceDatabase database;
    SW_REQUIRE_TRUE( commitIdempotency( database, kOwner, 1 ) == sw::ServiceStoreResult::Ok );
    SW_REQUIRE_TRUE( commitIdempotency( database, kOwner, 2 ) == sw::ServiceStoreResult::Ok );
    SW_REQUIRE_TRUE( commitIdempotency( database, kOwner + 1, 1 ) == sw::ServiceStoreResult::Ok );

    SW_REQUIRE_TRUE( sw::ServiceIdempotency::deleteAccount( database, kOwner ) == sw::ServiceStoreResult::Ok );
    sw::vector<uint8> reply;
    SW_EXPECT_TRUE( sw::ServiceIdempotency::findReply( database, makeRequest( kOwner, "scope", 1, kHash ), reply ) == sw::ServiceStoreResult::NotFound );
    SW_EXPECT_TRUE( sw::ServiceIdempotency::findReply( database, makeRequest( kOwner + 1, "scope", 1, kHash ), reply ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, database.countRecords( sw::ServiceIdempotencyTestAccess::getTable().getName() ) );
    SW_EXPECT_EQUAL( 1, database.countRecords( sw::ServiceIdempotencyTestAccess::getExpiryTable().getName() ) ); // 지운 기록의 색인 줄도 함께 갔다
    SW_EXPECT_TRUE( sw::ServiceIdempotency::deleteAccount( database, kOwner ) == sw::ServiceStoreResult::Ok ); // 멱등
}

/**
 * @brief [ServiceStoreTest] 종료 대기는 `onPoll` 이 거두는 동안 돌고, 거둔 것도 저장소에 남은 일도 없으면 한가하지 않아도 바로 돌아온다(끝낼 것이 없는 일을 시한까지 기다리지 않는다)
 */
SW_TEST_CASE( ServiceStoreTest, FlushReturnsWhenNothingCanFinish )
{
    sw::MemoryServiceDatabase database;
    sw::MemoryServiceStore    store{ &database };
    int32                     pollCount = 0;
    store.flushUntilIdle( []()
    { return false; }, [&pollCount]()
    { return ++pollCount <= 2 ? 1 : 0; } );
    SW_EXPECT_EQUAL( 3, pollCount ); // 거둔 두 번은 다시 돌고, 빈 셋째에서 멈춘다
}

SW_TEST_FILE_END()
