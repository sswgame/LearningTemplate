// AccountServiceTest — 계정 바인딩(패킷 → 로그인 서비스 → 응답 · 연결 묶기): 깨진 몸 · 모르는 메서드 · 로그인 안 한 요청, 한 연결에 계정 하나(겹쳐 보낸 로그인 포함), 중복 로그인으로 밀어내기,
// 끊김 뒤 재접속 · 위조 토큰, 운영 끊기와 사유 코드, 다른 서버의 끊기 알림, 공통 오류의 상세 몸(시도 제한 · 빌드). 진짜 `LoginLogic`(메모리 저장소, 가짜 암호)와 진짜 `AccountClient` 를
// 루프백으로 잇는다 — 저장 규칙은 LoginStoreLogicTest, 서비스 규칙은 LoginLogicTest 가 본다. 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Core/Base/atomic.h"
#include "Core/Hash/Hash.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/Clock.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountClient.h"
#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountProtocol.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/AccountService.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginLogic.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Audit/Server/ServiceAuditLog.h"
#include "Game/Framework/Runtime/Online/Config/Server/RemoteConfig.h"
#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Report/Server/ServiceReportStore.h"
#include "Game/Framework/Runtime/Online/Sanction/Server/ServiceSanctionStore.h"
#include "Game/Framework/Runtime/Online/Service/OnlineServiceClient.h"
#include "Game/Framework/Runtime/Online/Service/Server/OnlineServiceHost.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/Secret32TestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Kits/Feature/Online/Account/Server/FakeLoginCrypto.h"
#include "Unit/Game/Framework/Runtime/Online/Audit/Server/ServiceOperatorTestUtil.h"
#include "Unit/Game/Framework/Runtime/Online/Service/Server/OnlineCompletionTestUtil.h"
#include "Unit/Game/Framework/Runtime/Online/Service/Server/OnlineTestFixture.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/MemoryServiceDatabaseTestAccess.h"

SW_TEST_FILE_BEGIN( TestAccountService )

using namespace sw;

namespace
{
    /** @struct AccountServiceTestAccess @brief `AccountService` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AccountServiceTestAccess
    {
        static constexpr const utf8* kFindSessionID = "findSessionID";

        static uint64 findSessionID( const AccountService& self, AccountID accountID ) { return test::ReflectedMethod<uint64( AccountID )>::call( self, kFindSessionID, accountID ); }
    };

    constexpr UnixMilliseconds kNow{ 1700000000000ll };
    constexpr const utf8*      kPassword = "password123";

    constexpr Duration kHashWait = test::FakeWorkerHasher::kHashWait; ///< 테스트가 해시 하나를 기다리는 상한(실패해도 멈추지 않게)

    /** @brief 맨 요청(`sendRequest`)의 답을 받습니다. 깨진 몸을 그대로 보내는 테스트가 씁니다. */
    struct RawResponseSink
    {
        int32  _count{ 0 };
        uint16 _errorCode{ OnlineError::kOk };

        void onResponse( const OnlineServiceClient::Response& response )
        {
            ++_count;
            _errorCode = response._errorCode;
        }
    };

    /** @brief 테스트의 계정 서버 설정입니다(키트 설정 `_server` — 코드 기본값이 없다). */
    AccountServiceDesc makeAccountServiceSettings()
    {
        AccountServiceDesc settings;
        settings._deleteInterval            = Duration::fromMilliseconds( 60000 );
        settings._refreshInterval           = Duration::fromMilliseconds( 10000 );
        settings._refreshCount              = 64;
        settings._deleteCount               = 32;
        settings._presence._ttl             = Duration::fromMilliseconds( 60000 );
        settings._presence._refreshInterval = Duration::fromMilliseconds( 30000 );
        return settings;
    }

    /** @brief 테스트의 로그인 설정입니다. 운영 값 · 해시 줄 상한은 키트 설정의 필수 칸이라 기본값이 없다. */
    LoginLogicDesc makeAccountServiceLoginSettings()
    {
        LoginLogicDesc settings               = test::LoginTestUtil::makeBaseSettings();
        settings._accountLockout              = Duration::fromMilliseconds( 900000 );
        settings._maxAccountFailedCount       = 20;
        settings._familiarLocationLifetime    = Duration::fromMilliseconds( 2592000000ll );
        settings._addressLockout              = Duration::fromMilliseconds( 3600000 );
        settings._maxAddressAttemptCount      = 300;
        settings._maxConcurrentPasswordHashes = 2;
        settings._maxQueuedPasswordHashes     = 64;
        settings._loginNonceLifetime          = Duration::fromMilliseconds( 60000 ); // 키트 설정의 필수 칸 — 없으면 initialize 가 범위 오류로 거절한다
        settings._maxAppealCount              = 2;
        settings._appealSessionLifetime       = Duration::fromMilliseconds( 600000 );
        settings._attemptBurst                = 20; // 클라이언트가 모두 127.0.0.1 이라 한 주소 창을 나눈다. 창은 10 번 · 20 초다
        settings._sharedAttemptLimit          = 1000;
        settings._sharedAttemptSpan           = Duration::fromSeconds( 60 );
        return settings;
    }

    /**
     * @brief 로그인 서비스 + 바인딩 + 루프백 서버 + 클라이언트들입니다.
     * @details 서버를 먼저 내린다(저장소 → 호스트 → 남은 완료) — 완료와 `onAccountLeft` 가 서비스를 부르므로 서비스의 `shutdown` 은 그 뒤다(`LoginLogic.h` 의 종료 순서).
     */
    struct AccountServiceFixture
    {
        test::FakeLoginCrypto               _crypto{};
        test::FakeWorkerHasher              _hasher{};
        LoginLogic                          _loginLogic{};
        vector<unique_ptr<AccountClient>>   _listAccount{};
        unique_ptr<test::OnlineTestFixture> _pRig{ make_unique<test::OnlineTestFixture>( false ) };
        AccountService                      _accountService{ _pRig->_server._metricRegistry }; // 서버의 지표 레지스트리를 쓴다(`_pRig` 뒤에 선언)

        explicit AccountServiceFixture( const LoginLogicDesc& settings = makeAccountServiceLoginSettings() )
        {
            const uint8 arrMasterKey[LoginTicketAuthority::kMasterKeySize]{ 1, 2, 3 };
            SW_EXPECT_TRUE( _loginLogic.initialize( _pRig->_server._store, _crypto, _hasher, *GameInstanceSubsystem::findSubsystem<TaskSubsystem>(), settings, arrMasterKey ).has_value() );
            _accountService.initialize( &_loginLogic, makeAccountServiceSettings() );
            SW_EXPECT_TRUE( _pRig->_server._host.registerServerService( &_accountService ) );
            _pRig->_server.start();
            _loginLogic.attachCache( &_pRig->_server._host.getCacheRouter() ); // 시도 창 · nonce 는 호스트의 캐시에 센다
        }

        ~AccountServiceFixture()
        {
            _pRig.reset();
            _accountService.shutdown();
            _loginLogic.shutdown();
        }

        /** @brief 새 연결과 그 계정 클라이언트를 만듭니다. @p pToken 이 있으면 Hello 뒤에 자동 재접속을 보낸다. */
        int32 addClient( const LoginSessionToken* pToken = nullptr, const AccountClientInfo& clientInfo = AccountClientInfo{} )
        {
            unique_ptr<AccountClient>& account = _listAccount.emplace_back( make_unique<AccountClient>() );
            const int32                index   = _pRig->_clients.connect( _pRig->_server._port, { account.get() } );
            account->initialize( &_pRig->_clients.getClient( index ), clientInfo );
            if ( pToken != nullptr )
                account->setToken( *pToken );
            poll();
            return index;
        }

        AccountClient&       getAccount( int32 index ) { return *_listAccount[static_cast<size_t>( index )]; }
        OnlineServiceClient& getClient( int32 index ) const { return _pRig->_clients.getClient( index ); }
        OnlineServiceHost&   getHost() const { return _pRig->_server._host; }

        /** @brief 서버 · 클라이언트를 돌립니다. 해시는 작업 풀에서 돌므로 사이사이 해시를 기다린다(끝난 해시는 다음 update 가 잇는다). */
        void poll()
        {
            for ( int32 round = 0; round < 7; ++round ) // 비밀번호 로그인의 시도 창 다섯과 낯익은 곳 표지 읽기가 캐시를 한 번씩 오간다
            {
                test::OnlineTestUtil::updateAll( { &_pRig->_server }, _pRig->_clients, test::OnlineTestClock{ kNow }, 4 );
                (void)test::LoginTestUtil::waitForPasswordHashes( *GameInstanceSubsystem::findSubsystem<TaskSubsystem>(), kHashWait );
            }
            test::OnlineTestUtil::updateAll( { &_pRig->_server }, _pRig->_clients, test::OnlineTestClock{ kNow }, 4 );
        }

        vector<AccountClientReply> takeAll( int32 index )
        {
            poll();
            vector<AccountClientReply> listReply;
            (void)getAccount( index ).pollReplies( listReply );
            return listReply;
        }

        AccountClientReply take( int32 index )
        {
            vector<AccountClientReply> listReply = takeAll( index );
            return test::OnlineCompletionTestUtil::takeOnly( listReply );
        }

        vector<AccountRevokedPush> takeEvents( int32 index )
        {
            poll();
            vector<AccountRevokedPush> listEvent;
            (void)getAccount( index ).pollEvents( listEvent );
            return listEvent;
        }

        /** @brief 가입합니다(계정 id). */
        AccountID registerAccount( int32 index, string_view name )
        {
            (void)getAccount( index ).registerAccount( name, kPassword );
            const AccountClientReply reply = take( index );
            SW_EXPECT_TRUE( reply._result == LoginResult::Ok );
            return reply._grant._identity._accountID;
        }

        /** @brief 가입하고 로그인합니다(계정 id). */
        AccountID signIn( int32 index, string_view name )
        {
            (void)registerAccount( index, name );
            (void)getAccount( index ).login( name, kPassword );
            const AccountClientReply reply = take( index );
            SW_EXPECT_TRUE( reply._result == LoginResult::Ok );
            SW_EXPECT_TRUE( getAccount( index ).isLoggedIn() );
            return reply._grant._identity._accountID;
        }

        /** @brief 맨 요청 하나를 보내고 답을 받습니다. 몸은 쓴 그대로 간다. */
        RawResponseSink sendRaw( int32 index, uint16 method, const BitWriter& body, const OnlineServiceClient::RequestParams& requestParams = OnlineServiceClient::RequestParams{} )
        {
            RawResponseSink sink;
            (void)getClient( index ).sendRequest( method, body, requestParams, SW_DELEGATE_METHOD( OnlineServiceClient::ResponseDelegate, &RawResponseSink::onResponse, &sink ) );
            poll();
            SW_EXPECT_EQUAL( 1, sink._count );
            return sink;
        }
    };

    /** @brief 몸을 만듭니다. */
    struct AccountServiceTestUtil
    {
        /** @brief 저장소의 정지 시각을 씁니다(0 이면 풀기). */
        static void suspend( MemoryServiceDatabase& database, AccountID accountID, UnixMilliseconds until )
        {
            ServiceSanctionState state;
            SW_EXPECT_TRUE( ServiceSanctionStore::readState( database, accountID, state ) == ServiceStoreResult::Ok );
            state._arrUntilByType[ServiceSanctionType::Suspend] = until;
            ServiceTransaction transaction;
            ServiceSanctionStore::stageWrite( transaction, accountID, state );
            SW_EXPECT_TRUE( database.commit( transaction ) == ServiceStoreResult::Ok );
        }

        /** @brief 정상 로그인 몸입니다. */
        static BitWriter makeLogin( string_view name )
        {
            AccountLoginRequest request;
            request._loginName = string( name );
            request._password  = kPassword;
            BitWriter writer;
            SW_EXPECT_TRUE( AccountProtocol::MessageTypes::write( writer, request ) );
            return writer;
        }

        /** @brief 정상 로그인 몸의 앞 @p byteCount 바이트만 씁니다. */
        static BitWriter makeTruncatedLogin( string_view name, int32 byteCount )
        {
            AccountLoginRequest request;
            request._loginName = string( name );
            request._password  = kPassword;
            BitWriter whole;
            SW_EXPECT_TRUE( AccountProtocol::MessageTypes::write( whole, request ) );
            BitWriter writer;
            writer.writeBytes( whole.getBytes().data(), byteCount );
            return writer;
        }
    };
} // namespace

/** @brief [AccountServiceTest] 가입 → 로그인 → 로그아웃: 로그인만 연결을 묶고, 로그아웃은 세션을 지우고 묶음을 푼다 */
SW_TEST_CASE( AccountServiceTest, RegisterLoginLogout )
{
    AccountServiceFixture fixture;
    const int32           client    = fixture.addClient();
    const AccountID       accountID = fixture.registerAccount( client, "alice_01" );
    SW_EXPECT_NOT_EQUAL( kInvalidAccountID, accountID );
    SW_EXPECT_FALSE( fixture.getAccount( client ).isLoggedIn() ); // 가입은 연결을 묶지 않는다
    StreamConnectionHandle connection;
    SW_EXPECT_FALSE( fixture.getHost().tryGetConnection( accountID, connection ) );

    (void)fixture.getAccount( client ).login( "alice_01", kPassword );
    const AccountClientReply loggedIn = fixture.take( client );
    SW_REQUIRE_TRUE( loggedIn._result == LoginResult::Ok );
    SW_EXPECT_EQUAL( accountID, loggedIn._grant._identity._accountID );
    SW_EXPECT_EQUAL( loggedIn._grant._token._sessionID, AccountServiceTestAccess::findSessionID( fixture._accountService, accountID ) );
    SW_EXPECT_TRUE( fixture.getHost().tryGetConnection( accountID, connection ) );
    SW_EXPECT_TRUE( fixture._loginLogic.isAccountOnline( accountID ) );

    (void)fixture.getAccount( client ).logout();
    SW_EXPECT_TRUE( fixture.take( client )._result == LoginResult::Ok );
    SW_EXPECT_EQUAL( uint64( 0 ), AccountServiceTestAccess::findSessionID( fixture._accountService, accountID ) );
    SW_EXPECT_FALSE( fixture.getHost().tryGetConnection( accountID, connection ) );
    SW_EXPECT_TRUE( fixture.getAccount( client ).getToken().isEmpty() );
}

/** @brief [AccountServiceTest] 업무 실패(틀린 비밀번호 · 없는 계정)는 연결을 묶지 않고, 같은 연결이 다시 로그인할 수 있다 */
SW_TEST_CASE( AccountServiceTest, FailedLoginKeepsTheConnectionFree )
{
    AccountServiceFixture fixture;
    const int32           client    = fixture.addClient();
    const AccountID       accountID = fixture.registerAccount( client, "alice_01" );

    (void)fixture.getAccount( client ).login( "alice_01", "wrong-password" );
    SW_EXPECT_TRUE( fixture.take( client )._result == LoginResult::WrongCredentials );
    (void)fixture.getAccount( client ).login( "nobody_01", kPassword );
    SW_EXPECT_TRUE( fixture.take( client )._result == LoginResult::WrongCredentials );
    SW_EXPECT_EQUAL( uint64( 0 ), AccountServiceTestAccess::findSessionID( fixture._accountService, accountID ) );

    (void)fixture.getAccount( client ).login( "alice_01", kPassword );
    SW_EXPECT_TRUE( fixture.take( client )._result == LoginResult::Ok );
}

/** @brief [AccountServiceTest] 패킷: 깨진 · 잘린 · 빈 몸은 kInvalidRequest 이고 서비스에 닿지 않는다. 그 뒤 같은 연결의 정상 로그인이 막히지 않는다 */
SW_TEST_CASE( AccountServiceTest, MalformedBodiesAreRefused )
{
    AccountServiceFixture fixture;
    const int32           client = fixture.addClient();
    (void)fixture.registerAccount( client, "alice_01" );
    const int32 pendingBefore = fixture._loginLogic.getPendingCount();

    for ( const uint16 method : { AccountProtocol::Table::getIDOf<AccountRegisterMethod>(), AccountProtocol::Table::getIDOf<AccountLoginMethod>(), AccountProtocol::Table::getIDOf<AccountGuestLoginMethod>(), AccountProtocol::Table::getIDOf<AccountPlatformLoginMethod>(), AccountProtocol::Table::getIDOf<AccountResumeMethod>() } )
    {
        SW_EXPECT_EQUAL( OnlineError::kInvalidRequest, fixture.sendRaw( client, method, BitWriter{} )._errorCode );
        SW_EXPECT_EQUAL( OnlineError::kInvalidRequest, fixture.sendRaw( client, method, test::OnlineTestUtil::makeJunkBody( 32 ) )._errorCode );
    }
    SW_EXPECT_EQUAL( OnlineError::kInvalidRequest, fixture.sendRaw( client, AccountProtocol::Table::getIDOf<AccountLoginMethod>(), AccountServiceTestUtil::makeTruncatedLogin( "alice_01", 12 ) )._errorCode );
    SW_EXPECT_EQUAL( pendingBefore, fixture._loginLogic.getPendingCount() );

    (void)fixture.getAccount( client ).login( "alice_01", kPassword );
    SW_EXPECT_TRUE( fixture.take( client )._result == LoginResult::Ok );
}

/** @brief [AccountServiceTest] 가입은 계정을 만드는 상태 변경이라 멱등 키가 필수다 — 키 없는 맨 요청은 서비스에 닿지 않고 kInvalidRequest 이고, 창구(`AccountClient`)는 키를 만들어 보내 가입된다 */
SW_TEST_CASE( AccountServiceTest, RegisterWithoutAKeyIsRefused )
{
    AccountServiceFixture fixture;
    const int32           client = fixture.addClient();

    AccountCredentialRequest request;
    request._loginName = "bob_01";
    request._password  = kPassword;
    BitWriter body;
    SW_EXPECT_TRUE( AccountProtocol::MessageTypes::write( body, request ) );
    const int32 pendingBefore = fixture._loginLogic.getPendingCount();
    SW_EXPECT_EQUAL( OnlineError::kInvalidRequest, fixture.sendRaw( client, AccountProtocol::Table::getIDOf<AccountRegisterMethod>(), body )._errorCode );
    SW_EXPECT_EQUAL( pendingBefore, fixture._loginLogic.getPendingCount() );

    SW_EXPECT_NOT_EQUAL( kInvalidAccountID, fixture.registerAccount( client, "bob_01" ) );
}

/** @brief [AccountServiceTest] 세션이 있는 연결의 깨진 몸도 kInvalidRequest 이고 세션은 그대로다. 빈 서버 id 는 발급할 곳이 없어 같다. 모르는 메서드도 같다 */
SW_TEST_CASE( AccountServiceTest, SessionMethodsCheckTheirBodies )
{
    AccountServiceFixture fixture;
    const int32           client    = fixture.addClient();
    const AccountID       accountID = fixture.signIn( client, "alice_01" );

    for ( const uint16 method : { AccountProtocol::Table::getIDOf<AccountLinkCredentialMethod>(), AccountProtocol::Table::getIDOf<AccountLinkPlatformMethod>(), AccountProtocol::Table::getIDOf<AccountUnlinkPlatformMethod>(), AccountProtocol::Table::getIDOf<AccountIssueGameTicketMethod>() } )
    {
        SW_EXPECT_EQUAL( OnlineError::kInvalidRequest, fixture.sendRaw( client, method, test::OnlineTestUtil::makeJunkBody( 16 ) )._errorCode );
    }
    (void)fixture.getAccount( client ).issueGameTicket( "" );
    SW_EXPECT_TRUE( fixture.take( client )._result.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_EQUAL( OnlineError::kInvalidRequest, fixture.sendRaw( client, static_cast<uint16>( AccountProtocol::kMethodRange + 0x70 ), BitWriter{} )._errorCode );
    SW_EXPECT_NOT_EQUAL( uint64( 0 ), AccountServiceTestAccess::findSessionID( fixture._accountService, accountID ) );
}

/** @brief [AccountServiceTest] 로그인 전: 세션 메서드는 호스트가 kUnauthenticated 로 막는다. 클라이언트 결과는 공통 범주 실패다(업무 결과 InvalidToken 이 아니다 — OnlineServiceResult 계약) */
SW_TEST_CASE( AccountServiceTest, SessionMethodsNeedALogin )
{
    AccountServiceFixture fixture;
    const int32           client = fixture.addClient();
    (void)fixture.getAccount( client ).logout();
    const AccountClientReply reply = fixture.take( client );
    SW_EXPECT_EQUAL( OnlineError::kUnauthenticated, reply._errorCode );
    SW_EXPECT_TRUE( reply._result.isFailed() && reply._result._errorCode == OnlineError::kUnauthenticated );
    SW_EXPECT_EQUAL( OnlineError::kUnauthenticated, fixture.sendRaw( client, static_cast<uint16>( AccountProtocol::kMethodRange + 0x70 ), BitWriter{} )._errorCode );
}

/** @brief [AccountServiceTest] 호스트에 묶였어도 이 바인딩의 세션이 없는 연결(테스트 로그인)은 세션 메서드가 kUnauthenticated, 로그인 메서드가 kInvalidRequest 다 */
SW_TEST_CASE( AccountServiceTest, BoundConnectionWithoutSessionIsRefused )
{
    AccountServiceFixture fixture;
    const int32           client = fixture.addClient();
    fixture._pRig->_clients.login( client, 77 );
    fixture.poll();

    (void)fixture.getAccount( client ).listLinks();
    SW_EXPECT_EQUAL( OnlineError::kUnauthenticated, fixture.take( client )._errorCode );
    (void)fixture.getAccount( client ).login( "alice_01", kPassword );
    SW_EXPECT_EQUAL( OnlineError::kInvalidRequest, fixture.take( client )._errorCode );
}

/** @brief [AccountServiceTest] 로그인한 연결이 다시 로그인하면 kInvalidRequest 이고 주체는 그대로다(한 연결에 계정 하나) */
SW_TEST_CASE( AccountServiceTest, LoggedInConnectionCannotLogInAgain )
{
    AccountServiceFixture fixture;
    const int32           first     = fixture.addClient();
    const AccountID       firstID   = fixture.signIn( first, "alice_01" );
    const int32           second    = fixture.addClient();
    const AccountID       secondID  = fixture.registerAccount( second, "bob_0001" );
    const uint64          sessionID = AccountServiceTestAccess::findSessionID( fixture._accountService, firstID );

    (void)fixture.getAccount( first ).login( "bob_0001", kPassword );
    const AccountClientReply reply = fixture.take( first );
    SW_EXPECT_EQUAL( OnlineError::kInvalidRequest, reply._errorCode );
    SW_EXPECT_TRUE( reply._result.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_EQUAL( sessionID, AccountServiceTestAccess::findSessionID( fixture._accountService, firstID ) );
    SW_EXPECT_EQUAL( uint64( 0 ), AccountServiceTestAccess::findSessionID( fixture._accountService, secondID ) );
}

/** @brief [AccountServiceTest] 겹쳐 보낸 로그인: 앞 로그인이 끝나기 전의 둘째는 거절한다 — 받아 주면 둘째가 묶이지 못한 채 Ok 를 받아 응답의 세션과 연결의 주체가 갈린다 */
SW_TEST_CASE( AccountServiceTest, PipelinedLoginsOnOneConnection )
{
    AccountServiceFixture fixture;
    const int32           helper   = fixture.addClient();
    const AccountID       secondID = fixture.registerAccount( helper, "bob_0001" );
    const int32           client   = fixture.addClient();
    const AccountID       firstID  = fixture.registerAccount( client, "alice_01" );

    const uint64                     firstRequest  = fixture.getAccount( client ).login( "alice_01", kPassword );
    const uint64                     secondRequest = fixture.getAccount( client ).login( "bob_0001", kPassword );
    const vector<AccountClientReply> listReply     = fixture.takeAll( client );
    SW_REQUIRE_EQUAL( size_t( 2 ), listReply.size() );
    for ( const AccountClientReply& reply : listReply )
    {
        if ( reply._requestID == firstRequest )
            SW_EXPECT_TRUE( reply._result == LoginResult::Ok );
        if ( reply._requestID == secondRequest )
            SW_EXPECT_EQUAL( OnlineError::kInvalidRequest, reply._errorCode );
    }
    SW_EXPECT_NOT_EQUAL( uint64( 0 ), AccountServiceTestAccess::findSessionID( fixture._accountService, firstID ) );
    SW_EXPECT_EQUAL( uint64( 0 ), AccountServiceTestAccess::findSessionID( fixture._accountService, secondID ) );
    SW_EXPECT_FALSE( fixture._loginLogic.isAccountOnline( secondID ) );
    SW_EXPECT_EQUAL( firstID, fixture.getAccount( client ).getIdentity()._accountID );
}

/** @brief [AccountServiceTest] 중복 로그인: 새 연결이 이기고, 앞 연결은 DuplicateLogin 알림을 한 번 받은 뒤 끊기며 토큰을 잃는다 */
SW_TEST_CASE( AccountServiceTest, DuplicateLoginKicksTheOldConnection )
{
    AccountServiceFixture fixture;
    const int32           first      = fixture.addClient();
    const AccountID       accountID  = fixture.signIn( first, "alice_01" );
    const uint64          oldSession = AccountServiceTestAccess::findSessionID( fixture._accountService, accountID );

    const int32 second = fixture.addClient();
    (void)fixture.getAccount( second ).login( "alice_01", kPassword );
    const AccountClientReply reply = fixture.take( second );
    SW_REQUIRE_TRUE( reply._result == LoginResult::Ok );
    SW_EXPECT_EQUAL( reply._grant._token._sessionID, AccountServiceTestAccess::findSessionID( fixture._accountService, accountID ) );
    SW_EXPECT_NOT_EQUAL( oldSession, reply._grant._token._sessionID );

    const vector<AccountRevokedPush> listEvent = fixture.takeEvents( first );
    SW_REQUIRE_EQUAL( size_t( 1 ), listEvent.size() );
    SW_EXPECT_TRUE( listEvent[0]._reason == LoginRevokeReason::DuplicateLogin );
    SW_EXPECT_TRUE( fixture.getAccount( first ).getToken().isEmpty() );
    SW_EXPECT_FALSE( fixture.getAccount( first ).isLoggedIn() );
    SW_EXPECT_TRUE( fixture.getAccount( second ).isLoggedIn() );
    StreamConnectionHandle connection;
    SW_EXPECT_TRUE( fixture.getHost().tryGetConnection( accountID, connection ) );
}

/** @brief [AccountServiceTest] 로그인이 끝나기 전에 끊긴 연결은 같은 계정의 멀쩡한 앞 연결을 밀어내지 않는다(묶기 실패 까닭이 ConnectionGone) */
SW_TEST_CASE( AccountServiceTest, LoginFromAClosedConnectionKeepsTheLiveSession )
{
    AccountServiceFixture fixture;
    const int32           first      = fixture.addClient();
    const AccountID       accountID  = fixture.signIn( first, "alice_01" );
    const uint64          oldSession = AccountServiceTestAccess::findSessionID( fixture._accountService, accountID );

    const int32 second = fixture.addClient();
    // 해시를 붙잡아 둔다. 메모리 저장소는 맡긴 자리에서 돌므로, 워커가 빨리 끝내면 로그인을 받은 그 틱에 커밋까지 가서 끊김이 커밋 뒤에 닿는다.
    fixture._hasher._bHeld.store( true, std::memory_order_release );
    (void)fixture.getAccount( second ).login( "alice_01", kPassword );
    // 서버가 로그인을 받아 로그인 로직에 넘길 때까지만 돌리고(해시 · 저장소 완료 전), 그 연결을 끊는다.
    for ( int32 round = 0; round < 16 && fixture._loginLogic.getPendingCount() == 0; ++round )
    {
        test::OnlineTestUtil::updateAll( { &fixture._pRig->_server }, fixture._pRig->_clients, test::OnlineTestClock{ kNow }, 1 );
    }
    const bool bPending = fixture._loginLogic.getPendingCount() > 0;
    fixture._pRig->_clients.drop( second );
    test::OnlineTestUtil::updateAll( { &fixture._pRig->_server }, fixture._pRig->_clients, test::OnlineTestClock{ kNow }, 2 ); // 서버가 끊김을 본다(해시는 아직 붙잡혀 있다)
    fixture._hasher._bHeld.store( false, std::memory_order_release );
    SW_REQUIRE_TRUE( bPending );
    fixture.poll();

    SW_EXPECT_EQUAL( oldSession, AccountServiceTestAccess::findSessionID( fixture._accountService, accountID ) );
    SW_EXPECT_TRUE( fixture.takeEvents( first ).empty() ); // DuplicateLogin 알림이 없다
    SW_EXPECT_TRUE( fixture.getAccount( first ).isLoggedIn() );
    StreamConnectionHandle connection;
    SW_EXPECT_TRUE( fixture.getHost().tryGetConnection( accountID, connection ) );
}

/** @brief [AccountServiceTest] 끊김: 묶음과 세션 표에서 빠지지만 저장소의 세션은 유예로 남아, 새 연결이 토큰으로 같은 세션에 돌아오고 비밀은 새로 받는다 */
SW_TEST_CASE( AccountServiceTest, DisconnectThenResumeOnANewConnection )
{
    AccountServiceFixture   fixture;
    const int32             first     = fixture.addClient();
    const AccountID         accountID = fixture.signIn( first, "alice_01" );
    const LoginSessionToken token     = fixture.getAccount( first ).getToken();

    fixture._pRig->_clients.drop( first );
    fixture.poll();
    SW_EXPECT_EQUAL( uint64( 0 ), AccountServiceTestAccess::findSessionID( fixture._accountService, accountID ) );
    SW_EXPECT_FALSE( fixture._loginLogic.isAccountOnline( accountID ) );
    StreamConnectionHandle connection;
    SW_EXPECT_FALSE( fixture.getHost().tryGetConnection( accountID, connection ) );

    const int32              second = fixture.addClient( &token );
    const AccountClientReply reply  = fixture.take( second );
    SW_REQUIRE_TRUE( reply._result == LoginResult::Ok );
    SW_EXPECT_TRUE( reply.isReplyOf<AccountResumeMethod>() );
    SW_EXPECT_TRUE( reply._bAutomatic == SW_TRUE );
    SW_EXPECT_EQUAL( token._sessionID, fixture.getAccount( second ).getToken()._sessionID );
    SW_EXPECT_FALSE( Secret32TestAccess::isEqual( token._secret, fixture.getAccount( second ).getToken()._secret ) );
    SW_EXPECT_EQUAL( token._sessionID, AccountServiceTestAccess::findSessionID( fixture._accountService, accountID ) );
    SW_EXPECT_TRUE( fixture.getHost().tryGetConnection( accountID, connection ) );
}

/** @brief [AccountServiceTest] 위조 토큰: 비밀이 다르거나 없는 세션이면 InvalidToken 이고 연결을 묶지 않으며, 진짜 세션을 건드리지 않는다 */
SW_TEST_CASE( AccountServiceTest, CraftedResumeTokenIsRefused )
{
    AccountServiceFixture fixture;
    const int32           owner     = fixture.addClient();
    const AccountID       accountID = fixture.signIn( owner, "alice_01" );
    const uint64          sessionID = AccountServiceTestAccess::findSessionID( fixture._accountService, accountID );

    LoginSessionToken wrongSecret     = fixture.getAccount( owner ).getToken();
    wrongSecret._secret.reveal()[0]   = static_cast<uint8>( wrongSecret._secret.reveal()[0] + 1 );
    const int32              attacker = fixture.addClient( &wrongSecret );
    const AccountClientReply crafted  = fixture.take( attacker );
    SW_EXPECT_TRUE( crafted._result == LoginResult::InvalidToken );
    SW_EXPECT_TRUE( fixture.getAccount( attacker ).getToken().isEmpty() );
    SW_EXPECT_FALSE( fixture.getAccount( attacker ).isLoggedIn() );
    SW_EXPECT_EQUAL( sessionID, AccountServiceTestAccess::findSessionID( fixture._accountService, accountID ) );
    SW_EXPECT_TRUE( fixture.getAccount( owner ).isLoggedIn() );

    LoginSessionToken noSession;
    noSession._sessionID = 0x7777777777ull;
    const int32 stranger = fixture.addClient( &noSession );
    SW_EXPECT_TRUE( fixture.take( stranger )._result == LoginResult::InvalidToken );
    SW_EXPECT_TRUE( fixture.getAccount( stranger ).getToken().isEmpty() );
}

/** @brief [AccountServiceTest] 운영 끊기: 사유 코드가 알림에 실리고, 세션이 지워져 그 토큰으로 돌아올 수 없다 */
SW_TEST_CASE( AccountServiceTest, AdministrativeRevokeCarriesTheReasonCode )
{
    AccountServiceFixture   fixture;
    const int32             client    = fixture.addClient();
    const AccountID         accountID = fixture.signIn( client, "alice_01" );
    const LoginSessionToken token     = fixture.getAccount( client ).getToken();

    fixture._accountService.getSessionControl().revokeAccountSessions( accountID, "gm.kick", kNow );
    const vector<AccountRevokedPush> listEvent = fixture.takeEvents( client );
    SW_REQUIRE_EQUAL( size_t( 1 ), listEvent.size() );
    SW_EXPECT_EQUAL( string( "gm.kick" ), listEvent[0]._reasonCode );
    SW_EXPECT_TRUE( listEvent[0]._reason == LoginRevokeReason::Administrative );
    SW_EXPECT_EQUAL( uint64( 0 ), AccountServiceTestAccess::findSessionID( fixture._accountService, accountID ) );
    SW_EXPECT_TRUE( fixture.getAccount( client ).getToken().isEmpty() );

    const int32 returning = fixture.addClient( &token );
    SW_EXPECT_TRUE( fixture.take( returning )._result != LoginResult::Ok );
}

/** @brief [AccountServiceTest] 다른 서버의 끊기 알림(버스): 그 세션이 이 서버에 있을 때만 끊고 사유 코드를 싣는다. 옛 세션 알림 · 자기가 낸 알림은 무시한다 */
SW_TEST_CASE( AccountServiceTest, RevokeNotificationFromAnotherServer )
{
    AccountServiceFixture fixture;
    const int32           client    = fixture.addClient();
    const AccountID       accountID = fixture.signIn( client, "alice_01" );
    const uint64          sessionID = AccountServiceTestAccess::findSessionID( fixture._accountService, accountID );

    test::OnlineTestFixture& world = *fixture._pRig;
    test::OnlineTestServer   other( world._network, &world._database, &world._cacheDatabase, &world._broker, 2 );
    other.start();
    const auto pollBoth = [&]()
    { test::OnlineTestUtil::updateAll( { &world._server, &other }, world._clients, test::OnlineTestClock{ kNow }, 12 ); };
    pollBoth();

    AccountRevoked notification;
    notification._reasonCode = "gm.kick";
    notification._accountID  = accountID;
    notification._reason     = LoginRevokeReason::Administrative;

    notification._sessionID = sessionID + 1; // 이미 바뀐 세션의 알림
    SW_REQUIRE_TRUE( AccountService::kRevokeTopic.publish( *other._host.getServerBus(), notification ) );
    pollBoth();
    SW_EXPECT_EQUAL( sessionID, AccountServiceTestAccess::findSessionID( fixture._accountService, accountID ) );

    notification._sessionID = sessionID; // 이 서버가 낸 알림은 이미 처리했다
    SW_REQUIRE_TRUE( AccountService::kRevokeTopic.publish( *world._server._host.getServerBus(), notification ) );
    pollBoth();
    SW_EXPECT_EQUAL( sessionID, AccountServiceTestAccess::findSessionID( fixture._accountService, accountID ) );

    SW_REQUIRE_TRUE( AccountService::kRevokeTopic.publish( *other._host.getServerBus(), notification ) );
    pollBoth();
    SW_EXPECT_EQUAL( uint64( 0 ), AccountServiceTestAccess::findSessionID( fixture._accountService, accountID ) );
    vector<AccountRevokedPush> listEvent;
    SW_REQUIRE_EQUAL( 1, fixture.getAccount( client ).pollEvents( listEvent ) );
    SW_EXPECT_EQUAL( string( "gm.kick" ), listEvent[0]._reasonCode );
    SW_EXPECT_TRUE( listEvent[0]._reason == LoginRevokeReason::Administrative );
}

/** @brief [AccountServiceTest] 시도 제한은 공통 오류 kRateLimited 와 기다릴 시간으로 간다 */
SW_TEST_CASE( AccountServiceTest, RateLimitReachesTheClient )
{
    LoginLogicDesc settings = makeAccountServiceLoginSettings();
    settings._attemptBurst  = 2; // 서버 전체 창은 1 번 · 60 초다
    settings._attemptRefill = Duration::fromSeconds( 60 );
    AccountServiceFixture fixture( settings );
    const int32           client = fixture.addClient();
    (void)fixture.registerAccount( client, "alice_01" );

    (void)fixture.getAccount( client ).login( "alice_01", kPassword );
    const AccountClientReply reply = fixture.take( client );
    SW_EXPECT_EQUAL( OnlineError::kRateLimited, reply._errorCode );
    SW_EXPECT_TRUE( reply._result.hasError( OnlineError::kRateLimited ) );
    SW_EXPECT_TRUE( reply._grant._retryAfter > sw::Duration::zero() );
    SW_EXPECT_FALSE( fixture.getAccount( client ).isLoggedIn() );
}

/** @brief [AccountServiceTest] 저장소 오류는 kUnavailable 이고 연결을 묶지 않는다. 고쳐지면 같은 연결로 다시 로그인한다 */
SW_TEST_CASE( AccountServiceTest, StoreFailureIsUnavailable )
{
    AccountServiceFixture fixture;
    const int32           client    = fixture.addClient();
    const AccountID       accountID = fixture.registerAccount( client, "alice_01" );

    MemoryServiceDatabaseTestAccess::armFault( fixture._pRig->_database, ServiceStoreFault::RejectRead );
    (void)fixture.getAccount( client ).login( "alice_01", kPassword );
    const AccountClientReply reply = fixture.take( client );
    SW_EXPECT_EQUAL( OnlineError::kUnavailable, reply._errorCode );
    SW_EXPECT_TRUE( reply._result.hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_EQUAL( uint64( 0 ), AccountServiceTestAccess::findSessionID( fixture._accountService, accountID ) );

    (void)fixture.getAccount( client ).login( "alice_01", kPassword );
    SW_EXPECT_TRUE( fixture.take( client )._result == LoginResult::Ok );
}

/** @brief [AccountServiceTest] 빌드 버전: 최소 판보다 낮으면 kUpdateRequired 와 상점 주소가 상세 몸으로 간다 */
SW_TEST_CASE( AccountServiceTest, UpdateRequiredCarriesTheStoreURL )
{
    AccountServiceFixture fixture;
    RemoteConfig          config;
    const auto            setText = [&]( string_view key, string_view text, int64 version )
    {
        RemoteConfigValue value;
        value._type = RemoteConfigValueType::Text;
        value._text = string( text );
        ServiceAuditEntry audit;
        audit._action  = "config.set";
        audit._subject = "config";
        audit._time    = UnixMilliseconds{ static_cast<int64>( version ) };
        config.submitSet( fixture._pRig->_server._store, test::ServiceOperatorTestUtil::makeAllowed(), key, value, audit );
        fixture.poll();
    };
    setText( "account.minimum_build.windows", "2.0.0", 1 );
    setText( "account.store_url.windows", "https://store.example/x", 2 );
    fixture._loginLogic.setRemoteConfig( &config );

    AccountClientInfo clientInfo;
    clientInfo._platform = "windows";
    clientInfo._build    = "1.0.0";
    const int32 client   = fixture.addClient( nullptr, clientInfo );
    (void)fixture.getAccount( client ).login( "alice_01", kPassword );
    const AccountClientReply reply = fixture.take( client );
    SW_EXPECT_EQUAL( OnlineError::kUpdateRequired, reply._errorCode );
    SW_EXPECT_TRUE( reply._result.hasError( OnlineError::kUpdateRequired ) );
    SW_EXPECT_EQUAL( string( "https://store.example/x" ), reply._grant._storeURL );
    fixture._loginLogic.setRemoteConfig( nullptr );
}

/** @brief [AccountServiceTest] 게스트 → 이름 연동: 응답의 신원이 클라이언트에 반영되고 토큰은 그대로이며 연동 목록에 나온다 */
SW_TEST_CASE( AccountServiceTest, GuestLinksACredential )
{
    AccountServiceFixture fixture;
    const int32           client = fixture.addClient();
    const uint8           arrDeviceSecret[LoginConstant::kDeviceSecretSize]{ 7, 7, 7 };
    (void)fixture.getAccount( client ).guestLogin( arrDeviceSecret );
    const AccountClientReply guest = fixture.take( client );
    SW_REQUIRE_TRUE( guest._result == LoginResult::Ok );
    SW_EXPECT_TRUE( guest._grant._identity._bGuest == SW_TRUE );
    const uint64 sessionID = fixture.getAccount( client ).getToken()._sessionID;

    (void)fixture.getAccount( client ).linkCredential( "alice_01", kPassword );
    SW_REQUIRE_TRUE( fixture.take( client )._result == LoginResult::Ok );
    SW_EXPECT_TRUE( fixture.getAccount( client ).getIdentity()._bGuest == SW_FALSE );
    SW_EXPECT_EQUAL( sessionID, fixture.getAccount( client ).getToken()._sessionID );

    (void)fixture.getAccount( client ).listLinks();
    SW_EXPECT_TRUE( fixture.take( client )._linkSummary._bHasCredential == SW_TRUE );
}

/** @brief [AccountServiceTest] 게임 접속 티켓은 세션이 있는 연결만 받고, 시한이 지금 뒤다 */
SW_TEST_CASE( AccountServiceTest, GameTicketNeedsASession )
{
    AccountServiceFixture fixture;
    const int32           client = fixture.addClient();
    (void)fixture.getAccount( client ).issueGameTicket( "game-1" );
    SW_EXPECT_EQUAL( OnlineError::kUnauthenticated, fixture.take( client )._errorCode );

    (void)fixture.signIn( client, "alice_01" );
    (void)fixture.getAccount( client ).issueGameTicket( "game-1" );
    const AccountClientReply reply = fixture.take( client );
    SW_EXPECT_TRUE( reply._result == LoginResult::Ok );
    SW_EXPECT_TRUE( reply._ticket._expiresAt > kNow );
}

/** @brief [AccountServiceTest] 다시 시도할 결과는 멱등 응답으로 기억하지 않는다 — 저장소 오류(공통 범주) 뒤 같은 키의 재시도가 서비스에 닿아 로그인된다. 업무 결과의 판정은 `OnlineResultRetry<LoginResult>` 이다 */
SW_TEST_CASE( AccountServiceTest, RetryableResultReachesTheServiceAgain )
{
    using LoginRetry = OnlineResultRetry<LoginResult>;
    SW_EXPECT_TRUE( OnlineError::isRetryable( OnlineError::kUnavailable ) );
    SW_EXPECT_TRUE( LoginRetry::isRetryable( LoginResult::ProviderUnavailable ) );
    SW_EXPECT_TRUE( OnlineError::isRetryable( OnlineError::kRateLimited ) );
    SW_EXPECT_TRUE( LoginRetry::isRetryable( LoginResult::AccountLocked ) );
    SW_EXPECT_FALSE( LoginRetry::isRetryable( LoginResult::Ok ) );
    SW_EXPECT_FALSE( LoginRetry::isRetryable( LoginResult::WrongCredentials ) );
    SW_EXPECT_TRUE( OnlineReplyUtil::isRetryable( AccountGrantReply{ LoginGrant{}, LoginResult::ProviderUnavailable } ) );

    AccountServiceFixture              fixture;
    const int32                        client    = fixture.addClient();
    const AccountID                    accountID = fixture.registerAccount( client, "alice_01" );
    OnlineServiceClient::RequestParams requestParams;
    requestParams._idempotencyKey = NetIdempotencyKey::create();
    MemoryServiceDatabaseTestAccess::armFault( fixture._pRig->_database, ServiceStoreFault::RejectRead );
    SW_EXPECT_EQUAL( OnlineError::kUnavailable, fixture.sendRaw( client, AccountProtocol::Table::getIDOf<AccountLoginMethod>(), AccountServiceTestUtil::makeLogin( "alice_01" ), requestParams )._errorCode );
    SW_EXPECT_EQUAL( OnlineError::kOk, fixture.sendRaw( client, AccountProtocol::Table::getIDOf<AccountLoginMethod>(), AccountServiceTestUtil::makeLogin( "alice_01" ), requestParams )._errorCode ); // 기억했다면 같은 오류다
    SW_EXPECT_NOT_EQUAL( uint64( 0 ), AccountServiceTestAccess::findSessionID( fixture._accountService, accountID ) );
}

/** @brief [AccountServiceTest] 정지 계정의 좁은 자격: 로그인은 거절되고 세션 요청은 모두 막히며, 제재 조회와 이의 신청만 된다. 신청은 GM 신고 목록(종류 `appeal`)에 열린다 */
SW_TEST_CASE( AccountServiceTest, SuspendedAccountCanOnlyAppeal )
{
    AccountServiceFixture fixture;
    const int32           client    = fixture.addClient();
    const AccountID       accountID = fixture.registerAccount( client, "alice_01" );
    AccountServiceTestUtil::suspend( fixture._pRig->_database, accountID, ServiceSanctionState::kPermanent );

    (void)fixture.getAccount( client ).login( "alice_01", kPassword );
    SW_REQUIRE_TRUE( fixture.take( client )._result == LoginResult::AccountSuspended );
    SW_EXPECT_FALSE( fixture.getAccount( client ).isLoggedIn() );
    (void)fixture.getAccount( client ).listLinks();
    SW_EXPECT_EQUAL( OnlineError::kUnauthenticated, fixture.take( client )._errorCode );
    (void)fixture.getAccount( client ).issueGameTicket( "game-1" );
    SW_EXPECT_EQUAL( OnlineError::kUnauthenticated, fixture.take( client )._errorCode );

    (void)fixture.getAccount( client ).readSanctions();
    const AccountClientReply read = fixture.take( client );
    SW_REQUIRE_TRUE( read._result == LoginResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), read._listSanction.size() );
    SW_EXPECT_TRUE( read._listSanction[0]._type == ServiceSanctionType::Suspend );
    SW_EXPECT_EQUAL( 0, read._listSanction[0]._appealCount );
    SW_EXPECT_EQUAL( 2, read._maxAppealCount );

    (void)fixture.getAccount( client ).submitAppeal( ServiceSanctionType::Suspend, "please review" );
    const AccountClientReply submitted = fixture.take( client );
    SW_REQUIRE_TRUE( submitted._result == LoginResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), submitted._listSanction.size() );
    SW_EXPECT_EQUAL( 1, submitted._listSanction[0]._appealCount );

    vector<ServiceReport> listReport;
    string                nextCursor;
    SW_REQUIRE_TRUE( ServiceReportStore::listReports( fixture._pRig->_database, true, string_view{}, 8, listReport, nextCursor ) == ServiceStoreResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), listReport.size() );
    SW_EXPECT_EQUAL( string( "appeal" ), listReport[0]._category );
    SW_EXPECT_EQUAL( string( "suspend" ), listReport[0]._reason );
    SW_EXPECT_EQUAL( accountID, listReport[0]._targetID );
}

/** @brief [AccountServiceTest] 이의 신청은 제재마다 상한까지다 — 다시 접속해도 센 값이 남는다. 걸려 있지 않은 종류는 `NotSanctioned` 다 */
SW_TEST_CASE( AccountServiceTest, AppealCountIsCapped )
{
    AccountServiceFixture fixture;
    const int32           client    = fixture.addClient();
    const AccountID       accountID = fixture.registerAccount( client, "alice_01" );
    AccountServiceTestUtil::suspend( fixture._pRig->_database, accountID, ServiceSanctionState::kPermanent );
    (void)fixture.getAccount( client ).login( "alice_01", kPassword );
    SW_REQUIRE_TRUE( fixture.take( client )._result == LoginResult::AccountSuspended );

    (void)fixture.getAccount( client ).submitAppeal( ServiceSanctionType::ChatMute, "not muted" );
    SW_EXPECT_TRUE( fixture.take( client )._result == LoginResult::NotSanctioned );
    for ( int32 index = 0; index < 2; ++index )
    {
        (void)fixture.getAccount( client ).submitAppeal( ServiceSanctionType::Suspend, "please review" );
        SW_EXPECT_TRUE( fixture.take( client )._result == LoginResult::Ok );
    }
    (void)fixture.getAccount( client ).submitAppeal( ServiceSanctionType::Suspend, "again" );
    SW_EXPECT_TRUE( fixture.take( client )._result == LoginResult::AppealLimitReached );

    const int32 second = fixture.addClient();
    (void)fixture.getAccount( second ).login( "alice_01", kPassword );
    SW_REQUIRE_TRUE( fixture.take( second )._result == LoginResult::AccountSuspended );
    (void)fixture.getAccount( second ).submitAppeal( ServiceSanctionType::Suspend, "again" );
    SW_EXPECT_TRUE( fixture.take( second )._result == LoginResult::AppealLimitReached );
}

/** @brief [AccountServiceTest] 자격을 확인하지 못한 연결(로그인한 적 없음, 틀린 비밀번호)은 이의 신청도 조회도 못 한다. 그사이 풀린 제재의 신청은 `NotSanctioned` 다 */
SW_TEST_CASE( AccountServiceTest, AppealNeedsAVerifiedCredential )
{
    AccountServiceFixture fixture;
    const int32           client    = fixture.addClient();
    const AccountID       accountID = fixture.registerAccount( client, "alice_01" );
    AccountServiceTestUtil::suspend( fixture._pRig->_database, accountID, ServiceSanctionState::kPermanent );

    (void)fixture.getAccount( client ).readSanctions();
    SW_EXPECT_EQUAL( OnlineError::kUnauthenticated, fixture.take( client )._errorCode );
    (void)fixture.getAccount( client ).login( "alice_01", "wrong-password" );
    SW_EXPECT_TRUE( fixture.take( client )._result == LoginResult::WrongCredentials );
    (void)fixture.getAccount( client ).submitAppeal( ServiceSanctionType::Suspend, "not mine" );
    SW_EXPECT_EQUAL( OnlineError::kUnauthenticated, fixture.take( client )._errorCode );

    (void)fixture.getAccount( client ).login( "alice_01", kPassword );
    SW_REQUIRE_TRUE( fixture.take( client )._result == LoginResult::AccountSuspended );
    AccountServiceTestUtil::suspend( fixture._pRig->_database, accountID, UnixMilliseconds{} );
    (void)fixture.getAccount( client ).submitAppeal( ServiceSanctionType::Suspend, "late" );
    SW_EXPECT_TRUE( fixture.take( client )._result == LoginResult::NotSanctioned );
}

SW_TEST_FILE_END()
