#include "pch.h"

#include "Core/Time/TimePointFwd.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include "Game/Framework/Kits/Feature/Online/Admin/Editor/Model/AdminClient.h"
#include "Game/Framework/Kits/Feature/Online/Admin/Editor/Model/AdminToolSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestAdminToolSubsystem )

// AdminToolSubsystemTest — GM 도구 패널의 상태: 명령 뒤 새로 고침이 어느 계정을 읽는지, 결과 칸과 상태 줄이 누구의 답인지, 기간 검사, 연결 없는 실제 제공자, 로그인 넘기기(에디터 케이스).
// 정적 멤버(입력 칸 해석 · 표 칸의 글 · 기간 계산)도 여기서 본다.

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct AdminToolSubsystemTestAccess @brief `AdminToolSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AdminToolSubsystemTestAccess
    {
        static constexpr const utf8* kUseFake = "useFake";
        static constexpr const utf8* kUseServerClient = "useServerClient";
        static constexpr const utf8* kTryMakeEnd = "tryMakeEnd";
        static constexpr const utf8* kGetMethodName = "getMethodName";

        static void        useFake( AdminToolSubsystem& self ) { test::ReflectedMethod<void()>::call( self, kUseFake ); }
        static void        useServerClient( AdminToolSubsystem& self, AdminClient* pClient ) { test::ReflectedMethod<void( AdminClient* )>::call( self, kUseServerClient, pClient ); }
        static bool        tryMakeEnd( UnixMilliseconds now, int64 durationSeconds, UnixMilliseconds& outEnd ) { return test::ReflectedMethod<bool( UnixMilliseconds, int64, UnixMilliseconds& )>::callStatic<AdminToolSubsystem>( kTryMakeEnd, now, durationSeconds, outEnd ); }
        static string_view getMethodName( uint16 method ) { return test::ReflectedMethod<string_view( uint16 )>::callStatic<AdminToolSubsystem>( kGetMethodName, method ); }
    };

    struct AdminToolSubsystemTestUtil
    {
        static constexpr AccountID kPlayer = FakeAdminProvider::kSeedPlayerID;
        static constexpr AccountID kOther  = FakeAdminProvider::kSeedOtherID;

        static constexpr const utf8* kSessionField = "_session"; ///< `AdminToolSubsystem` 의 `PROPERTY( NoSave )` 칸

        static const AdminToolSubsystem::Session& getSession( const AdminToolSubsystem& session ) { return test::ReflectedFieldRead::readReference<AdminToolSubsystem::Session>( session, kSessionField ); }
        static AdminToolSubsystem::Session&       editSession( AdminToolSubsystem& session ) { return test::ReflectedFieldRead::edit<AdminToolSubsystem::Session>( session, kSessionField ); }

        /** @brief 응답을 받은 명령의 수입니다. */
        static int32 getCompletedCount( const AdminToolSubsystem& session ) { return getSession( session )._completedCount; }
        /** @brief 보냈는데 아직 응답이 없는 명령의 수입니다. */
        static int32 getPendingCount( const AdminToolSubsystem& session ) { return getSession( session )._pendingCount; }

        /** @brief 지금 보이는 계정입니다. */
        static AccountID getLookupAccountID( const AdminToolSubsystem& session ) { return getSession( session )._lookupAccountID; }
        /** @brief 마지막으로 답을 받은(또는 보내지 않고 거절한) 명령의 번호입니다. */
        static uint16 getLastMethod( const AdminToolSubsystem& session ) { return getSession( session )._lastMethod; }

        static int64 findLookupGold( const AdminToolSubsystem& session )
        {
            for ( const LedgerBalance& balance : session.getLookup()._listBalance )
            {
                if ( balance._assetID.getText() == "cur.gold" )
                    return balance._amount;
            }
            return 0;
        }
    };
} // namespace

SW_TEST_CASE( AdminToolSubsystemTest, StartsOnTheInMemoryProviderWithNoResults )
{
    AdminToolSubsystem session;
    SW_EXPECT_FALSE( session.getProvider().isLive() );
    SW_EXPECT_FALSE( session.hasLookup() );
    SW_EXPECT_EQUAL( 0, AdminToolSubsystemTestUtil::getPendingCount( session ) );
    SW_EXPECT_EQUAL( 0, AdminToolSubsystemTestUtil::getCompletedCount( session ) );
    SW_EXPECT_TRUE( session.getConnection().canOpen() );
    SW_EXPECT_TRUE( session.getAuditRows().empty() );
}

/** @brief 새 편집기로 되돌리면 되돌리기 미리 보기와 그 조건도 버린다 — 남으면 다음 단계의 적용이 앞 단계의 분개를 되돌린다. */
SW_TEST_CASE( AdminToolSubsystemTest, ResetToFreshEditorDropsTheRollbackPreview )
{
    AdminToolSubsystem session;
    session.requestRollbackPreview( AdminToolSubsystemTestUtil::kPlayer, "cur.gold", 60 ); // 메모리 제공자는 답을 주지 않아도 조건은 남는다
    AdminToolSubsystemTestUtil::editSession( session )._rollback._listRollback.push_back( AdminRollbackLine{} );

    session.resetToFreshEditor();

    SW_EXPECT_TRUE( session.getRollback()._listRollback.empty() );
    SW_EXPECT_EQUAL( AccountID( kInvalidAccountID ), AdminToolSubsystemTestUtil::getSession( session )._rollbackRequest._accountID );
}

SW_TEST_CASE( AdminToolSubsystemTest, FailedLookupKeepsTheShownAccount )
{
    AdminToolSubsystem session;
    session.requestLookup( AdminToolSubsystemTestUtil::kPlayer );
    SW_REQUIRE_TRUE( session.hasLookup() );
    SW_EXPECT_EQUAL( AccountID( AdminToolSubsystemTestUtil::kPlayer ), AdminToolSubsystemTestUtil::getLookupAccountID( session ) );
    SW_EXPECT_EQUAL( string( "LookupAccount: Ok" ), session.getStatusLine() );

    session.requestLookup( 0x999 );
    SW_EXPECT_TRUE( session.getLastResult() == AdminResult::UnknownAccount );
    SW_EXPECT_EQUAL( AccountID( AdminToolSubsystemTestUtil::kPlayer ), AdminToolSubsystemTestUtil::getLookupAccountID( session ) );
    SW_EXPECT_EQUAL( string( "LookupAccount: UnknownAccount" ), session.getStatusLine() );
}

/**
 * @brief 지급 뒤의 결과 칸과 상태 줄은 지급의 답이다.
 * @details 결함: 새로 고침 조회가 같은 길로 답해 상태 줄이 언제나 "LookupAccount: Ok" 였고 마지막 명령 번호도 조회의 것이었다. GM 이 명령의 결과를 볼 수 없었다.
 */
SW_TEST_CASE( AdminToolSubsystemTest, RefreshDoesNotOverwriteTheCommandsResult )
{
    AdminToolSubsystem session;
    session.requestLookup( AdminToolSubsystemTestUtil::kPlayer );
    session.requestAdjust( AdminToolSubsystemTestUtil::kPlayer, "cur.gold", 50, false, "ticket" );
    SW_EXPECT_TRUE( session.getLastResult() == AdminResult::Ok );
    SW_EXPECT_EQUAL( AdminProtocol::Table::getIDOf<AdminAdjustAssetMethod>(), AdminToolSubsystemTestUtil::getLastMethod( session ) );
    SW_EXPECT_EQUAL( string( "AdjustAsset: Ok" ), session.getStatusLine() );
    SW_EXPECT_EQUAL( int64( 150 ), AdminToolSubsystemTestUtil::findLookupGold( session ) ); // 새로 고침은 돌았다
    SW_EXPECT_EQUAL( 3, AdminToolSubsystemTestUtil::getCompletedCount( session ) );
    SW_EXPECT_EQUAL( 0, AdminToolSubsystemTestUtil::getPendingCount( session ) );
}

/**
 * @brief 새로 고침은 명령의 대상을 읽는다.
 * @details 결함: 보이던 계정을 다시 읽어, 다른 계정에 지급하면 화면에 그 결과가 나오지 않았고 조회 전의 지급은 아무것도 읽지 않았다.
 */
SW_TEST_CASE( AdminToolSubsystemTest, RefreshReadsTheAccountActedOn )
{
    AdminToolSubsystem session;
    session.requestAdjust( AdminToolSubsystemTestUtil::kPlayer, "cur.gold", 1, false, "ticket" ); // 조회 전
    SW_REQUIRE_TRUE( session.hasLookup() );
    SW_EXPECT_EQUAL( AccountID( AdminToolSubsystemTestUtil::kPlayer ), AdminToolSubsystemTestUtil::getLookupAccountID( session ) );

    session.requestAdjust( AdminToolSubsystemTestUtil::kOther, "cur.gold", 7, false, "ticket" );
    SW_EXPECT_EQUAL( AccountID( AdminToolSubsystemTestUtil::kOther ), AdminToolSubsystemTestUtil::getLookupAccountID( session ) );
    SW_EXPECT_EQUAL( int64( 7 ), AdminToolSubsystemTestUtil::findLookupGold( session ) );

    session.requestSanction( AdminToolSubsystemTestUtil::kPlayer, ServiceSanctionType::ChatMute, 600, "gm.notice", "ticket" );
    SW_EXPECT_EQUAL( AccountID( AdminToolSubsystemTestUtil::kPlayer ), AdminToolSubsystemTestUtil::getLookupAccountID( session ) );
    SW_EXPECT_TRUE( session.getLookup()._sanction._arrUntilByType[ServiceSanctionType::ChatMute] != UnixMilliseconds{} );
}

/** @brief 메모리 제공자도 서버처럼 답에 대상 계정을 담는다. */
SW_TEST_CASE( AdminToolSubsystemTest, RepliesCarryTheTargetAccount )
{
    AdminToolSubsystem session;
    session.requestLookup( AdminToolSubsystemTestUtil::kOther );
    SW_EXPECT_EQUAL( AccountID( AdminToolSubsystemTestUtil::kOther ), session.getLookup()._targetAccountID );
}

SW_TEST_CASE( AdminToolSubsystemTest, FailedCommandDoesNotRefresh )
{
    AdminToolSubsystem session;
    session.requestLookup( AdminToolSubsystemTestUtil::kPlayer );
    const int32 completedBefore = AdminToolSubsystemTestUtil::getCompletedCount( session );
    session.requestAdjust( AdminToolSubsystemTestUtil::kOther, "cur.gold", 1, false, "" ); // 메모 없음
    SW_EXPECT_TRUE( session.getLastResult().hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_EQUAL( completedBefore + 1, AdminToolSubsystemTestUtil::getCompletedCount( session ) );
    SW_EXPECT_EQUAL( AccountID( AdminToolSubsystemTestUtil::kPlayer ), AdminToolSubsystemTestUtil::getLookupAccountID( session ) );
}

/**
 * @brief 음수 기간은 보내지 않는다.
 * @details 결함: 음수 기간이 0 과 같은 뜻이 되어 제재를 거는 명령이 해제로, 점검 · 공지는 "끝날 때까지" 로 나갔다. 큰 기간은 넘쳐 음수 시각이 되었다.
 */
SW_TEST_CASE( AdminToolSubsystemTest, BadDurationsAreRefusedBeforeSending )
{
    AdminToolSubsystem session;
    session.requestSanction( AdminToolSubsystemTestUtil::kPlayer, ServiceSanctionType::ChatMute, 600, "gm.notice", "ticket" );
    const UnixMilliseconds until = session.getLookup()._sanction._arrUntilByType[ServiceSanctionType::ChatMute];
    SW_REQUIRE_TRUE( until != UnixMilliseconds{} );
    const int32 completedBefore = AdminToolSubsystemTestUtil::getCompletedCount( session );

    session.requestSanction( AdminToolSubsystemTestUtil::kPlayer, ServiceSanctionType::ChatMute, -1, "gm.notice", "ticket" );
    SW_EXPECT_TRUE( session.getLastResult().hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_EQUAL( AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>(), AdminToolSubsystemTestUtil::getLastMethod( session ) );
    session.requestSanction( AdminToolSubsystemTestUtil::kPlayer, ServiceSanctionType::ChatMute, std::numeric_limits<int64>::max(), "gm.notice", "ticket" );
    SW_EXPECT_TRUE( session.getLastResult().hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_EQUAL( completedBefore, AdminToolSubsystemTestUtil::getCompletedCount( session ) ); // 제공자에 닿지 않았다
    SW_EXPECT_EQUAL( 0, AdminToolSubsystemTestUtil::getPendingCount( session ) );
    SW_EXPECT_TRUE( until == session.getLookup()._sanction._arrUntilByType[ServiceSanctionType::ChatMute] );

    session.requestSetMaintenance( "all", "maintenance.default", -5, "ticket" );
    SW_EXPECT_EQUAL( AdminProtocol::Table::getIDOf<AdminSetMaintenanceMethod>(), AdminToolSubsystemTestUtil::getLastMethod( session ) );
    SW_EXPECT_TRUE( session.getLastResult().hasError( OnlineError::kInvalidRequest ) );
    session.requestPostAnnouncement( 1, "text", 0, -5, "ticket" );
    SW_EXPECT_EQUAL( AdminProtocol::Table::getIDOf<AdminPostAnnouncementMethod>(), AdminToolSubsystemTestUtil::getLastMethod( session ) );
    SW_EXPECT_TRUE( session.getLastResult().hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_EQUAL( completedBefore, AdminToolSubsystemTestUtil::getCompletedCount( session ) );
}

SW_TEST_CASE( AdminToolSubsystemTest, ZeroDurationLiftsASanction )
{
    AdminToolSubsystem session;
    session.requestSanction( AdminToolSubsystemTestUtil::kPlayer, ServiceSanctionType::ChatMute, 600, "gm.notice", "ticket" );
    session.requestSanction( AdminToolSubsystemTestUtil::kPlayer, ServiceSanctionType::ChatMute, 0, "gm.notice", "ticket" );
    SW_EXPECT_TRUE( session.getLastResult() == AdminResult::Ok );
    SW_EXPECT_TRUE( session.getLookup()._sanction._arrUntilByType[ServiceSanctionType::ChatMute] == UnixMilliseconds{} );
}

/** @brief 메모리 제공자는 범위 제재를 거절한다. 받으면 범위 요청이 전체 제재로 걸린다. */
SW_TEST_CASE( AdminToolSubsystemTest, ScopedSanctionNeverBecomesGlobal )
{
    AdminToolSubsystem session;
    session.requestScopedSanction( AdminToolSubsystemTestUtil::kPlayer, "channel.1", ServiceScopedSanctionType::ChatMute, 600, "gm.notice", "ticket" );
    SW_EXPECT_TRUE( session.getLastResult().hasError( OnlineError::kUnavailable ) );
    session.requestLookup( AdminToolSubsystemTestUtil::kPlayer );
    SW_EXPECT_TRUE( session.getLookup()._sanction._arrUntilByType[ServiceSanctionType::ChatMute] == UnixMilliseconds{} );
}

SW_TEST_CASE( AdminToolSubsystemTest, AuditRowsComeFromTheLastListing )
{
    AdminToolSubsystem session;
    session.requestAdjust( AdminToolSubsystemTestUtil::kPlayer, "cur.gold", 1, false, "ticket" );
    session.requestAdjust( AdminToolSubsystemTestUtil::kOther, "cur.gold", 1, false, "ticket" );
    session.requestAudit( "" );
    SW_EXPECT_EQUAL( size_t( 2 ), session.getAuditRows().size() );
    SW_EXPECT_EQUAL( string( "ListAudit: Ok" ), session.getStatusLine() );
    session.requestAudit( "acct.0000000000000101/" );
    SW_EXPECT_EQUAL( size_t( 1 ), session.getAuditRows().size() );
}

/** @brief 메모리 제공자가 못 하는 명령은 결과만 바꾼다 — 새로 고침을 부르지 않고 앞의 조회를 지우지 않는다(공지 뒤의 쓸데없는 조회가 결함이었다). */
SW_TEST_CASE( AdminToolSubsystemTest, ServerOnlyCommandsReportUnavailable )
{
    AdminToolSubsystem session;
    session.requestLookup( AdminToolSubsystemTestUtil::kPlayer );
    session.requestPostAnnouncement( 1, "text", 0, 60, "ticket" );
    SW_EXPECT_TRUE( session.getLastResult().hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_EQUAL( string( "PostAnnouncement: Unavailable (5)" ), session.getStatusLine() );
    session.requestReports( true );
    SW_EXPECT_TRUE( session.getReports().empty() );
    session.requestLiveEvents();
    SW_EXPECT_TRUE( session.getLiveEvents().empty() );
    SW_EXPECT_TRUE( session.hasLookup() );
}

/** @brief 클라이언트 없는 실제 제공자는 곧바로 Unavailable 이고 보낸 수가 남지 않는다. 메모리 제공자로 되돌릴 수 있다. */
SW_TEST_CASE( AdminToolSubsystemTest, LiveProviderWithoutClientAnswersUnavailable )
{
    AdminToolSubsystem session;
    AdminToolSubsystemTestAccess::useServerClient( session, nullptr );
    SW_EXPECT_TRUE( session.getProvider().isLive() );
    session.requestLookup( AdminToolSubsystemTestUtil::kPlayer );
    SW_EXPECT_TRUE( session.getLastResult().hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_EQUAL( 0, AdminToolSubsystemTestUtil::getPendingCount( session ) );
    SW_EXPECT_TRUE( session.getStatusLine().find( "Unavailable" ) != string::npos ); // 오류 코드를 보인다

    AdminToolSubsystemTestAccess::useFake( session );
    session.requestLookup( AdminToolSubsystemTestUtil::kPlayer );
    SW_EXPECT_TRUE( session.getLastResult() == AdminResult::Ok );
}

/**
 * @brief 주소가 틀린 연결은 실패로 끝나고 메모리 제공자로 돌아오며, 다시 걸 수 있다.
 * @details 결함: 패널이 Failed 를 연결된 것으로 보아 Connect 단추가 사라졌다(`AdminToolConnection::canOpen`). 네트워크를 쓰지 않는 길이다(포트 없는 주소).
 */
SW_TEST_CASE( AdminToolSubsystemTest, FailedConnectionCanBeRetried )
{
    AdminToolSubsystem   session;
    const expected<void> failed1 = session.connectWithLogin( "nohost", "editor", "gm", "pw" );
    SW_REQUIRE_FALSE( failed1.has_value() );
    StringBuilder<constant::buffer::kMax512> error1Builder;
    error1Builder.appendFormat( "%#", failed1.error() );
    const sw::string error1( error1Builder.view() );
    SW_EXPECT_TRUE( error1.empty() == false );
    SW_EXPECT_TRUE( session.getConnection().getState() == AsyncLoadState::Failed );
    SW_EXPECT_TRUE( session.getConnection().canOpen() );
    SW_EXPECT_FALSE( session.getProvider().isLive() );
    SW_EXPECT_EQUAL( SW_LOCKEYFORMAT( "EdPlugin", "AdminConnectFailed", TextArgumentList().addText( "reason", error1 ) ), session.getStatusLine() );
    SW_EXPECT_NULL( session.getConnection().findAdminClient() );

    session.disconnectServer();
    SW_EXPECT_TRUE( session.getConnection().getState() == AsyncLoadState::Idle );
    SW_EXPECT_TRUE( session.getConnection().canOpen() );
}

/** @brief 이름 · 비밀번호가 비면 연결 단계까지 가지 않는다(로그인 없는 연결 길이 없다). 둘 다 있으면 로그인 도우미가 받고 연결 단계에서 진다. */
SW_TEST_CASE( AdminToolSubsystemTest, LoginNeedsCredentials )
{
    AdminToolSubsystem session;
    SW_EXPECT_FALSE( session.connectWithLogin( "nohost", "editor", "", "pw" ) );
    SW_EXPECT_FALSE( session.connectWithLogin( "nohost", "editor", "gm", "" ) );
    SW_EXPECT_TRUE( session.getConnection().getState() == AsyncLoadState::Idle );
    SW_EXPECT_EQUAL( SW_LOCKEYFORMAT( "EdPlugin", "AdminConnectFailed", TextArgumentList().addText( "reason", SW_LOCKEY( "EdPlugin", "AdminLoginNeedsCredentials" ) ) ), session.getStatusLine() );

    SW_EXPECT_FALSE( session.connectWithLogin( "nohost", "editor", "gm", "pw" ) ); // 로그인 도우미는 받고 연결 단계(포트 없는 주소)에서 진다
    SW_EXPECT_TRUE( session.getConnection().getState() == AsyncLoadState::Failed );
    SW_EXPECT_TRUE( session.getConnection().getLogin().getState() == RunState::Idle );
}

SW_TEST_CASE( AdminToolSubsystemTest, AccountIDsParseAsHex )
{
    AccountID accountID = kInvalidAccountID;
    SW_REQUIRE_TRUE( AdminToolSubsystem::parseAccountID( "100", accountID ) );
    SW_EXPECT_EQUAL( AccountID( 0x100 ), accountID );
    SW_REQUIRE_TRUE( AdminToolSubsystem::parseAccountID( "  FFff  ", accountID ) ); // 붙여 넣은 공백은 값이 아니다
    SW_EXPECT_EQUAL( AccountID( 0xFFFF ), accountID );
    SW_REQUIRE_TRUE( AdminToolSubsystem::parseAccountID( AdminToolSubsystem::formatAccountID( 0xDEADBEEFull ), accountID ) ); // 표에 보인 글을 그대로 칸에 넣을 수 있다
    SW_EXPECT_EQUAL( AccountID( 0xDEADBEEFull ), accountID );
}

SW_TEST_CASE( AdminToolSubsystemTest, BadAccountTextIsRefusedAndKeepsTheOutput )
{
    AccountID accountID = 7;
    SW_EXPECT_FALSE( AdminToolSubsystem::parseAccountID( "", accountID ) );
    SW_EXPECT_FALSE( AdminToolSubsystem::parseAccountID( "   ", accountID ) );
    SW_EXPECT_FALSE( AdminToolSubsystem::parseAccountID( "xyz", accountID ) );
    SW_EXPECT_FALSE( AdminToolSubsystem::parseAccountID( "12 34", accountID ) );
    SW_EXPECT_FALSE( AdminToolSubsystem::parseAccountID( "-1", accountID ) );
    SW_EXPECT_FALSE( AdminToolSubsystem::parseAccountID( "0", accountID ) );                 // 0 은 계정이 아니다
    SW_EXPECT_FALSE( AdminToolSubsystem::parseAccountID( "1FFFFFFFFFFFFFFFF", accountID ) ); // 64 비트를 넘는다
    SW_EXPECT_EQUAL( AccountID( 7 ), accountID );
}

SW_TEST_CASE( AdminToolSubsystemTest, AccountIDsFormatAsFixedWidthHex )
{
    SW_EXPECT_EQUAL( string( "0000000000000100" ), AdminToolSubsystem::formatAccountID( 0x100 ) ); // 감사 주체(`acct.<16진>/`)와 같은 모양이다
}

SW_TEST_CASE( AdminToolSubsystemTest, BalanceShowsDebt )
{
    LedgerBalance balance;
    balance._amount = 150;
    SW_EXPECT_EQUAL( string( "150" ), AdminToolSubsystem::formatBalance( balance ) );
    balance._amount = -5;
    SW_EXPECT_EQUAL( string( "-5 (debt)" ), AdminToolSubsystem::formatBalance( balance ) );
}

/**
 * @brief 시각 칸은 두 자리로 채운 UTC 다.
 * @details 결함: 채움이 없어 09:05:07 이 "9:5:7" 로 보여 줄을 견주기 어려웠고, 1970 앞의 값(서버가 준 값)이면 음수 칸이 나왔다.
 */
SW_TEST_CASE( AdminToolSubsystemTest, ClockIsZeroPaddedUTC )
{
    SW_EXPECT_EQUAL( string( "00:00:00" ), AdminToolSubsystem::formatClock( UnixMilliseconds{ 0 } ) );
    SW_EXPECT_EQUAL( string( "09:05:07" ), AdminToolSubsystem::formatClock( UnixMilliseconds{ ( 9 * 3600 + 5 * 60 + 7 ) * 1000ll } ) );
    SW_EXPECT_EQUAL( string( "23:59:59" ), AdminToolSubsystem::formatClock( UnixMilliseconds{ ( 3 * 86400 - 1 ) * 1000ll + 999 } ) );
    SW_EXPECT_EQUAL( string( "23:59:59" ), AdminToolSubsystem::formatClock( UnixMilliseconds{ -1000 } ) );
}

SW_TEST_CASE( AdminToolSubsystemTest, SanctionStates )
{
    constexpr UnixMilliseconds kNow{ 1000000 };
    SW_EXPECT_EQUAL( string( "none" ), AdminToolSubsystem::formatSanction( UnixMilliseconds{}, kNow ) );
    SW_EXPECT_EQUAL( string( "permanent" ), AdminToolSubsystem::formatSanction( ServiceSanctionState::kPermanent, kNow ) );
    SW_EXPECT_EQUAL( string( "expired" ), AdminToolSubsystem::formatSanction( kNow - Duration::fromMilliseconds( 1 ), kNow ) );
    SW_EXPECT_EQUAL( string( "expired" ), AdminToolSubsystem::formatSanction( kNow + Duration::fromMilliseconds( 999 ), kNow ) ); // 1 초가 안 남으면 끝난 것으로 보인다
    SW_EXPECT_EQUAL( string( "60 s left" ), AdminToolSubsystem::formatSanction( kNow + Duration::fromMilliseconds( 60000 ), kNow ) );
}

/** @brief 결함: 칸의 음수를 그대로 보내 Grant 가 회수하고 Revoke 가 지급했다(`-INT64_MIN` 은 정의되지 않은 동작이었다). */
SW_TEST_CASE( AdminToolSubsystemTest, AdjustFieldTakesAPositiveMagnitude )
{
    SW_EXPECT_TRUE( AdminToolSubsystem::isAdjustAmountValid( 1 ) );
    SW_EXPECT_FALSE( AdminToolSubsystem::isAdjustAmountValid( 0 ) );
    SW_EXPECT_FALSE( AdminToolSubsystem::isAdjustAmountValid( -1 ) );
    SW_EXPECT_FALSE( AdminToolSubsystem::isAdjustAmountValid( std::numeric_limits<int64>::min() ) );
    SW_EXPECT_TRUE( AdminToolSubsystem::isSanctionDurationValid( 1 ) );
    SW_EXPECT_FALSE( AdminToolSubsystem::isSanctionDurationValid( 0 ) ); // 0 은 해제다 — 거는 단추로 보내지 않는다
    SW_EXPECT_FALSE( AdminToolSubsystem::isSanctionDurationValid( -1 ) );
}

/** @brief 결함: 음수 기간은 0 과 같은 뜻(해제 · 끝날 때까지)이 되었고, 큰 기간은 넘쳐 음수 시각이 되었다. */
SW_TEST_CASE( AdminToolSubsystemTest, EndTimeRefusesNegativeAndOverflow )
{
    constexpr UnixMilliseconds kNow{ 5000 };
    UnixMilliseconds           end{ -1 };
    SW_REQUIRE_TRUE( AdminToolSubsystemTestAccess::tryMakeEnd( kNow, 0, end ) );
    SW_EXPECT_EQUAL( int64( 0 ), end.count() ); // 끝 없음
    SW_REQUIRE_TRUE( AdminToolSubsystemTestAccess::tryMakeEnd( kNow, 60, end ) );
    SW_EXPECT_EQUAL( int64( 65000 ), end.count() );

    end = UnixMilliseconds{ 123 };
    SW_EXPECT_FALSE( AdminToolSubsystemTestAccess::tryMakeEnd( kNow, -1, end ) );
    SW_EXPECT_FALSE( AdminToolSubsystemTestAccess::tryMakeEnd( kNow, std::numeric_limits<int64>::min(), end ) );
    SW_EXPECT_FALSE( AdminToolSubsystemTestAccess::tryMakeEnd( kNow, std::numeric_limits<int64>::max(), end ) );
    SW_EXPECT_FALSE( AdminToolSubsystemTestAccess::tryMakeEnd( kNow, std::numeric_limits<int64>::max() / 1000, end ) ); // 곱은 맞아도 더하면 넘친다
    SW_EXPECT_EQUAL( int64( 123 ), end.count() );
    const int64 maxSeconds = ( std::numeric_limits<int64>::max() - 5000 ) / 1000;
    SW_EXPECT_TRUE( AdminToolSubsystemTestAccess::tryMakeEnd( kNow, maxSeconds, end ) ); // 경계는 들어간다
}

SW_TEST_CASE( AdminToolSubsystemTest, MethodNames )
{
    SW_EXPECT_EQUAL( string( "LookupAccount" ), string( AdminToolSubsystemTestAccess::getMethodName( AdminProtocol::Table::getIDOf<AdminLookupAccountMethod>() ) ) ); // 시나리오가 로그 줄로 센다(`admin_tool.scenario.xml`)
    SW_EXPECT_EQUAL( string( "AdjustAsset" ), string( AdminToolSubsystemTestAccess::getMethodName( AdminProtocol::Table::getIDOf<AdminAdjustAssetMethod>() ) ) );
    SW_EXPECT_EQUAL( string( "SetSanction" ), string( AdminToolSubsystemTestAccess::getMethodName( AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>() ) ) );
    SW_EXPECT_EQUAL( string( "ListAudit" ), string( AdminToolSubsystemTestAccess::getMethodName( AdminProtocol::Table::getIDOf<AdminListAuditMethod>() ) ) );
    SW_EXPECT_EQUAL( string( "ResolveReport" ), string( AdminToolSubsystemTestAccess::getMethodName( AdminProtocol::Table::getIDOf<AdminResolveReportMethod>() ) ) ); // 이름은 메서드 열거자 그대로다
    SW_EXPECT_EQUAL( string( "PostAnnouncement" ), string( AdminToolSubsystemTestAccess::getMethodName( AdminProtocol::Table::getIDOf<AdminPostAnnouncementMethod>() ) ) );
    SW_EXPECT_EQUAL( string( "SendMail" ), string( AdminToolSubsystemTestAccess::getMethodName( AdminProtocol::Table::getIDOf<AdminSendMailMethod>() ) ) );
    SW_EXPECT_EQUAL( string( "TakeDownContent" ), string( AdminToolSubsystemTestAccess::getMethodName( AdminProtocol::Table::getIDOf<AdminTakeDownContentMethod>() ) ) );
    SW_EXPECT_EQUAL( string( "Unknown" ), string( AdminToolSubsystemTestAccess::getMethodName( 0 ) ) );
}

SW_TEST_FILE_END()
