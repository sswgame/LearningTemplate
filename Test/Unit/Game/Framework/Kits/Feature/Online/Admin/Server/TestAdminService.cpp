// AdminServiceTest — GM 서비스(메모리 저장소 · 가짜 포트): 호출 입구, 조회의 접속 여부 · 이름 색인, 지급의 잔액 알림, 제재의 세션 끊기(재시도는 다시 끊지 않는다),
// 점검 · 공지 · 라이브 이벤트 명령 넘기기와 완료 되받기, 첫 관리자 넣기, 종료 회수. 저장 규칙은 AdminStoreLogicTest 가 본다. 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Admin/Runtime/AdminProtocol.h"
#include "Game/Framework/Kits/Feature/Online/Admin/Server/AdminService.h"
#include "Game/Framework/Kits/Feature/Online/Admin/Server/AdminStoreLogic.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IBalanceChangedListener.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/ILiveEventControl.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IServerDirectoryControl.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IUserContentModeration.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountDirectory.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountNameIndex.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountSessionControl.h"
#include "Game/Framework/Runtime/Online/Ledger/Server/LedgerStore.h"
#include "Game/Framework/Runtime/Online/Sanction/Server/ServiceSanctionStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"
#include "Unit/Game/Framework/Kits/Feature/Online/Admin/Server/AdminTestAudit.h"
#include "Unit/Game/Framework/Runtime/Online/Ledger/OpenLedgerPolicy.h"
#include "Unit/Game/Framework/Runtime/Online/Ledger/Server/LedgerTestUtil.h"
#include "Unit/Game/Framework/Runtime/Online/Server/OnlineRuntimeFixture.h"
#include "Unit/Game/Framework/Runtime/Online/Service/Server/OnlineTestFixture.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/MemoryServiceDatabaseTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestAdminService )

using namespace sw;

namespace
{
    /** @struct AdminServiceTestAccess @brief `AdminService` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AdminServiceTestAccess
    {
        static constexpr const utf8* kUpdate = "update";
        static constexpr const utf8* kGetPendingCallCount = "getPendingCallCount";

        static void  update( AdminService& self ) { test::ReflectedMethod<void()>::call( self, kUpdate ); }
        static int32 getPendingCallCount( const AdminService& self ) { return test::ReflectedMethod<int32()>::call( self, kGetPendingCallCount ); }
    };

    constexpr AccountID        kSuper         = 6;
    constexpr AccountID        kOperator      = 7;
    constexpr AccountID        kViewer        = 8;
    constexpr AccountID        kSupport       = 10; ///< 이 아래 셋은 이름 색인이 아는 GM 계정이다(제재 대상이 될 수 있다)
    constexpr AccountID        kOtherOperator = 11;
    constexpr AccountID        kOtherSuper    = 12;
    constexpr AccountID        kPlayer        = 99;
    constexpr UnixMilliseconds kNow{ 1700000000000ll };
    constexpr Duration         kDay = Duration::fromSeconds( constant::time::kSecondsPerDay );

    using RoleLimit = test::AdminTestRoleLimit;

    /** @brief 상한이 없고 모든 자산이 이전 가능인 원장 정책입니다. 지급 상한은 AdminStoreLogicTest 가 본다. */
    const ILedgerPolicy& getOpenLedgerPolicy()
    {
        return test::OpenLedgerPolicy::get();
    }

    /** @brief 세션 끊기 호출을 셉니다. */
    class FakeSessionControl final : public IAccountSessionControl
    {
    public:
        vector<AccountID> _listRevoked{};

        void revokeAccountSessions( AccountID accountID, string_view /*reasonCode*/, UnixMilliseconds /*now*/ ) override { _listRevoked.push_back( accountID ); }
    };

    /** @brief 잔액 알림 호출을 셉니다. */
    class FakeBalanceNotification final : public IBalanceChangedListener
    {
    public:
        vector<AccountID> _listAccount{};

        void notifyBalancesChanged( AccountID accountID, const vector<LedgerBalance>& /*listBalance*/ ) override { _listAccount.push_back( accountID ); }
    };

    /** @brief kPlayer 만 접속해 있는 디렉터리입니다. */
    class FakeDirectory final : public IAccountDirectory
    {
    public:
        bool tryGetIdentity( AccountID /*accountID*/, AccountIdentity& /*outIdentity*/ ) const override { return false; }
        bool tryGetIdentityByDisplayName( string_view /*displayName*/, AccountIdentity& /*outIdentity*/ ) const override { return false; }
        bool isAccountOnline( AccountID accountID ) const override { return accountID == kPlayer; }
    };

    /** @brief "player" 와 kPlayer, 대상이 되는 GM 계정(kSuper · kSupport · kOtherOperator · kOtherSuper)만 아는 이름 색인입니다. kOperator 는 모른다. */
    class FakeNameIndex final : public IAccountNameIndex
    {
    public:
        ServiceStoreResult readIdentityByDisplayName( IServiceStoreConnection& /*connection*/, string_view displayName, AccountIdentity& outIdentity ) const override
        {
            if ( displayName != "player" )
                return ServiceStoreResult::NotFound;
            outIdentity._accountID = kPlayer;
            return ServiceStoreResult::Ok;
        }

        ServiceStoreResult readIdentity( IServiceStoreConnection& /*connection*/, AccountID accountID, AccountIdentity& outIdentity ) const override
        {
            const bool bKnown = accountID == kPlayer || accountID == kSuper || accountID == kSupport || accountID == kOtherOperator || accountID == kOtherSuper;
            if ( bKnown == false )
                return ServiceStoreResult::NotFound;
            outIdentity._accountID = accountID;
            return ServiceStoreResult::Ok;
        }
    };

    /** @brief 넘긴 명령을 적어 두고, 테스트가 정한 결과로 끝냅니다. */
    class FakeDirectoryControl final : public IServerDirectoryControl
    {
    public:
        vector<ServiceControlCompletion>  _listCompletion{};
        vector<uint64>                    _listTag{};
        ServerDirectoryMaintenanceChange  _maintenance{};
        ServerDirectoryAnnouncementChange _announcement{};
        string                            _clearedScope{};
        uint64                            _removedAnnouncementID{ 0 };

        void setMaintenance( const ServerDirectoryMaintenanceChange& change, const ServiceOperator& /*instigator*/, string_view /*memo*/, UnixMilliseconds /*now*/, uint64 requestTag ) override
        {
            _maintenance = change;
            _listTag.push_back( requestTag );
        }

        void clearMaintenance( string_view scope, const ServiceOperator& /*instigator*/, string_view /*memo*/, UnixMilliseconds /*now*/, uint64 requestTag ) override
        {
            _clearedScope = string( scope );
            _listTag.push_back( requestTag );
        }

        void postAnnouncement( const ServerDirectoryAnnouncementChange& change, const ServiceOperator& /*instigator*/, UnixMilliseconds /*now*/, uint64 requestTag ) override
        {
            _announcement = change;
            _listTag.push_back( requestTag );
        }

        void removeAnnouncement( uint64 announcementID, const ServiceOperator& /*instigator*/, UnixMilliseconds /*now*/, uint64 requestTag ) override
        {
            _removedAnnouncementID = announcementID;
            _listTag.push_back( requestTag );
        }

        void pollControlCompletions( vector<ServiceControlCompletion>& outListCompletion ) override
        {
            for ( const ServiceControlCompletion& completion : _listCompletion )
            {
                outListCompletion.push_back( completion );
            }
            _listCompletion.clear();
        }

        void finishLast( uint16 errorCode ) { _listCompletion.push_back( ServiceControlCompletion{ _listTag.back(), errorCode } ); }
    };

    /** @brief 라이브 이벤트 명령을 적어 두고, 테스트가 정한 결과로 끝냅니다. */
    class FakeLiveEventControl final : public ILiveEventControl
    {
    public:
        vector<ServiceControlCompletion> _listCompletion{};
        vector<uint64>                   _listTag{};
        vector<string>                   _listEventJSON{};
        string                           _setEventJSON{};
        string                           _removedEventID{};

        void setEventJSON( string_view definitionJSON, const ServiceOperator& /*instigator*/, string_view /*memo*/, UnixMilliseconds /*now*/, uint64 requestTag ) override
        {
            _setEventJSON = string( definitionJSON );
            _listTag.push_back( requestTag );
        }

        void removeEvent( string_view eventID, const ServiceOperator& /*instigator*/, string_view /*memo*/, UnixMilliseconds /*now*/, uint64 requestTag ) override
        {
            _removedEventID = string( eventID );
            _listTag.push_back( requestTag );
        }

        void collectEventJSON( vector<string>& outListJSON ) const override { outListJSON = _listEventJSON; }

        void pollControlCompletions( vector<ServiceControlCompletion>& outListCompletion ) override
        {
            for ( const ServiceControlCompletion& completion : _listCompletion )
            {
                outListCompletion.push_back( completion );
            }
            _listCompletion.clear();
        }

        void finishLast( uint16 errorCode ) { _listCompletion.push_back( ServiceControlCompletion{ _listTag.back(), errorCode } ); }
    };

    /** @brief 어떤 콘텐츠든 kPlayer 의 것으로 내리는 콘텐츠 키트입니다. */
    class FakeContentModeration final : public IUserContentModeration
    {
    public:
        ServiceStoreResult stageTakeDown( IServiceStoreConnection& /*connection*/, string_view /*contentKey*/, ServiceTransaction& /*inoutTransaction*/, AccountID& outAuthorID ) const override
        {
            outAuthorID = kPlayer;
            return ServiceStoreResult::Ok;
        }
    };

    struct AdminReplySink
    {
        vector<OnlineResult<AdminReply>> _listReply{};

        void onReply( const OnlineResult<AdminReply>& reply ) { _listReply.push_back( reply ); }
    };

    /** @brief 답 하나입니다. `_outcome` 이 결과이고(공통 범주면 그 오류), 업무 결과는 그 안의 `_result` 다 — 실패한 답의 `_result` 기본값(Ok)을 결과로 읽지 않게 한다. */
    struct AdminTestReply : AdminReply
    {
        AdminServiceResult _serviceResult{};
    };

    struct AdminFixture
    {
        MemoryServiceDatabase   _database;
        MemoryServiceStore      _store;
        FakeSessionControl      _sessions;
        FakeBalanceNotification _balances;
        FakeDirectory           _directory;
        FakeNameIndex           _nameIndex;
        FakeDirectoryControl    _directoryControl;
        FakeLiveEventControl    _liveControl;
        FakeContentModeration   _contentModeration;
        AdminReplySink          _sink;
        MetricRegistry          _metricRegistry;
        AdminService            _service;
        uint64                  _nextKey{ 1 };

        explicit AdminFixture( bool bPorts = true )
            : _database{}
            , _store{ &_database }
            , _sessions{}
            , _balances{}
            , _directory{}
            , _nameIndex{}
            , _directoryControl{}
            , _liveControl{}
            , _contentModeration{}
            , _sink{}
            , _metricRegistry{}
            , _service{}
        {
            SW_EXPECT_TRUE( AdminStoreLogic::seedRole( _database, kSuper, AdminRole::Super, kNow ) == AdminResult::Ok );
            SW_EXPECT_TRUE( AdminStoreLogic::seedRole( _database, kOperator, AdminRole::Operator, kNow ) == AdminResult::Ok );
            SW_EXPECT_TRUE( AdminStoreLogic::seedRole( _database, kViewer, AdminRole::Viewer, kNow ) == AdminResult::Ok );
            SW_EXPECT_TRUE( AdminStoreLogic::seedRole( _database, kSupport, AdminRole::Support, kNow ) == AdminResult::Ok );
            SW_EXPECT_TRUE( AdminStoreLogic::seedRole( _database, kOtherOperator, AdminRole::Operator, kNow ) == AdminResult::Ok );
            SW_EXPECT_TRUE( AdminStoreLogic::seedRole( _database, kOtherSuper, AdminRole::Super, kNow ) == AdminResult::Ok );
            AdminServiceDesc settings;
            settings._roleLimit = RoleLimit::make();
            if ( bPorts )
            {
                settings._pDirectory           = &_directory;
                settings._pNameIndex           = &_nameIndex;
                settings._pSessionControl      = &_sessions;
                settings._pDirectoryControl    = &_directoryControl;
                settings._pBalanceNotification = &_balances;
                settings._pLiveEventControl    = &_liveControl;
                settings._pContentModeration   = &_contentModeration;
            }
            SW_EXPECT_TRUE( _service.initialize( _store, getOpenLedgerPolicy(), settings, _metricRegistry ) );
        }

        ~AdminFixture() { _service.shutdown(); }

        void send( AccountID adminID, uint16 method, const AdminRequest& request, uint64 keyLow = 0, uint64 keyHigh = 1 )
        {
            const NetIdempotencyKey key{ keyHigh, keyLow != 0 ? keyLow : _nextKey++ };
            _service.submitCall( adminID, method, request, key, kNow, SW_DELEGATE_METHOD( AdminService::ReplyDelegate, &AdminReplySink::onReply, &_sink ) );
            while ( _store.pollCompletions() > 0 )
            {
            }
        }

        /** @brief 응답 하나를 꺼냅니다. 없으면 Ok 도 공통 범주도 아닌 `kInternal` 로 알립니다. */
        AdminTestReply take()
        {
            SW_EXPECT_EQUAL( size_t( 1 ), _sink._listReply.size() );
            AdminTestReply reply;
            reply._serviceResult = AdminServiceResult::fail( OnlineError::kInternal );
            if ( _sink._listReply.empty() == false )
            {
                const OnlineResult<AdminReply>& last = _sink._listReply.back();
                static_cast<AdminReply&>( reply )    = last._reply;
                reply._serviceResult                 = last._errorCode != OnlineError::kOk ? AdminServiceResult::fail( last._errorCode ) : AdminServiceResult{ last._reply._result };
            }
            _sink._listReply.clear();
            return reply;
        }

        AdminTestReply call( AccountID adminID, uint16 method, const AdminRequest& request, uint64 keyLow = 0, uint64 keyHigh = 1 )
        {
            send( adminID, method, request, keyLow, keyHigh );
            return take();
        }

        void update() { AdminServiceTestAccess::update( _service ); }
    };

    AdminRequest makeRequest()
    {
        AdminRequest request;
        request._memo = "ticket-1";
        return request;
    }

    AdminRequest makeSanction( ServiceSanctionType type, UnixMilliseconds until )
    {
        AdminRequest request  = makeRequest();
        request._accountID    = kPlayer;
        request._sanctionType = type;
        request._until        = until;
        return request;
    }

    int64 getGoldOf( MemoryServiceDatabase& database, AccountID accountID )
    {
        return test::LedgerTestUtil::readAccountBalance( database, accountID, "cur.gold" );
    }

    LedgerAssetAmount makeAttachment( const utf8* pAssetID, int64 amount )
    {
        LedgerAssetAmount attachment;
        attachment._assetID = LedgerAssetID::parseOrEmpty( pAssetID );
        attachment._amount  = amount;
        return attachment;
    }
} // namespace

/** @brief [AdminServiceTest] 등급 기록이 없는 계정(첫 관리자 목록이 빈 서버의 모든 계정)은 어떤 GM 명령도 쓰지 못한다 */
SW_TEST_CASE( AdminServiceTest, AccountWithoutRoleGetsNoCommand )
{
    AdminFixture fixture;
    for ( int32 index = 0; index < AdminProtocol::Table::kCount; ++index )
    {
        const uint16 method = AdminProtocol::Table::toMethodID( index );
        SW_EXPECT_TRUE( fixture.call( kPlayer, method, makeRequest() )._serviceResult.hasError( OnlineError::kForbidden ) );
    }
    SW_EXPECT_TRUE( fixture._directoryControl._listTag.empty() );
}

/** @brief [AdminServiceTest] 입구: 로그인 전은 NotSignedIn, 모르는 명령은 Forbidden, 저장소 없이 시작하면 서지 않고 Unavailable 이다 */
SW_TEST_CASE( AdminServiceTest, EntryRules )
{
    AdminFixture fixture;
    SW_EXPECT_TRUE( fixture.call( kInvalidAccountID, AdminProtocol::Table::getIDOf<AdminLookupAccountMethod>(), makeRequest() )._serviceResult.hasError( OnlineError::kUnauthenticated ) );
    SW_EXPECT_TRUE( fixture.call( kSuper, 9999, makeRequest() )._serviceResult.hasError( OnlineError::kForbidden ) );
    SW_EXPECT_EQUAL( 0, AdminServiceTestAccess::getPendingCallCount( fixture._service ) );

    AdminService   unstarted;
    AdminReplySink sink;
    unstarted.submitCall( kSuper, AdminProtocol::Table::getIDOf<AdminLookupAccountMethod>(), makeRequest(), NetIdempotencyKey{ 1, 1 }, kNow, SW_DELEGATE_METHOD( AdminService::ReplyDelegate, &AdminReplySink::onReply, &sink ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), sink._listReply.size() );
    SW_EXPECT_EQUAL( OnlineError::kUnavailable, sink._listReply[0]._errorCode );
    unstarted.shutdown();
}

/** @brief [AdminServiceTest] 조회: id 나 이름으로 찾고 접속 여부를 이 프로세스의 디렉터리로 채운다. 없는 계정과 색인 없는 이름 조회는 UnknownAccount 이다 */
SW_TEST_CASE( AdminServiceTest, LookupFillsOnlineAndUsesNameIndex )
{
    AdminFixture fixture;

    AdminRequest byName  = makeRequest();
    byName._displayName  = "player";
    AdminTestReply reply = fixture.call( kViewer, AdminProtocol::Table::getIDOf<AdminLookupAccountMethod>(), byName );
    SW_EXPECT_TRUE( reply._serviceResult == AdminResult::Ok );
    SW_EXPECT_EQUAL( kPlayer, reply._identity._accountID );
    SW_EXPECT_EQUAL( SW_TRUE, reply._bOnline );

    AdminRequest byID = makeRequest();
    byID._accountID   = kOperator;
    SW_EXPECT_TRUE( fixture.call( kViewer, AdminProtocol::Table::getIDOf<AdminLookupAccountMethod>(), byID )._serviceResult == AdminResult::UnknownAccount ); // 색인이 모르는 id 이다

    AdminRequest unknownName = makeRequest();
    unknownName._displayName = "nobody";
    SW_EXPECT_TRUE( fixture.call( kViewer, AdminProtocol::Table::getIDOf<AdminLookupAccountMethod>(), unknownName )._serviceResult == AdminResult::UnknownAccount );

    AdminFixture noPorts( false );
    SW_EXPECT_TRUE( noPorts.call( kViewer, AdminProtocol::Table::getIDOf<AdminLookupAccountMethod>(), byName )._serviceResult == AdminResult::UnknownAccount );
    AdminRequest playerID = makeRequest();
    playerID._accountID   = kPlayer;
    reply                 = noPorts.call( kViewer, AdminProtocol::Table::getIDOf<AdminLookupAccountMethod>(), playerID );
    SW_EXPECT_TRUE( reply._serviceResult == AdminResult::Ok );
    SW_EXPECT_EQUAL( SW_FALSE, reply._bOnline );
}

/** @brief [AdminServiceTest] 지급: 바뀐 잔액을 그 계정에 알린다. 같은 키의 재시도와 실패는 알리지 않는다 */
SW_TEST_CASE( AdminServiceTest, AdjustNotifiesBalanceOnce )
{
    AdminFixture fixture;
    AdminRequest request = makeRequest();
    request._accountID   = kPlayer;
    request._assetID     = sw::LedgerAssetID::parseOrEmpty( "cur.gold" );
    request._amount      = 100;

    SW_EXPECT_TRUE( fixture.call( kOperator, AdminProtocol::Table::getIDOf<AdminAdjustAssetMethod>(), request, 50 )._serviceResult == AdminResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._balances._listAccount.size() );
    SW_EXPECT_EQUAL( kPlayer, fixture._balances._listAccount[0] );

    const AdminTestReply replay = fixture.call( kOperator, AdminProtocol::Table::getIDOf<AdminAdjustAssetMethod>(), request, 50 );
    SW_EXPECT_TRUE( replay._serviceResult == AdminResult::Ok );
    SW_EXPECT_EQUAL( SW_TRUE, replay._bReplayed );
    SW_EXPECT_EQUAL( kPlayer, replay._targetAccountID ); // 다시 보낸 답도 대상 계정을 담는다 — 도구가 그 계정을 다시 읽는다
    SW_EXPECT_EQUAL( size_t( 1 ), fixture._balances._listAccount.size() );

    SW_EXPECT_TRUE( fixture.call( kViewer, AdminProtocol::Table::getIDOf<AdminAdjustAssetMethod>(), request )._serviceResult.hasError( OnlineError::kForbidden ) );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture._balances._listAccount.size() );
}

/** @brief [AdminServiceTest] 제재: 정지가 새로 걸리면 세션을 끊고, 재시도 · 채팅 금지 · 해제는 끊지 않는다 */
SW_TEST_CASE( AdminServiceTest, SuspendRevokesSessionsOnce )
{
    AdminFixture       fixture;
    const AdminRequest suspend = makeSanction( ServiceSanctionType::Suspend, kNow + Duration::fromMilliseconds( 1000 ) );
    SW_EXPECT_TRUE( fixture.call( kOperator, AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>(), suspend, 60 )._serviceResult == AdminResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._sessions._listRevoked.size() );
    SW_EXPECT_EQUAL( kPlayer, fixture._sessions._listRevoked[0] );

    SW_EXPECT_TRUE( fixture.call( kOperator, AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>(), suspend, 60 )._serviceResult == AdminResult::Ok );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture._sessions._listRevoked.size() );

    SW_EXPECT_TRUE( fixture.call( kOperator, AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>(), makeSanction( ServiceSanctionType::ChatMute, kNow + Duration::fromMilliseconds( 1000 ) ) )._serviceResult == AdminResult::Ok );
    SW_EXPECT_TRUE( fixture.call( kOperator, AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>(), makeSanction( ServiceSanctionType::Suspend, UnixMilliseconds{ 0 } ) )._serviceResult == AdminResult::Ok );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture._sessions._listRevoked.size() );
}

/** @brief [AdminServiceTest] 영구 정지: 요청의 시각이 이미 지났어도 영구로 저장되므로 세션을 끊는다 */
SW_TEST_CASE( AdminServiceTest, BanRevokesEvenWithPastTime )
{
    AdminFixture fixture;
    SW_EXPECT_TRUE( fixture.call( kOperator, AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>(), makeSanction( ServiceSanctionType::Ban, UnixMilliseconds{ 1 } ) )._serviceResult.hasError( OnlineError::kForbidden ) ); // 영구 정지는 Super 몫이다
    SW_EXPECT_TRUE( fixture._sessions._listRevoked.empty() );

    const AdminTestReply reply = fixture.call( kSuper, AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>(), makeSanction( ServiceSanctionType::Ban, UnixMilliseconds{ 1 } ) );
    SW_EXPECT_TRUE( reply._serviceResult == AdminResult::Ok );
    SW_EXPECT_TRUE( reply._sanction._arrUntilByType[ServiceSanctionType::Ban] == ServiceSanctionState::kPermanent );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture._sessions._listRevoked.size() );
}

/** @brief [AdminServiceTest] 매칭 제한: Operator 는 상한 안에서 주고 넘으면 거절, Support 는 못 준다. Super 의 긴 제한은 Operator 가 풀거나 줄이지 못하고, 세션은 끊지 않는다 */
SW_TEST_CASE( AdminServiceTest, MatchBanFollowsRoleCap )
{
    AdminFixture           fixture;
    const UnixMilliseconds withinCap = kNow + kDay;
    const UnixMilliseconds overCap   = kNow + kDay + Duration::fromMilliseconds( 1 );

    SW_EXPECT_TRUE( fixture.call( kSupport, AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>(), makeSanction( ServiceSanctionType::MatchBan, withinCap ) )._serviceResult.hasError( OnlineError::kForbidden ) );
    SW_EXPECT_TRUE( fixture.call( kOperator, AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>(), makeSanction( ServiceSanctionType::MatchBan, overCap ) )._serviceResult.hasError( OnlineError::kForbidden ) );
    SW_EXPECT_TRUE( fixture.call( kOperator, AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>(), makeSanction( ServiceSanctionType::MatchBan, withinCap ) )._serviceResult == AdminResult::Ok );
    SW_EXPECT_TRUE( fixture.call( kSuper, AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>(), makeSanction( ServiceSanctionType::MatchBan, overCap ) )._serviceResult == AdminResult::Ok );
    SW_EXPECT_TRUE( fixture.call( kOperator, AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>(), makeSanction( ServiceSanctionType::MatchBan, UnixMilliseconds{ 0 } ) )._serviceResult.hasError( OnlineError::kForbidden ) );
    SW_EXPECT_TRUE( fixture._sessions._listRevoked.empty() );
}

/** @brief [AdminServiceTest] 점검 · 공지 명령: 등급을 확인한 뒤 넘기고, 응답은 넘긴 키트의 완료가 온 뒤에 간다. 값과 결과가 그대로 전해진다 */
SW_TEST_CASE( AdminServiceTest, DirectoryCommandsForwardAndFinishOnCompletion )
{
    AdminFixture fixture;

    AdminRequest maintenance = makeRequest();
    maintenance._scope       = "game";
    maintenance._messageKey  = "maint.key";
    maintenance._start       = kNow;
    maintenance._end         = kNow + Duration::fromMilliseconds( 10 );
    maintenance._listAccountID.push_back( kPlayer );

    SW_EXPECT_TRUE( fixture.call( kViewer, AdminProtocol::Table::getIDOf<AdminSetMaintenanceMethod>(), maintenance )._serviceResult.hasError( OnlineError::kForbidden ) );
    SW_EXPECT_TRUE( fixture._directoryControl._listTag.empty() );

    fixture.send( kOperator, AdminProtocol::Table::getIDOf<AdminSetMaintenanceMethod>(), maintenance );
    SW_EXPECT_TRUE( fixture._sink._listReply.empty() ); // 아직 끝나지 않았다
    SW_EXPECT_EQUAL( 1, AdminServiceTestAccess::getPendingCallCount( fixture._service ) );
    SW_EXPECT_EQUAL( string( "game" ), fixture._directoryControl._maintenance._scope );
    SW_EXPECT_EQUAL( string( "maint.key" ), fixture._directoryControl._maintenance._messageKey );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._directoryControl._maintenance._listAllowedAccount.size() );
    fixture._directoryControl.finishLast( OnlineError::kOk );
    fixture.update();
    SW_EXPECT_TRUE( fixture.take()._serviceResult == AdminResult::Ok );

    AdminRequest announcement    = makeRequest();
    announcement._announcementID = 5;
    announcement._body           = "hello";
    announcement._priority       = 3;
    announcement._bLiteralText   = SW_TRUE;
    fixture.send( kOperator, AdminProtocol::Table::getIDOf<AdminPostAnnouncementMethod>(), announcement );
    SW_EXPECT_EQUAL( string( "hello" ), fixture._directoryControl._announcement._text );
    SW_EXPECT_EQUAL( 3, fixture._directoryControl._announcement._priority );
    SW_EXPECT_EQUAL( SW_TRUE, fixture._directoryControl._announcement._bLiteralText );
    fixture._directoryControl.finishLast( OnlineError::kInvalidRequest );
    fixture.update();
    SW_EXPECT_TRUE( fixture.take()._serviceResult.hasError( OnlineError::kInvalidRequest ) );

    fixture.send( kOperator, AdminProtocol::Table::getIDOf<AdminRemoveAnnouncementMethod>(), announcement );
    SW_EXPECT_EQUAL( uint64( 5 ), fixture._directoryControl._removedAnnouncementID );
    fixture._directoryControl.finishLast( OnlineError::kNotFound );
    fixture.update();
    SW_EXPECT_TRUE( fixture.take()._serviceResult.hasError( OnlineError::kNotFound ) );

    fixture.send( kOperator, AdminProtocol::Table::getIDOf<AdminClearMaintenanceMethod>(), maintenance );
    SW_EXPECT_EQUAL( string( "game" ), fixture._directoryControl._clearedScope );
    fixture._directoryControl.finishLast( OnlineError::kUnavailable );
    fixture.update();
    SW_EXPECT_TRUE( fixture.take()._serviceResult.hasError( OnlineError::kUnavailable ) );

    fixture.send( kOperator, AdminProtocol::Table::getIDOf<AdminClearMaintenanceMethod>(), maintenance );
    fixture._directoryControl.finishLast( OnlineError::kForbidden ); // 쓰는 일 안의 등급 가드가 거절했다(그사이 강등)
    fixture.update();
    SW_EXPECT_TRUE( fixture.take()._serviceResult.hasError( OnlineError::kForbidden ) );
}

/** @brief [AdminServiceTest] 라이브 이벤트 명령: 목록은 바로 답하되 너무 큰 정의는 뺀다. 바꾸기는 넘기고 완료에서 답한다 */
SW_TEST_CASE( AdminServiceTest, LiveEventCommandsForward )
{
    AdminFixture fixture;
    fixture._liveControl._listEventJSON.push_back( "{\"id\":\"a\"}" );
    fixture._liveControl._listEventJSON.push_back( string( static_cast<size_t>( AdminProtocol::kMaxEventJSONSize ) + 1, 'x' ) );
    SW_EXPECT_LOG( "Admin.LiveEventTooLarge" );
    const AdminTestReply listed = fixture.call( kViewer, AdminProtocol::Table::getIDOf<AdminListLiveEventsMethod>(), makeRequest() );
    SW_EXPECT_TRUE( listed._serviceResult == AdminResult::Ok );
    SW_EXPECT_EQUAL( size_t( 1 ), listed._listLiveEvent.size() );
    SW_EXPECT_TRUE( listed._nextCursor.empty() );

    // 응답 상한을 넘는 정의는 잘라 버리지 않고 다음 쪽이 싣는다
    fixture._liveControl._listEventJSON.assign( static_cast<size_t>( AdminProtocol::kMaxLiveEventCount ) + 1, "{\"id\":\"a\"}" );
    const AdminTestReply firstPage = fixture.call( kViewer, AdminProtocol::Table::getIDOf<AdminListLiveEventsMethod>(), makeRequest() );
    SW_EXPECT_EQUAL( static_cast<size_t>( AdminProtocol::kMaxLiveEventCount ), firstPage._listLiveEvent.size() );
    AdminRequest nextRequest = makeRequest();
    nextRequest._cursor      = firstPage._nextCursor;
    const AdminTestReply lastPage = fixture.call( kViewer, AdminProtocol::Table::getIDOf<AdminListLiveEventsMethod>(), nextRequest );
    SW_EXPECT_EQUAL( size_t( 1 ), lastPage._listLiveEvent.size() );
    SW_EXPECT_TRUE( lastPage._nextCursor.empty() );
    nextRequest._cursor = "-1";
    SW_EXPECT_TRUE( fixture.call( kViewer, AdminProtocol::Table::getIDOf<AdminListLiveEventsMethod>(), nextRequest )._serviceResult.hasError( OnlineError::kInvalidRequest ) );

    AdminRequest setRequest = makeRequest();
    setRequest._eventJSON   = "{\"id\":\"b\"}";
    fixture.send( kOperator, AdminProtocol::Table::getIDOf<AdminSetLiveEventMethod>(), setRequest );
    SW_EXPECT_TRUE( fixture._sink._listReply.empty() );
    SW_EXPECT_EQUAL( setRequest._eventJSON, fixture._liveControl._setEventJSON );
    fixture._liveControl.finishLast( OnlineError::kInvalidRequest );
    fixture.update();
    SW_EXPECT_TRUE( fixture.take()._serviceResult.hasError( OnlineError::kInvalidRequest ) );

    AdminRequest removal = makeRequest();
    removal._eventID     = "b";
    fixture.send( kOperator, AdminProtocol::Table::getIDOf<AdminRemoveLiveEventMethod>(), removal );
    SW_EXPECT_EQUAL( string( "b" ), fixture._liveControl._removedEventID );
    fixture._liveControl.finishLast( OnlineError::kNotFound );
    fixture.update();
    SW_EXPECT_TRUE( fixture.take()._serviceResult.hasError( OnlineError::kNotFound ) );
}

/** @brief [AdminServiceTest] 콘텐츠 내리기는 서비스에 건 콘텐츠 키트로 간다 */
SW_TEST_CASE( AdminServiceTest, TakeDownContentReachesTheContentKit )
{
    AdminFixture fixture;
    AdminRequest takeDown = makeRequest();
    takeDown._contentKey  = "voxel_island/1/2";
    SW_EXPECT_TRUE( fixture.call( kOperator, AdminProtocol::Table::getIDOf<AdminTakeDownContentMethod>(), takeDown )._serviceResult == AdminResult::Ok );
    SW_EXPECT_TRUE( fixture.call( kSupport, AdminProtocol::Table::getIDOf<AdminTakeDownContentMethod>(), takeDown )._serviceResult.hasError( OnlineError::kForbidden ) );
}

/** @brief [AdminServiceTest] 넘길 키트가 없으면 등급이 맞아도 Unavailable 이고 기다리는 호출이 남지 않는다 */
SW_TEST_CASE( AdminServiceTest, ForwardWithoutKitIsUnavailable )
{
    AdminFixture fixture( false );

    AdminRequest maintenance = makeRequest();
    maintenance._scope       = "game";
    SW_EXPECT_TRUE( fixture.call( kOperator, AdminProtocol::Table::getIDOf<AdminSetMaintenanceMethod>(), maintenance )._serviceResult.hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_TRUE( fixture.call( kViewer, AdminProtocol::Table::getIDOf<AdminListLiveEventsMethod>(), makeRequest() )._serviceResult.hasError( OnlineError::kUnavailable ) );

    AdminRequest removal = makeRequest();
    removal._eventID     = "b";
    SW_EXPECT_TRUE( fixture.call( kOperator, AdminProtocol::Table::getIDOf<AdminRemoveLiveEventMethod>(), removal )._serviceResult.hasError( OnlineError::kUnavailable ) );

    AdminRequest takeDown = makeRequest();
    takeDown._contentKey  = "voxel_island/1/2";
    SW_EXPECT_TRUE( fixture.call( kOperator, AdminProtocol::Table::getIDOf<AdminTakeDownContentMethod>(), takeDown )._serviceResult.hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_EQUAL( 0, AdminServiceTestAccess::getPendingCallCount( fixture._service ) );
}

/** @brief [AdminServiceTest] 모르는 호출의 완료는 경고만 남기고 지나간다 */
SW_TEST_CASE( AdminServiceTest, UnknownForwardedCompletionWarns )
{
    SW_EXPECT_LOG( "ServiceServerCallTable.UnknownCall" );
    AdminFixture fixture;
    fixture._directoryControl._listCompletion.push_back( ServiceControlCompletion{ 12345, OnlineError::kOk } );
    fixture.update();
    SW_EXPECT_TRUE( fixture._sink._listReply.empty() );
}

/** @brief [AdminServiceTest] 첫 관리자: 레코드가 없을 때만 넣고, 잘못된 값은 맡기지 않으며, 저장소 실패는 오류로 남긴다 */
SW_TEST_CASE( AdminServiceTest, SeedRoleOnlyWhenAbsent )
{
    SW_EXPECT_LOG( "AdminService.AdminServiceCouldNotSeed" );
    AdminFixture fixture;

    const UnixMilliseconds now{ kNow };
    fixture._service.seedRole( kPlayer, AdminRole::Viewer, now );
    fixture._service.seedRole( kPlayer, AdminRole::Super, now );
    fixture._service.seedRole( kPlayer + 1, AdminRole::None, now );
    fixture._service.seedRole( kInvalidAccountID, AdminRole::Super, now );
    while ( fixture._store.pollCompletions() > 0 )
    {
    }
    AdminRole role    = AdminRole::None;
    uint64    version = 0;
    SW_REQUIRE_TRUE( AdminStoreLogic::readRole( fixture._database, kPlayer, role, version ) == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( role == AdminRole::Viewer );
    SW_REQUIRE_TRUE( AdminStoreLogic::readRole( fixture._database, kPlayer + 1, role, version ) == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( role == AdminRole::None );

    MemoryServiceDatabaseTestAccess::armFault( fixture._database, ServiceStoreFault::RejectCommit );
    fixture._service.seedRole( kPlayer + 2, AdminRole::Viewer, now );
    while ( fixture._store.pollCompletions() > 0 )
    {
    }
}

/** @brief [AdminServiceTest] 종료: 넘긴 명령의 완료를 회수해 응답한 뒤 끝난다 */
SW_TEST_CASE( AdminServiceTest, ShutdownDrainsForwardedCalls )
{
    AdminFixture fixture;

    AdminRequest maintenance = makeRequest();
    maintenance._scope       = "game";
    fixture.send( kOperator, AdminProtocol::Table::getIDOf<AdminSetMaintenanceMethod>(), maintenance );
    SW_REQUIRE_EQUAL( 1, AdminServiceTestAccess::getPendingCallCount( fixture._service ) );
    fixture._directoryControl.finishLast( OnlineError::kOk );
    fixture._service.shutdown();
    SW_EXPECT_TRUE( fixture.take()._serviceResult == AdminResult::Ok );
    SW_EXPECT_EQUAL( 0, AdminServiceTestAccess::getPendingCallCount( fixture._service ) );
}

/** @brief [AdminServiceTest] 다시 시도할 공통 범주(버전 충돌 · 일시 장애)는 요청 층이 기억하지 않아 같은 멱등 키의 지급 재시도가 서비스에 다시 닿고, 끝난 결과는 기억한다 */
SW_TEST_CASE( AdminServiceTest, RetryableReplyReachesTheServiceAgain )
{
    test::ReplyRetentionFixture<AdminProtocol, AdminReply> fixture;
    AdminReply                                             finished;
    finished._result = AdminResult::Ok;
    fixture.expectFailureReachesService( AdminProtocol::Table::getIDOf<AdminAdjustAssetMethod>(), OnlineError::kBusy, finished );
    fixture.expectFailureReachesService( AdminProtocol::Table::getIDOf<AdminAdjustAssetMethod>(), OnlineError::kUnavailable, finished );
}

/** @brief [AdminServiceTest] 등급마다 기한 있는 제재의 길이에 상한이 있다 — Operator 의 31 일 정지는 Forbidden(영구 정지를 대신하지 못한다), 30 일은 된다, Super 는 상한이 없다(감사 O-16) */
SW_TEST_CASE( AdminServiceTest, SanctionLengthIsCappedByRole )
{
    AdminFixture fixture;
    SW_EXPECT_TRUE( fixture.call( kOperator, AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>(), makeSanction( ServiceSanctionType::Suspend, kNow + RoleLimit::kOperatorMaxSanction + kDay ) )._serviceResult.hasError( OnlineError::kForbidden ) );
    SW_EXPECT_TRUE( fixture.call( kOperator, AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>(), makeSanction( ServiceSanctionType::Suspend, UnixMilliseconds{ std::numeric_limits<int64>::max() } ) )._serviceResult.hasError( OnlineError::kForbidden ) );
    SW_EXPECT_TRUE( fixture.call( kOperator, AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>(), makeSanction( ServiceSanctionType::Suspend, kNow + RoleLimit::kOperatorMaxSanction ) )._serviceResult == AdminResult::Ok );
    SW_EXPECT_TRUE( fixture.call( kSuper, AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>(), makeSanction( ServiceSanctionType::Suspend, kNow + 3650 * kDay ) )._serviceResult == AdminResult::Ok );
}

/** @brief [AdminServiceTest] 없는 계정을 대상으로 한 정지는 UnknownAccount 다 — 오타 계정이 Ok 로 끝나지 않는다 */
SW_TEST_CASE( AdminServiceTest, SanctionOnUnknownAccountIsRefused )
{
    AdminFixture fixture;
    AdminRequest request = makeSanction( ServiceSanctionType::Suspend, kNow + kDay );
    request._accountID   = kPlayer + 1;
    SW_EXPECT_TRUE( fixture.call( kOperator, AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>(), request )._serviceResult == AdminResult::UnknownAccount );
}

/** @brief [AdminServiceTest] GM 키트는 원장 정책(경제 키트)을 필수로 받는다 — 경제 키트 없는 설정은 기동 오류다. 정책 없이 서면 GM 지급이 카탈로그 상한을 넘긴다 */
SW_TEST_CASE( AdminServiceTest, AdminKitWithoutEconomyKitStopsStartup )
{
    const string failure = test::OnlineRuntimeFixture::describeStartupFailure( R"({ "admin": {} })", kNow );
    SW_EXPECT_TRUE( failure.find( "needs economy" ) != string::npos );
}

/** @brief [AdminServiceTest] 등급별 제재 상한이 없으면 서비스가 서지 않는다(폴백 없음) */
SW_TEST_CASE( AdminServiceTest, InitializeNeedsSanctionLimits )
{
    SW_EXPECT_LOG( "AdminService.AdminServiceNeedsSanctionLimit" );
    MemoryServiceDatabase database;
    MemoryServiceStore    store{ &database };
    MetricRegistry        metricRegistry;
    AdminService          service;
    SW_EXPECT_FALSE( service.initialize( store, getOpenLedgerPolicy(), AdminServiceDesc{}, metricRegistry ) );

    AdminServiceDesc sanctionOnly; // 제재 길이만 있고 지급 상한이 없으면 서지 않는다
    sanctionOnly._roleLimit                   = RoleLimit::make();
    sanctionOnly._roleLimit._operatorMaxGrant = 0;
    sanctionOnly._roleLimit._superMaxGrant    = 0;
    SW_EXPECT_FALSE( service.initialize( store, getOpenLedgerPolicy(), sanctionOnly, metricRegistry ) );
}

/**
 * @brief [AdminServiceTest] 관리자 위계: 대상의 GM 등급이 같거나 높으면 제재를 거절한다(Forbidden, 거절 감사 줄, 제재 · 세션 그대로). 낮은 등급과 플레이어는 된다
 * @details 변이: 대상 등급을 보지 않던 때는 Operator 가 Super 와 다른 Operator 를 정지시켰다.
 */
SW_TEST_CASE( AdminServiceTest, SanctionNeedsAHigherRoleThanTheTarget )
{
    AdminFixture           fixture;
    const UnixMilliseconds until = kNow + kDay;
    for ( const AccountID target : { kSuper, kOtherOperator } )
    {
        AdminRequest request = makeSanction( ServiceSanctionType::Suspend, until );
        request._accountID   = target;
        SW_EXPECT_TRUE( fixture.call( kOperator, AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>(), request )._serviceResult.hasError( OnlineError::kForbidden ) );
        ServiceSanctionState state;
        SW_REQUIRE_TRUE( ServiceSanctionStore::readState( fixture._database, target, state ) == ServiceStoreResult::Ok );
        SW_EXPECT_TRUE( state._arrUntilByType[ServiceSanctionType::Suspend] == UnixMilliseconds{} );
    }
    SW_EXPECT_EQUAL( 2, test::AdminTestAudit::countDenied( fixture._database, kOperator ) );
    AdminRequest superOnSuper = makeSanction( ServiceSanctionType::Ban, until );
    superOnSuper._accountID   = kOtherSuper;
    SW_EXPECT_TRUE( fixture.call( kSuper, AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>(), superOnSuper )._serviceResult.hasError( OnlineError::kForbidden ) );
    SW_EXPECT_EQUAL( 1, test::AdminTestAudit::countDenied( fixture._database, kSuper ) );
    SW_EXPECT_TRUE( fixture._sessions._listRevoked.empty() );

    AdminRequest onSupport = makeSanction( ServiceSanctionType::Suspend, until );
    onSupport._accountID   = kSupport;
    SW_EXPECT_TRUE( fixture.call( kOperator, AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>(), onSupport )._serviceResult == AdminResult::Ok );
    SW_EXPECT_TRUE( fixture.call( kOperator, AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>(), makeSanction( ServiceSanctionType::Suspend, until ) )._serviceResult == AdminResult::Ok );
    AdminRequest superOnOperator = makeSanction( ServiceSanctionType::Suspend, until );
    superOnOperator._accountID   = kOtherOperator;
    SW_EXPECT_TRUE( fixture.call( kSuper, AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>(), superOnOperator )._serviceResult == AdminResult::Ok );
    SW_EXPECT_EQUAL( size_t( 3 ), fixture._sessions._listRevoked.size() );
}

/**
 * @brief [AdminServiceTest] 지급 상한: 등급의 상한을 넘는 지급은 Forbidden 이고 잔액은 그대로이며 거절 감사 줄이 남는다. 상한까지는 되고, Super 상한이 더 크며, 회수는 상한을 보지 않는다
 * @details 변이: 상한이 없던 때는 Operator 가 명령 하나로 원하는 만큼 찍어 냈다.
 */
SW_TEST_CASE( AdminServiceTest, GrantIsCappedByRole )
{
    AdminFixture fixture;
    AdminRequest grant = makeRequest();
    grant._accountID   = kPlayer;
    grant._assetID     = LedgerAssetID::parseOrEmpty( "cur.gold" );
    grant._amount      = RoleLimit::kOperatorMaxGrant + 1;
    SW_EXPECT_TRUE( fixture.call( kOperator, AdminProtocol::Table::getIDOf<AdminAdjustAssetMethod>(), grant )._serviceResult.hasError( OnlineError::kForbidden ) );
    SW_EXPECT_EQUAL( int64( 0 ), getGoldOf( fixture._database, kPlayer ) );
    SW_EXPECT_EQUAL( 1, test::AdminTestAudit::countDenied( fixture._database, kOperator ) );
    SW_EXPECT_TRUE( fixture._balances._listAccount.empty() );

    grant._amount = RoleLimit::kOperatorMaxGrant;
    SW_EXPECT_TRUE( fixture.call( kOperator, AdminProtocol::Table::getIDOf<AdminAdjustAssetMethod>(), grant )._serviceResult == AdminResult::Ok );
    grant._amount = RoleLimit::kOperatorMaxGrant + 1;
    SW_EXPECT_TRUE( fixture.call( kSuper, AdminProtocol::Table::getIDOf<AdminAdjustAssetMethod>(), grant )._serviceResult == AdminResult::Ok );
    grant._amount = RoleLimit::kSuperMaxGrant + 1;
    SW_EXPECT_TRUE( fixture.call( kSuper, AdminProtocol::Table::getIDOf<AdminAdjustAssetMethod>(), grant )._serviceResult.hasError( OnlineError::kForbidden ) );
    SW_EXPECT_EQUAL( 2 * RoleLimit::kOperatorMaxGrant + 1, getGoldOf( fixture._database, kPlayer ) );

    grant._amount = -( RoleLimit::kOperatorMaxGrant + 1 );
    SW_EXPECT_TRUE( fixture.call( kOperator, AdminProtocol::Table::getIDOf<AdminAdjustAssetMethod>(), grant )._serviceResult == AdminResult::Ok );
    SW_EXPECT_EQUAL( RoleLimit::kOperatorMaxGrant, getGoldOf( fixture._database, kPlayer ) );
}

/**
 * @brief [AdminServiceTest] 관리자 위계: 대상의 GM 등급이 같거나 높으면 회수를 거절한다(Forbidden, 거절 감사 줄, 잔액 그대로). 지급과 낮은 등급 · 플레이어의 회수는 된다
 * @details 변이: 회수가 대상 등급을 보지 않던 때는 Operator 가 Super 와 다른 Operator 의 재화를 비웠다.
 */
SW_TEST_CASE( AdminServiceTest, RevokeNeedsAHigherRoleThanTheTarget )
{
    AdminFixture fixture;
    AdminRequest adjust = makeRequest();
    adjust._assetID     = LedgerAssetID::parseOrEmpty( "cur.gold" );
    for ( const AccountID target : { kSuper, kOtherSuper, kOtherOperator, kSupport, kPlayer } )
    {
        adjust._accountID = target;
        adjust._amount    = 10;
        SW_REQUIRE_TRUE( fixture.call( kOperator, AdminProtocol::Table::getIDOf<AdminAdjustAssetMethod>(), adjust )._serviceResult == AdminResult::Ok ); // 지급은 대상 등급을 보지 않는다
    }

    adjust._amount = -10;
    for ( const AccountID target : { kSuper, kOtherOperator } )
    {
        adjust._accountID = target;
        SW_EXPECT_TRUE( fixture.call( kOperator, AdminProtocol::Table::getIDOf<AdminAdjustAssetMethod>(), adjust )._serviceResult.hasError( OnlineError::kForbidden ) );
        SW_EXPECT_EQUAL( int64( 10 ), getGoldOf( fixture._database, target ) );
    }
    SW_EXPECT_EQUAL( 2, test::AdminTestAudit::countDenied( fixture._database, kOperator ) );
    adjust._accountID = kOtherSuper;
    SW_EXPECT_TRUE( fixture.call( kSuper, AdminProtocol::Table::getIDOf<AdminAdjustAssetMethod>(), adjust )._serviceResult.hasError( OnlineError::kForbidden ) );
    SW_EXPECT_EQUAL( int64( 10 ), getGoldOf( fixture._database, kOtherSuper ) );
    SW_EXPECT_EQUAL( 1, test::AdminTestAudit::countDenied( fixture._database, kSuper ) );

    for ( const AccountID target : { kSupport, kPlayer } )
    {
        adjust._accountID = target;
        SW_EXPECT_TRUE( fixture.call( kOperator, AdminProtocol::Table::getIDOf<AdminAdjustAssetMethod>(), adjust )._serviceResult == AdminResult::Ok );
        SW_EXPECT_EQUAL( int64( 0 ), getGoldOf( fixture._database, target ) );
    }
    adjust._accountID = kOtherOperator;
    SW_EXPECT_TRUE( fixture.call( kSuper, AdminProtocol::Table::getIDOf<AdminAdjustAssetMethod>(), adjust )._serviceResult == AdminResult::Ok );
    SW_EXPECT_EQUAL( int64( 0 ), getGoldOf( fixture._database, kOtherOperator ) );
    SW_EXPECT_EQUAL( 2, test::AdminTestAudit::countDenied( fixture._database, kOperator ) );
}

/**
 * @brief [AdminServiceTest] GM 우편 첨부 상한: 같은 자산의 첨부를 더해 본다(둘로 나눠도 Forbidden), 다른 자산은 따로이고, 일괄 우편도 받는 사람마다 같은 상한이다
 * @details 변이: 첨부마다 따로 보면 상한 바로 아래 첨부 8 개로 상한의 8 배를 보낸다.
 */
SW_TEST_CASE( AdminServiceTest, MailAttachmentsAreCappedPerAsset )
{
    AdminFixture fixture;
    const int64  half = RoleLimit::kOperatorMaxGrant / 2 + 1;
    AdminRequest mail = makeRequest();
    mail._accountID   = kPlayer;
    mail._listAttachment.push_back( makeAttachment( "cur.gold", half ) );
    mail._listAttachment.push_back( makeAttachment( "cur.gold", half ) );
    SW_EXPECT_TRUE( fixture.call( kOperator, AdminProtocol::Table::getIDOf<AdminSendMailMethod>(), mail )._serviceResult.hasError( OnlineError::kForbidden ) );
    SW_EXPECT_EQUAL( 1, test::AdminTestAudit::countDenied( fixture._database, kOperator ) );
    SW_EXPECT_TRUE( fixture.call( kSuper, AdminProtocol::Table::getIDOf<AdminSendMailMethod>(), mail )._serviceResult == AdminResult::Ok );

    mail._listAttachment[1] = makeAttachment( "cur.gem", half );
    SW_EXPECT_TRUE( fixture.call( kOperator, AdminProtocol::Table::getIDOf<AdminSendMailMethod>(), mail )._serviceResult == AdminResult::Ok );

    AdminRequest bulk = makeRequest();
    bulk._batchID     = 7;
    bulk._listAccountID.push_back( kPlayer );
    bulk._listAttachment.push_back( makeAttachment( "cur.gold", RoleLimit::kSuperMaxGrant + 1 ) );
    SW_EXPECT_TRUE( fixture.call( kSuper, AdminProtocol::Table::getIDOf<AdminBulkMailMethod>(), bulk )._serviceResult.hasError( OnlineError::kForbidden ) );
    bulk._listAttachment[0]._amount = RoleLimit::kSuperMaxGrant;
    SW_EXPECT_TRUE( fixture.call( kSuper, AdminProtocol::Table::getIDOf<AdminBulkMailMethod>(), bulk )._serviceResult == AdminResult::Ok );
}

/**
 * @brief [AdminServiceTest] 장비 우편은 보낼 수 있고, 첨부의 장비를 모두 더해 등급의 장비 상한을 넘으면 Forbidden 이다
 * @details 상한 안이어도 받을 때의 원장 다리 수를 넘는 우편 · 일괄 우편 · 캠페인은 만들 때 InvalidRequest 다 — 받을 때마다 거절돼 영영 못 받는 우편이 남지 않는다.
 */
SW_TEST_CASE( AdminServiceTest, EquipmentMailIsCappedAndClaimable )
{
    AdminFixture fixture;
    AdminRequest mail = makeRequest();
    mail._accountID   = kPlayer;
    mail._batchID     = 9;
    mail._listAccountID.push_back( kPlayer );
    mail._start = kNow;
    mail._end   = kNow + kDay;
    mail._listAttachment.push_back( makeAttachment( test::OpenLedgerPolicy::kInstanceOnlyAsset, RoleLimit::kSuperMaxEquipment ) );
    for ( const uint16 method : { AdminProtocol::Table::getIDOf<AdminSendMailMethod>(), AdminProtocol::Table::getIDOf<AdminBulkMailMethod>(), AdminProtocol::Table::getIDOf<AdminCreateCampaignMethod>() } )
    {
        SW_EXPECT_TRUE( fixture.call( kSuper, method, mail )._serviceResult == AdminResult::Ok );
    }
    mail._batchID = 10;
    mail._listAttachment.push_back( makeAttachment( "cur.gold", 10 ) ); // 장비 다리만으로 원장 상한이 찬다
    for ( const uint16 method : { AdminProtocol::Table::getIDOf<AdminSendMailMethod>(), AdminProtocol::Table::getIDOf<AdminBulkMailMethod>(), AdminProtocol::Table::getIDOf<AdminCreateCampaignMethod>() } )
    {
        SW_EXPECT_TRUE( fixture.call( kSuper, method, mail )._serviceResult.hasError( OnlineError::kInvalidRequest ) );
    }
    mail._listAttachment[1] = makeAttachment( test::OpenLedgerPolicy::kInstanceOnlyAsset, 1 );
    SW_EXPECT_TRUE( fixture.call( kSuper, AdminProtocol::Table::getIDOf<AdminSendMailMethod>(), mail )._serviceResult.hasError( OnlineError::kForbidden ) );
    mail._listAttachment[0]._amount = RoleLimit::kOperatorMaxEquipment;
    SW_EXPECT_TRUE( fixture.call( kOperator, AdminProtocol::Table::getIDOf<AdminSendMailMethod>(), mail )._serviceResult.hasError( OnlineError::kForbidden ) ); // 둘로 나눠도 합으로 본다
}

/**
 * @brief [AdminServiceTest] GM 우편 키는 멱등 키의 낮은 절반만 쓴다: 같은 키의 재전송은 같은 답이고, 낮은 절반만 같은 다른 명령은 우편 하나로 합쳐지지 않고 InvalidRequest 다
 * @details 변이: 합침을 거절하지 않으면 두 번째 우편이 Ok 로 답하고 보내지지 않는다.
 */
SW_TEST_CASE( AdminServiceTest, MailKeySharedLowHalfIsRejected )
{
    AdminFixture fixture;
    AdminRequest mail = makeRequest();
    mail._accountID   = kPlayer;
    SW_EXPECT_TRUE( fixture.call( kSuper, AdminProtocol::Table::getIDOf<AdminSendMailMethod>(), mail, 5, 1 )._serviceResult == AdminResult::Ok );
    SW_EXPECT_TRUE( fixture.call( kSuper, AdminProtocol::Table::getIDOf<AdminSendMailMethod>(), mail, 5, 1 )._serviceResult == AdminResult::Ok ); // 같은 키 — 멱등 기록의 답이다
    SW_EXPECT_TRUE( fixture.call( kSuper, AdminProtocol::Table::getIDOf<AdminSendMailMethod>(), mail, 5, 2 )._serviceResult.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.call( kSuper, AdminProtocol::Table::getIDOf<AdminSendMailMethod>(), mail, 6, 2 )._serviceResult == AdminResult::Ok );
}

/** @brief [AdminServiceTest] 제재 길이 상한을 넘는 거절도 거절 감사 줄을 남긴다(등급 거절은 모두 감사에 남는다) */
SW_TEST_CASE( AdminServiceTest, SanctionLengthRefusalIsAudited )
{
    AdminFixture fixture;
    SW_EXPECT_TRUE( fixture.call( kOperator, AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>(), makeSanction( ServiceSanctionType::Suspend, kNow + RoleLimit::kOperatorMaxSanction + kDay ) )._serviceResult.hasError( OnlineError::kForbidden ) );
    SW_EXPECT_EQUAL( 1, test::AdminTestAudit::countDenied( fixture._database, kOperator ) );
}

/**
 * @brief [AdminServiceTest] 첨부 있는 우편 · 일괄 우편은 보내는 운영자 자기 계정에 가지 못한다(Forbidden, 거절 감사 줄). 첨부 없는 자기 우편과 자기를 뺀 일괄 우편은 된다
 * @details 변이: 자기 지급을 보지 않던 때는 Super 가 자기에게 상한까지의 재화를 우편으로 보냈다.
 */
SW_TEST_CASE( AdminServiceTest, MailWithAttachmentsCannotTargetTheSender )
{
    AdminFixture fixture;
    AdminRequest mail = makeRequest();
    mail._accountID   = kSuper;
    mail._listAttachment.push_back( makeAttachment( "cur.gold", 10 ) );
    SW_EXPECT_TRUE( fixture.call( kSuper, AdminProtocol::Table::getIDOf<AdminSendMailMethod>(), mail )._serviceResult.hasError( OnlineError::kForbidden ) );
    SW_EXPECT_EQUAL( 1, test::AdminTestAudit::countDenied( fixture._database, kSuper ) );

    AdminRequest bulk = makeRequest();
    bulk._batchID     = 8;
    bulk._listAccountID.push_back( kPlayer );
    bulk._listAccountID.push_back( kSuper );
    bulk._listAttachment.push_back( makeAttachment( "cur.gold", 10 ) );
    SW_EXPECT_TRUE( fixture.call( kSuper, AdminProtocol::Table::getIDOf<AdminBulkMailMethod>(), bulk )._serviceResult.hasError( OnlineError::kForbidden ) );
    SW_EXPECT_EQUAL( 2, test::AdminTestAudit::countDenied( fixture._database, kSuper ) );

    mail._listAttachment.clear();
    SW_EXPECT_TRUE( fixture.call( kSuper, AdminProtocol::Table::getIDOf<AdminSendMailMethod>(), mail )._serviceResult == AdminResult::Ok ); // 재화를 만들지 않는 알림은 된다
    bulk._listAccountID.pop_back();
    SW_EXPECT_TRUE( fixture.call( kSuper, AdminProtocol::Table::getIDOf<AdminBulkMailMethod>(), bulk )._serviceResult == AdminResult::Ok );
    SW_EXPECT_EQUAL( 2, test::AdminTestAudit::countDenied( fixture._database, kSuper ) );
}

/** @brief [AdminServiceTest] 이의 신청 횟수는 제재마다 센다 — 걸린 제재를 늘리면 남고, 풀었다가 새로 걸면 0 부터다 */
SW_TEST_CASE( AdminServiceTest, AppealCountResetsOnlyForANewSanction )
{
    AdminFixture fixture;
    SW_REQUIRE_TRUE( fixture.call( kOperator, AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>(), makeSanction( ServiceSanctionType::Suspend, kNow + kDay ) )._serviceResult == AdminResult::Ok );

    ServiceSanctionState state;
    SW_REQUIRE_TRUE( ServiceSanctionStore::readState( fixture._database, kPlayer, state ) == ServiceStoreResult::Ok );
    state._arrAppealCount[ServiceSanctionType::Suspend] = 2;
    ServiceTransaction transaction;
    ServiceSanctionStore::stageWrite( transaction, kPlayer, state );
    SW_REQUIRE_TRUE( fixture._database.commit( transaction ) == ServiceStoreResult::Ok );

    const AdminTestReply extended = fixture.call( kOperator, AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>(), makeSanction( ServiceSanctionType::Suspend, kNow + 2 * kDay ) );
    SW_EXPECT_EQUAL( 2, extended._sanction._arrAppealCount[ServiceSanctionType::Suspend] );
    SW_REQUIRE_TRUE( fixture.call( kOperator, AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>(), makeSanction( ServiceSanctionType::Suspend, UnixMilliseconds{ 0 } ) )._serviceResult == AdminResult::Ok );
    const AdminTestReply again = fixture.call( kOperator, AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>(), makeSanction( ServiceSanctionType::Suspend, kNow + kDay ) );
    SW_EXPECT_EQUAL( 0, again._sanction._arrAppealCount[ServiceSanctionType::Suspend] );
}

/** @brief [AdminServiceTest] 계정 잔액 · 분개 순변화의 자산 종류 수에는 상한이 없다 — 콘텐츠의 자산이 정한다 */
SW_TEST_CASE( AdminServiceTest, BalancesPastTheOldCapRoundTrip )
{
    AdminReply reply;
    reply._listBalance.assign( 1500, LedgerBalance{ LedgerAssetID::parseOrEmpty( "item.wood" ), 3 } );
    reply._listJournal.emplace_back()._listChange = reply._listBalance;
    test::NetBodyTestUtil::expectPayloadRoundTrips( reply );
}

SW_TEST_FILE_END()
