// UserContentStoreLogicTest — 사용자 제작 콘텐츠 저장 규칙(메모리 저장소): 올리기는 줄 셋을 쓰고 같은 멱등 키의 재전송은 다시 쓰지 않으며, 계정 상한을 넘으면 QuotaReached,
// 목록은 최근 것부터 쪽으로 넘기고, 깨진 키 · 다른 종류의 커서는 저장소에 닿기 전에 거절하고, 지우기는 올린 계정만, 신고는 신고 큐에 쌓이고, 탈퇴 정리는 그 계정의 줄만 지운다.
// 같은 계정의 재신고는 쌓이지 않고, 영구 정지된 계정의 콘텐츠는 지우지 않고 숨기며, GM 내리기는 올린 계정과 상관없이 줄 셋을 지운다.
// 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/UserContent/Server/UserContentStoreLogic.h"
#include "Game/Framework/Runtime/Online/Report/Server/ServiceReportStore.h"
#include "Game/Framework/Runtime/Online/Sanction/Server/ServiceSanctionStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Online/Report/Server/ServiceReportStoreTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/MemoryServiceDatabaseTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestUserContentStoreLogic )

using namespace sw;

namespace
{
    /** @struct UserContentStoreLogicTestAccess @brief `UserContentStoreLogic` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct UserContentStoreLogicTestAccess
    {
        static constexpr const utf8* kGetReportedExpiryTable = "getReportedExpiryTable";

        static const ServiceIndexTable& getReportedExpiryTable() { return test::ReflectedMethod<const ServiceIndexTable&()>::callStatic<UserContentStoreLogic>( kGetReportedExpiryTable ); }
    };

    constexpr AccountID        kAuthor   = 22;
    constexpr AccountID        kStranger = 33;
    constexpr UnixMilliseconds kNow{ 1700000000000ll };
    constexpr const utf8*      kType     = "voxel_island";
    constexpr int32            kMaxOwned = 3;

    /** @brief 서버가 채우는 값입니다. @p uploadNumber 가 멱등 키와 고유 칸을 정해 같은 수는 같은 요청의 재전송입니다. */
    UserContentCallInput makeInput( AccountID accountID, uint64 uploadNumber, UnixMilliseconds now = kNow, int32 maxOwned = kMaxOwned )
    {
        UserContentCallInput input;
        input._authorName           = "author";
        input._accountID            = accountID;
        input._now                  = now;
        input._keyHigh              = accountID;
        input._keyLow               = uploadNumber;
        input._uniqueID             = accountID * 1000 + uploadNumber;
        input._maxContentPerAccount = maxOwned;
        input._listHiddenAuthor.push_back( ServiceSanctionType::Ban );
        return input;
    }

    UserContentUploadRequest makeUpload( size_t byteCount = 64, string_view type = kType )
    {
        UserContentUploadRequest request;
        request._type = string( type );
        request._bytes.assign( byteCount, uint8( 0x5A ) );
        return request;
    }

    /** @brief 올리고 키를 돌려줍니다. 올리기가 Ok 가 아니면 케이스가 실패합니다. */
    string uploadContent( MemoryServiceDatabase& database, AccountID accountID, uint64 uploadNumber, UnixMilliseconds now = kNow, int32 maxOwned = kMaxOwned )
    {
        UserContentUploadReply reply;
        SW_EXPECT_TRUE( UserContentStoreLogic::upload( database, makeUpload(), makeInput( accountID, uploadNumber, now, maxOwned ), reply ) == UserContentResult::Ok );
        return reply._contentKey;
    }

    UserContentListReply listPage( MemoryServiceDatabase& database, AccountID accountID, string_view cursor = {}, int32 maxCount = 20 )
    {
        UserContentListRequest request;
        request._type     = kType;
        request._cursor   = string( cursor );
        request._maxCount = maxCount;
        UserContentListReply reply;
        SW_EXPECT_TRUE( UserContentStoreLogic::list( database, request, makeInput( accountID, 0 ), reply ) == UserContentResult::Ok );
        return reply;
    }

    UserContentServiceResult reportContent( MemoryServiceDatabase& database, AccountID reporterID, string_view contentKey, string_view reason = "inappropriate" )
    {
        UserContentReportRequest request;
        request._contentKey = string( contentKey );
        request._reason     = string( reason );
        return UserContentStoreLogic::report( database, request, makeInput( reporterID, 900 ) );
    }

    int32 countReports( const MemoryServiceDatabase& database )
    {
        return database.countRecords( ServiceReportStoreTestAccess::getTable() );
    }

    /** @brief 계정의 영구 정지를 @p until 까지로 씁니다(기준점이면 풀기). */
    void banAccount( MemoryServiceDatabase& database, AccountID accountID, UnixMilliseconds until )
    {
        ServiceSanctionState state;
        SW_EXPECT_TRUE( ServiceSanctionStore::readState( database, accountID, state ) == ServiceStoreResult::Ok );
        state._arrUntilByType[ServiceSanctionType::Ban] = until;
        ServiceTransaction transaction;
        ServiceSanctionStore::stageWrite( transaction, accountID, state );
        SW_EXPECT_TRUE( database.commit( transaction ) == ServiceStoreResult::Ok );
    }

    int32 countRows( const MemoryServiceDatabase& database )
    {
        return database.countRecords( UserContentStoreLogic::getContentTable() ) + database.countRecords( UserContentStoreLogic::getBytesTable() ) +
               database.countRecords( UserContentStoreLogic::getUploadTable() );
    }
} // namespace

/** @brief [UserContentStoreLogicTest] 올린 콘텐츠는 다른 계정의 목록에 보이고(내 것 표시 없음) 받은 바이트가 올린 그대로다. 올린 계정의 목록은 내 것으로 표시한다 */
SW_TEST_CASE( UserContentStoreLogicTest, UploadedContentIsListedAndDownloaded )
{
    MemoryServiceDatabase database;
    const string          contentKey = uploadContent( database, kAuthor, 1 );
    SW_REQUIRE_TRUE( contentKey.empty() == false );

    const UserContentListReply seenByStranger = listPage( database, kStranger );
    SW_REQUIRE_TRUE( seenByStranger._listContent.size() == 1 );
    SW_EXPECT_EQUAL( contentKey, seenByStranger._listContent[0]._contentKey );
    SW_EXPECT_EQUAL( string( "author" ), seenByStranger._listContent[0]._authorName );
    SW_EXPECT_EQUAL( 64, seenByStranger._listContent[0]._byteCount );
    SW_EXPECT_TRUE( seenByStranger._listContent[0]._created == kNow );
    SW_EXPECT_TRUE( seenByStranger._listContent[0]._bMine == SW_FALSE );
    SW_EXPECT_TRUE( seenByStranger._nextCursor.empty() );
    SW_EXPECT_TRUE( listPage( database, kAuthor )._listContent[0]._bMine == SW_TRUE );

    UserContentDownloadReply fetched;
    SW_EXPECT_TRUE( UserContentStoreLogic::download( database, contentKey, makeInput( kStranger, 0 ), fetched ) == UserContentResult::Ok );
    SW_EXPECT_TRUE( fetched._bytes == makeUpload()._bytes );
    SW_EXPECT_EQUAL( contentKey, fetched._view._contentKey );
}

/** @brief [UserContentStoreLogicTest] 같은 멱등 키의 재전송은 앞의 키를 돌려주고 줄을 더 쓰지 않는다(시각이 달라도 같다) */
SW_TEST_CASE( UserContentStoreLogicTest, ReplayedUploadWritesNothing )
{
    MemoryServiceDatabase database;
    const string          first      = uploadContent( database, kAuthor, 1 );
    const uint64          hashBefore = MemoryServiceDatabaseTestAccess::computeContentHash( database );
    const string          replayed   = uploadContent( database, kAuthor, 1, kNow + Duration::fromMilliseconds( 5000 ) );
    SW_EXPECT_EQUAL( first, replayed );
    SW_EXPECT_EQUAL( hashBefore, MemoryServiceDatabaseTestAccess::computeContentHash( database ) );
    SW_EXPECT_EQUAL( 3, countRows( database ) );
}

/** @brief [UserContentStoreLogicTest] 계정 상한을 채우면 QuotaReached 이고 아무것도 쓰지 않는다. 하나를 지우면 다시 올릴 수 있고, 다른 계정의 수는 세지 않는다 */
SW_TEST_CASE( UserContentStoreLogicTest, QuotaCountsTheAccountsOwnContent )
{
    MemoryServiceDatabase database;
    string                lastKey;
    for ( uint64 uploadNumber = 1; uploadNumber <= static_cast<uint64>( kMaxOwned ); ++uploadNumber )
    {
        lastKey = uploadContent( database, kAuthor, uploadNumber, kNow + Duration::fromMilliseconds( static_cast<int64>( uploadNumber ) ) );
    }
    const uint64           hashBefore = MemoryServiceDatabaseTestAccess::computeContentHash( database );
    UserContentUploadReply refused;
    SW_EXPECT_TRUE( UserContentStoreLogic::upload( database, makeUpload(), makeInput( kAuthor, 9 ), refused ) == UserContentResult::QuotaReached );
    SW_EXPECT_TRUE( refused._contentKey.empty() );
    SW_EXPECT_EQUAL( hashBefore, MemoryServiceDatabaseTestAccess::computeContentHash( database ) );
    SW_EXPECT_TRUE( uploadContent( database, kStranger, 1 ).empty() == false ); // 다른 계정은 자기 수만 센다

    SW_EXPECT_TRUE( UserContentStoreLogic::deleteContent( database, kAuthor, lastKey ) == UserContentResult::Ok );
    SW_EXPECT_TRUE( uploadContent( database, kAuthor, 9 ).empty() == false );
}

/** @brief [UserContentStoreLogicTest] 목록은 최근 것부터이고 쪽이 가득 차면 다음 커서를 준다. 커서로 이어 읽으면 겹치지 않고 끝에서 커서가 빈다 */
SW_TEST_CASE( UserContentStoreLogicTest, ListPagesNewestFirst )
{
    MemoryServiceDatabase database;
    const string          oldest = uploadContent( database, kAuthor, 1, kNow );
    const string          middle = uploadContent( database, kAuthor, 2, kNow + Duration::fromMilliseconds( 1000 ) );
    const string          newest = uploadContent( database, kAuthor, 3, kNow + Duration::fromMilliseconds( 2000 ) );

    const UserContentListReply firstPage = listPage( database, kStranger, {}, 2 );
    SW_REQUIRE_TRUE( firstPage._listContent.size() == 2 );
    SW_EXPECT_EQUAL( newest, firstPage._listContent[0]._contentKey );
    SW_EXPECT_EQUAL( middle, firstPage._listContent[1]._contentKey );
    SW_EXPECT_EQUAL( middle, firstPage._nextCursor );

    const UserContentListReply secondPage = listPage( database, kStranger, firstPage._nextCursor, 2 );
    SW_REQUIRE_TRUE( secondPage._listContent.size() == 1 );
    SW_EXPECT_EQUAL( oldest, secondPage._listContent[0]._contentKey );
    SW_EXPECT_TRUE( secondPage._nextCursor.empty() );
}

/** @brief [UserContentStoreLogicTest] 키 모양이 아닌 글(경로 · 대문자 16진 · 키 글자 밖의 종류 · 긴 글)과 다른 종류의 커서는 저장소에 닿기 전에 kInvalidRequest 다 */
SW_TEST_CASE( UserContentStoreLogicTest, MalformedKeysNeverReachTheStore )
{
    MemoryServiceDatabase database;
    const string          contentKey = uploadContent( database, kAuthor, 1 );
    const uint64          hashBefore = MemoryServiceDatabaseTestAccess::computeContentHash( database );
    const uint64          commits    = MemoryServiceDatabaseTestAccess::getCommitCount( database );

    string upperHex = contentKey;
    upperHex[upperHex.size() - 1] = 'A'; // 같은 수를 달리 적은 글이 다른 키로 읽히지 않는다
    string trailingSlash = contentKey;
    trailingSlash.append( "/" );
    const string arrBroken[] = { "", "voxel_island", "../usercontent_item/x", "voxel island/0000018bcfe56800/0000000000000001", "VOXEL/0000018bcfe56800/0000000000000001",
                                 "voxel_island/18bcfe56800/1", upperHex, trailingSlash, string( 200, 'a' ) };
    for ( const string& broken : arrBroken )
    {
        UserContentDownloadReply fetched;
        SW_EXPECT_TRUE( UserContentStoreLogic::download( database, broken, makeInput( kStranger, 0 ), fetched ).hasError( OnlineError::kInvalidRequest ) );
        SW_EXPECT_TRUE( fetched._bytes.empty() );
        SW_EXPECT_TRUE( UserContentStoreLogic::deleteContent( database, kAuthor, broken ).hasError( OnlineError::kInvalidRequest ) );
        SW_EXPECT_TRUE( reportContent( database, kStranger, broken ).hasError( OnlineError::kInvalidRequest ) );
    }

    UserContentListRequest foreignCursor;
    foreignCursor._type   = "other_type";
    foreignCursor._cursor = contentKey;
    UserContentListReply listed;
    SW_EXPECT_TRUE( UserContentStoreLogic::list( database, foreignCursor, makeInput( kStranger, 0 ), listed ).hasError( OnlineError::kInvalidRequest ) );
    UserContentListRequest badType;
    badType._type = "Voxel/Island";
    SW_EXPECT_TRUE( UserContentStoreLogic::list( database, badType, makeInput( kStranger, 0 ), listed ).hasError( OnlineError::kInvalidRequest ) );

    SW_EXPECT_EQUAL( hashBefore, MemoryServiceDatabaseTestAccess::computeContentHash( database ) );
    SW_EXPECT_EQUAL( commits, MemoryServiceDatabaseTestAccess::getCommitCount( database ) );
}

/** @brief [UserContentStoreLogicTest] 빈 바이트 · 와이어 상한을 넘는 바이트 · 키 글자 밖의 종류 · 멱등 키 없는 올리기는 kInvalidRequest 이고 아무것도 쓰지 않는다 */
SW_TEST_CASE( UserContentStoreLogicTest, MalformedUploadsWriteNothing )
{
    MemoryServiceDatabase  database;
    UserContentUploadReply reply;
    SW_EXPECT_TRUE( UserContentStoreLogic::upload( database, makeUpload( 0 ), makeInput( kAuthor, 1 ), reply ).hasError( OnlineError::kInvalidRequest ) );
    const size_t tooLarge = static_cast<size_t>( UserContentProtocol::kMaxContentBytes ) + 1;
    SW_EXPECT_TRUE( UserContentStoreLogic::upload( database, makeUpload( tooLarge ), makeInput( kAuthor, 1 ), reply ).hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( UserContentStoreLogic::upload( database, makeUpload( 64, "voxel/island" ), makeInput( kAuthor, 1 ), reply ).hasError( OnlineError::kInvalidRequest ) );
    UserContentCallInput noKey = makeInput( kAuthor, 0 );
    noKey._keyHigh             = 0;
    SW_EXPECT_TRUE( UserContentStoreLogic::upload( database, makeUpload(), noKey, reply ).hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_EQUAL( 0, countRows( database ) );
}

/** @brief [UserContentStoreLogicTest] 남의 콘텐츠는 지울 수 없다(kNotFound — 있는지도 알리지 않는다). 올린 계정이 지우면 줄 셋이 모두 사라지고 다시 받으면 kNotFound 다 */
SW_TEST_CASE( UserContentStoreLogicTest, OnlyTheAuthorDeletes )
{
    MemoryServiceDatabase database;
    const string          contentKey = uploadContent( database, kAuthor, 1 );
    const uint64          hashBefore = MemoryServiceDatabaseTestAccess::computeContentHash( database );
    SW_EXPECT_TRUE( UserContentStoreLogic::deleteContent( database, kStranger, contentKey ).hasError( OnlineError::kNotFound ) );
    SW_EXPECT_EQUAL( hashBefore, MemoryServiceDatabaseTestAccess::computeContentHash( database ) );

    SW_EXPECT_TRUE( UserContentStoreLogic::deleteContent( database, kAuthor, contentKey ) == UserContentResult::Ok );
    SW_EXPECT_EQUAL( 0, countRows( database ) );
    SW_EXPECT_TRUE( UserContentStoreLogic::deleteContent( database, kAuthor, contentKey ).hasError( OnlineError::kNotFound ) );
    UserContentDownloadReply fetched;
    SW_EXPECT_TRUE( UserContentStoreLogic::download( database, contentKey, makeInput( kStranger, 0 ), fetched ).hasError( OnlineError::kNotFound ) );
    SW_EXPECT_TRUE( listPage( database, kStranger )._listContent.empty() );
}

/** @brief [UserContentStoreLogicTest] 신고는 신고 큐에 열린 신고 하나로 쌓인다(종류 usercontent · 대상은 올린 계정 · 문맥 줄에 콘텐츠 키). 자기 것 · 없는 것 · 코드가 아닌 사유는 쌓이지 않는다 */
SW_TEST_CASE( UserContentStoreLogicTest, ReportOpensOneQueueEntry )
{
    MemoryServiceDatabase database;
    const string          contentKey = uploadContent( database, kAuthor, 1 );
    SW_EXPECT_TRUE( reportContent( database, kAuthor, contentKey ) == UserContentResult::OwnContent );
    SW_EXPECT_TRUE( reportContent( database, kStranger, contentKey, "Free text reason!" ).hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( reportContent( database, kStranger, "voxel_island/0000000000000001/0000000000000001" ).hasError( OnlineError::kNotFound ) );
    SW_EXPECT_EQUAL( 0, database.countRecords( ServiceReportStoreTestAccess::getTable() ) );

    SW_EXPECT_TRUE( reportContent( database, kStranger, contentKey ) == UserContentResult::Ok );
    vector<ServiceReport> listReport;
    string                nextCursor;
    SW_REQUIRE_TRUE( ServiceReportStore::listReports( database, true, "", 10, listReport, nextCursor ) == ServiceStoreResult::Ok );
    SW_REQUIRE_TRUE( listReport.size() == 1 );
    SW_EXPECT_EQUAL( string( ServiceReportConstant::kUserContentCategory ), listReport[0]._category );
    SW_EXPECT_EQUAL( string( kType ), listReport[0]._context );
    SW_EXPECT_EQUAL( string( "inappropriate" ), listReport[0]._reason );
    SW_EXPECT_EQUAL( kStranger, listReport[0]._reporterID );
    SW_EXPECT_EQUAL( kAuthor, listReport[0]._targetID );
    SW_REQUIRE_TRUE( listReport[0]._listLine.size() == 1 );
    SW_EXPECT_EQUAL( contentKey, listReport[0]._listLine[0]._text );
    SW_EXPECT_EQUAL( kAuthor, listReport[0]._listLine[0]._senderID );
}

/** @brief [UserContentStoreLogicTest] 같은 계정이 같은 콘텐츠를 다시 신고하면(콘텐츠가 내려간 뒤에도) Ok 이고 신고가 늘지 않는다. 다른 계정의 신고는 따로 쌓인다 */
SW_TEST_CASE( UserContentStoreLogicTest, RepeatedReportsOpenOneEntry )
{
    constexpr AccountID   kOther = 44;
    MemoryServiceDatabase database;
    const string          contentKey = uploadContent( database, kAuthor, 1 );
    SW_REQUIRE_TRUE( reportContent( database, kStranger, contentKey ) == UserContentResult::Ok );
    const uint64 hashBefore = MemoryServiceDatabaseTestAccess::computeContentHash( database );
    SW_EXPECT_TRUE( reportContent( database, kStranger, contentKey ) == UserContentResult::Ok );
    SW_EXPECT_TRUE( reportContent( database, kStranger, contentKey, "spam" ) == UserContentResult::Ok );
    SW_EXPECT_EQUAL( hashBefore, MemoryServiceDatabaseTestAccess::computeContentHash( database ) );
    SW_EXPECT_EQUAL( 1, countReports( database ) );

    SW_EXPECT_TRUE( reportContent( database, kOther, contentKey ) == UserContentResult::Ok );
    SW_EXPECT_EQUAL( 2, countReports( database ) );

    SW_REQUIRE_TRUE( UserContentStoreLogic::deleteContent( database, kAuthor, contentKey ) == UserContentResult::Ok );
    SW_EXPECT_TRUE( reportContent( database, kStranger, contentKey ) == UserContentResult::Ok );
    SW_EXPECT_EQUAL( 2, countReports( database ) );
}

/** @brief [UserContentStoreLogicTest] 신고한 표식은 TTL 이 지나면 색인 줄과 함께 사라진다 */
SW_TEST_CASE( UserContentStoreLogicTest, ReportedMarkersExpire )
{
    constexpr Duration    kDay = Duration::fromHours( 24 );
    MemoryServiceDatabase database;
    const string          contentKey = uploadContent( database, kAuthor, 1 );
    SW_REQUIRE_TRUE( reportContent( database, kStranger, contentKey ) == UserContentResult::Ok );
    SW_EXPECT_EQUAL( 1, database.countRecords( UserContentStoreLogicTestAccess::getReportedExpiryTable() ) );

    ServiceTTLRule        rule = UserContentStoreLogic::makeReportedTTLRule( 90 * kDay );
    ServiceTTLRule::SweepReport swept;
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( database, rule, kNow + 89 * kDay, 100, 100, swept ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, database.countRecords( UserContentStoreLogic::getReportedTable() ) );
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( database, rule, kNow + 91 * kDay, 100, 100, swept ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 0, database.countRecords( UserContentStoreLogic::getReportedTable() ) );
    SW_EXPECT_EQUAL( 0, database.countRecords( UserContentStoreLogicTestAccess::getReportedExpiryTable() ) );
}

/** @brief [UserContentStoreLogicTest] 영구 정지된 계정의 콘텐츠는 다른 계정에게 없는 것과 같다(목록 · 받기 · 신고). 줄은 남아 자기 목록에는 보이고, 제재가 풀리면 다시 보인다 */
SW_TEST_CASE( UserContentStoreLogicTest, BannedAuthorsContentIsHiddenNotDeleted )
{
    MemoryServiceDatabase database;
    const string          hiddenKey = uploadContent( database, kAuthor, 1, kNow + Duration::fromMilliseconds( 1000 ) );
    banAccount( database, kAuthor, ServiceSanctionState::kPermanent );

    SW_EXPECT_TRUE( listPage( database, kStranger )._listContent.empty() );
    SW_EXPECT_TRUE( listPage( database, kAuthor )._listContent.size() == 1 );
    UserContentDownloadReply fetched;
    SW_EXPECT_TRUE( UserContentStoreLogic::download( database, hiddenKey, makeInput( kStranger, 0 ), fetched ).hasError( OnlineError::kNotFound ) );
    SW_EXPECT_TRUE( fetched._bytes.empty() );
    SW_EXPECT_TRUE( reportContent( database, kStranger, hiddenKey ).hasError( OnlineError::kNotFound ) );
    SW_EXPECT_EQUAL( 0, countReports( database ) );
    SW_EXPECT_EQUAL( 3, countRows( database ) );

    // 가장 최근 쪽이 통째로 숨긴 것이면 다음 쪽에서 보이는 것을 찾는다
    const string visibleKey = uploadContent( database, kStranger, 1, kNow );
    const UserContentListReply skipped = listPage( database, 44, {}, 1 );
    SW_REQUIRE_TRUE( skipped._listContent.size() == 1 );
    SW_EXPECT_EQUAL( visibleKey, skipped._listContent[0]._contentKey );

    banAccount( database, kAuthor, UnixMilliseconds{} );
    SW_EXPECT_TRUE( listPage( database, kStranger )._listContent.size() == 2 );
    SW_EXPECT_TRUE( UserContentStoreLogic::download( database, hiddenKey, makeInput( kStranger, 0 ), fetched ) == UserContentResult::Ok );
}

/** @brief [UserContentStoreLogicTest] GM 내리기는 올린 계정과 상관없이 줄 셋을 지우고 올린 계정을 알리며, 그 계정의 상한 자리가 돌아온다. 정지로 숨긴 콘텐츠도 내린다 */
SW_TEST_CASE( UserContentStoreLogicTest, TakeDownErasesAnyAuthorsContent )
{
    MemoryServiceDatabase database;
    const string          contentKey = uploadContent( database, kAuthor, 1, kNow, 1 );
    banAccount( database, kAuthor, ServiceSanctionState::kPermanent );

    AccountID          authorID = kInvalidAccountID;
    ServiceTransaction transaction;
    SW_EXPECT_TRUE( UserContentStoreLogic::stageTakeDown( database, "../usercontent_item/x", transaction, authorID ) == ServiceStoreResult::Invalid );
    SW_EXPECT_TRUE( UserContentStoreLogic::stageTakeDown( database, "voxel_island/0000000000000001/0000000000000001", transaction, authorID ) == ServiceStoreResult::NotFound );
    SW_EXPECT_TRUE( transaction.getWrites().empty() );
    SW_REQUIRE_TRUE( UserContentStoreLogic::stageTakeDown( database, contentKey, transaction, authorID ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( kAuthor, authorID );
    SW_EXPECT_EQUAL( 3, countRows( database ) ); // 커밋은 부르는 쪽이 한다
    SW_REQUIRE_TRUE( database.commit( transaction ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 0, countRows( database ) );
    SW_EXPECT_TRUE( uploadContent( database, kAuthor, 2, kNow, 1 ).empty() == false );
}

/** @brief [UserContentStoreLogicTest] 이미 올린 콘텐츠 찾기는 같은 멱등 키의 콘텐츠만 돌려주고 쓰지 않는다 */
SW_TEST_CASE( UserContentStoreLogicTest, FindUploadedMatchesTheIdempotencyKey )
{
    MemoryServiceDatabase  database;
    const string           contentKey = uploadContent( database, kAuthor, 1 );
    const uint64           hashBefore = MemoryServiceDatabaseTestAccess::computeContentHash( database );
    UserContentUploadReply reply;
    SW_EXPECT_TRUE( UserContentStoreLogic::findUploaded( database, makeInput( kAuthor, 1 ), reply ) == UserContentResult::Ok );
    SW_EXPECT_EQUAL( contentKey, reply._contentKey );
    SW_EXPECT_TRUE( UserContentStoreLogic::findUploaded( database, makeInput( kAuthor, 2 ), reply ).hasError( OnlineError::kNotFound ) );
    SW_EXPECT_TRUE( reply._contentKey.empty() );
    SW_EXPECT_EQUAL( hashBefore, MemoryServiceDatabaseTestAccess::computeContentHash( database ) );
}

/** @brief [UserContentStoreLogicTest] 올린 것이 없는 계정이 탈퇴해도 그 계정의 신고한 표식과 색인 줄은 지운다. 다른 계정의 표식은 둔다 */
SW_TEST_CASE( UserContentStoreLogicTest, DeleteAccountRemovesItsReportedMarkers )
{
    constexpr AccountID   kOther = 44;
    MemoryServiceDatabase database;
    const string          contentKey = uploadContent( database, kAuthor, 1 );
    SW_REQUIRE_TRUE( reportContent( database, kStranger, contentKey ) == UserContentResult::Ok );
    SW_REQUIRE_TRUE( reportContent( database, kOther, contentKey ) == UserContentResult::Ok );

    SW_EXPECT_TRUE( UserContentStoreLogic::deleteAccount( database, kStranger, kNow ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, database.countRecords( UserContentStoreLogic::getReportedTable() ) );
    SW_EXPECT_EQUAL( 1, database.countRecords( UserContentStoreLogicTestAccess::getReportedExpiryTable() ) );
    SW_EXPECT_EQUAL( 3, countRows( database ) );
}

/** @brief [UserContentStoreLogicTest] 탈퇴 정리는 그 계정이 올린 콘텐츠의 줄 셋을 쪽을 넘겨 모두 지우고 다른 계정의 것은 둔다. 다시 불러도 Ok 다(멱등) */
SW_TEST_CASE( UserContentStoreLogicTest, DeleteAccountRemovesOnlyItsRows )
{
    constexpr int32       kOwned = 40; // 탈퇴 정리의 한 쪽(16)을 넘긴다
    MemoryServiceDatabase database;
    for ( int32 uploadNumber = 1; uploadNumber <= kOwned; ++uploadNumber )
    {
        (void)uploadContent( database, kAuthor, static_cast<uint64>( uploadNumber ), kNow + Duration::fromMilliseconds( uploadNumber ), kOwned );
    }
    const string kept = uploadContent( database, kStranger, 1 );
    SW_EXPECT_EQUAL( ( kOwned + 1 ) * 3, countRows( database ) );

    SW_EXPECT_TRUE( UserContentStoreLogic::deleteAccount( database, kAuthor, kNow ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 3, countRows( database ) );
    const UserContentListReply remaining = listPage( database, kAuthor );
    SW_REQUIRE_TRUE( remaining._listContent.size() == 1 );
    SW_EXPECT_EQUAL( kept, remaining._listContent[0]._contentKey );
    SW_EXPECT_TRUE( UserContentStoreLogic::deleteAccount( database, kAuthor, kNow ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 3, countRows( database ) );
}

SW_TEST_FILE_END()
