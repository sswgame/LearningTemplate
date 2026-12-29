// AccountClientTest: 계정 클라이언트(서버에서 온 바이트, 신뢰 경계): 응답의 잘림 · 다른 타입 · 깨진 몸, 공통 오류의 대응과 상세 몸(시도 제한 · 상점 주소), 토큰 · 신원의 바뀜,
// 재접속 동안 모은 요청과 그 결과, 끊김, 밀려남 알림, 보내기 전에 거절하는 범위 밖 값. 서버 쪽은 같은 프로토콜 항목의 가짜(`OnlineHostTestUtil` 루프백)라 어떤 몸이든 답할 수 있다.
// 진짜 서버와 잇는 길은 AccountServiceTest 가 본다. 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Core/Container/unordered_map.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountClient.h"
#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountProtocol.h"
#include "Game/Framework/Runtime/Online/Service/OnlineServiceClient.h"
#include "Game/Framework/Runtime/Online/Service/Server/OnlineServiceHost.h"

#include "Foundation/Network/Connection/NetSecurityDesc.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Online/Service/Server/OnlineCompletionTestUtil.h"
#include "Unit/Game/Framework/Runtime/Online/Service/Server/OnlineTestFixture.h"

SW_TEST_FILE_BEGIN( TestAccountClient )

using namespace sw;

namespace
{
    constexpr UnixMilliseconds kNow{ 1700000000000ll };
    constexpr AccountID        kAccountID = 42;
    constexpr uint64           kSessionID = 7;

    /** @brief 몸을 만듭니다. */
    struct AccountClientTestUtil
    {
        static vector<uint8> toBytes( const BitWriter& writer ) { return vector<uint8>( writer.getBytes().begin(), writer.getBytes().begin() + writer.getByteCount() ); }

        static LoginSessionToken makeToken( uint8 secretByte = 5 )
        {
            LoginSessionToken token;
            token._sessionID = kSessionID;
            for ( uint8& byte : token._secret.reveal() )
            {
                byte = secretByte;
            }
            return token;
        }

        static vector<uint8> makeGrantBody( LoginResult result, uint8 secretByte = 5, const utf8* pDisplayName = "alice", AccountID accountID = kAccountID )
        {
            AccountGrantReply reply;
            reply._grant._identity._accountID   = accountID;
            reply._grant._identity._displayName = pDisplayName;
            reply._grant._token                 = makeToken( secretByte );
            reply._result                       = result;
            BitWriter writer;
            SW_EXPECT_TRUE( AccountProtocol::MessageTypes::write( writer, reply ) );
            return toBytes( writer );
        }

        static vector<uint8> makeLinkBody()
        {
            AccountLinkReply reply;
            reply._summary._bHasCredential = SW_TRUE;
            BitWriter writer;
            SW_EXPECT_TRUE( AccountProtocol::MessageTypes::write( writer, reply ) );
            return toBytes( writer );
        }

        static vector<uint8> makeTicketBody()
        {
            AccountTicketReply reply;
            reply._ticket._expiresAt = kNow + Duration::fromMilliseconds( 1000 );
            BitWriter writer;
            SW_EXPECT_TRUE( AccountProtocol::MessageTypes::write( writer, reply ) );
            return toBytes( writer );
        }

        static vector<uint8> makeVarUintBody( uint64 value )
        {
            BitWriter writer;
            writer.writeVarUint( value );
            return toBytes( writer );
        }

        static vector<uint8> makeStoreURLBody( const utf8* pStoreURL )
        {
            AccountUpdateDetail detail;
            detail._storeURL = pStoreURL;
            BitWriter writer;
            SW_EXPECT_TRUE( AccountProtocol::MessageTypes::write( writer, detail ) );
            return toBytes( writer );
        }

        static BitWriter toWriter( const vector<uint8>& listByte )
        {
            BitWriter writer;
            if ( listByte.empty() == false )
                writer.writeBytes( listByte.data(), static_cast<int32>( listByte.size() ) );
            return writer;
        }
    };

    /** @brief 서버 쪽 가짜 — 메서드마다 정해 둔 몸이나 오류로 답합니다. `_bHold` 를 켜면 토큰만 들고 있다가 `answerHeld` 로 답합니다. */
    class FakeAccountService final : public IOnlineServerService
    {
    public:
        vector<uint16> _listMethod{};
        vector<uint8>  _detailBytes{};
        uint16         _errorCode{ OnlineError::kOk };
        uint8          _bHold : 1;

        FakeAccountService()
            : _bHold{ SW_FALSE }
        {
        }

        const OnlineProtocolEntry& getProtocol() const override { return AccountProtocol::kOnlineEntry; }
        bool                       isAnonymousMethod( uint16 method ) const override
        {
            (void)method;
            return true;
        }

        void setBody( uint16 method, vector<uint8> bytes ) { _mapMethodToBody[method] = std::move( bytes ); }

        void onServiceRequest( OnlineServiceHost& host, const OnlineCallContext& context, BitReader& body ) override
        {
            (void)body;
            _listMethod.push_back( context._method );
            _listHeld.push_back( HeldCall{ context._token, context._method } );
            if ( _bHold == SW_FALSE )
                answerHeld( host );
        }

        void answerHeld( OnlineServiceHost& host )
        {
            for ( const HeldCall& held : _listHeld )
            {
                if ( _errorCode != OnlineError::kOk )
                {
                    const BitWriter detail = AccountClientTestUtil::toWriter( _detailBytes );
                    (void)host.respondError( held._token, _errorCode, _detailBytes.empty() ? nullptr : &detail );
                    continue;
                }
                const auto bodyIt = _mapMethodToBody.find( held._method );
                (void)host.respondOk( held._token, AccountClientTestUtil::toWriter( bodyIt != _mapMethodToBody.end() ? bodyIt->second : vector<uint8>{} ), NetResponseRetention::Keep );
            }
            _listHeld.clear();
        }

    private:
        struct HeldCall
        {
            NetRequestToken _token;
            uint16          _method;
        };

        unordered_map<uint16, vector<uint8>> _mapMethodToBody{};
        vector<HeldCall>                     _listHeld{};
    };

    /** @brief 가짜 서버 + 연결 하나의 계정 클라이언트입니다. 선언 순서가 수명이다. @p pToken 이 있으면 Hello 뒤의 자동 재접속을 들고 멈춘 채로 선다. */
    struct AccountClientFixture
    {
        FakeAccountService      _service{};
        AccountClient           _account{};
        test::OnlineTestFixture _rig{ false };
        int32                   _clientIndex{ -1 };

        explicit AccountClientFixture( const LoginSessionToken* pToken = nullptr )
        {
            SW_EXPECT_TRUE( _rig._server._host.registerServerService( &_service ) );
            _rig._server.start();
            _clientIndex = _rig._clients.connect( _rig._server._port, { &_account } );
            _account.initialize( &getClient(), AccountClientInfo{} );
            if ( pToken != nullptr )
            {
                _account.setToken( *pToken );
                _service._bHold = SW_TRUE;
            }
            poll();
            SW_EXPECT_TRUE( getClient().isReady() );
        }

        OnlineServiceClient& getClient() { return _rig._clients.getClient( _clientIndex ); }

        void poll() { test::OnlineTestUtil::updateAll( { &_rig._server }, _rig._clients, test::OnlineTestClock{ kNow } ); }

        vector<AccountClientReply> takeAll()
        {
            poll();
            vector<AccountClientReply> listReply;
            (void)_account.pollReplies( listReply );
            return listReply;
        }

        AccountClientReply take()
        {
            vector<AccountClientReply> listReply = takeAll();
            return test::OnlineCompletionTestUtil::takeOnly( listReply );
        }

        /** @brief 서버가 Ok 와 토큰으로 답하는 로그인을 마칩니다. */
        void logIn()
        {
            _service.setBody( AccountProtocol::Table::getIDOf<AccountLoginMethod>(), AccountClientTestUtil::makeGrantBody( LoginResult::Ok ) );
            (void)_account.login( "alice", "password123" );
            SW_EXPECT_TRUE( take()._result == LoginResult::Ok );
            SW_EXPECT_TRUE( _account.isLoggedIn() );
        }
    };
} // namespace

/** @brief [AccountClientTest] 로그인 성공은 토큰 · 신원을 보관하고 로그인 상태가 된다. 요청 id 가 답과 같다 */
SW_TEST_CASE( AccountClientTest, LoginStoresTokenAndIdentity )
{
    AccountClientFixture fixture;
    SW_EXPECT_FALSE( fixture._account.isLoggedIn() );
    fixture._service.setBody( AccountProtocol::Table::getIDOf<AccountLoginMethod>(), AccountClientTestUtil::makeGrantBody( LoginResult::Ok ) );
    const uint64             requestID = fixture._account.login( "alice", "password123" );
    const AccountClientReply reply     = fixture.take();
    SW_EXPECT_EQUAL( requestID, reply._requestID );
    SW_EXPECT_TRUE( reply.isReplyOf<AccountLoginMethod>() );
    SW_EXPECT_TRUE( reply._result == LoginResult::Ok );
    SW_EXPECT_EQUAL( OnlineError::kOk, reply._errorCode );
    SW_EXPECT_TRUE( fixture._account.isLoggedIn() );
    SW_EXPECT_EQUAL( kSessionID, fixture._account.getToken()._sessionID );
    SW_EXPECT_EQUAL( kAccountID, fixture._account.getIdentity()._accountID );
}

/** @brief [AccountClientTest] 이쪽에서 연결을 닫아도 로그인 상태가 풀린다. 토큰은 남아 다시 연결하면 재접속에 쓴다 */
SW_TEST_CASE( AccountClientTest, LocalShutdownLogsOutButKeepsToken )
{
    AccountClientFixture fixture;
    fixture.logIn();
    fixture.getClient().shutdown();
    SW_EXPECT_FALSE( fixture._account.isLoggedIn() );
    SW_EXPECT_EQUAL( kSessionID, fixture._account.getToken()._sessionID );
}

/** @brief [AccountClientTest] 업무 결과가 실패면 토큰 · 로그인 상태를 바꾸지 않는다 */
SW_TEST_CASE( AccountClientTest, FailedLoginChangesNothing )
{
    AccountClientFixture fixture;
    fixture._service.setBody( AccountProtocol::Table::getIDOf<AccountLoginMethod>(), AccountClientTestUtil::makeGrantBody( LoginResult::WrongCredentials ) );
    (void)fixture._account.login( "alice", "wrong" );
    SW_EXPECT_TRUE( fixture.take()._result == LoginResult::WrongCredentials );
    SW_EXPECT_FALSE( fixture._account.isLoggedIn() );
    SW_EXPECT_TRUE( fixture._account.getToken().isEmpty() );
}

/** @brief [AccountClientTest] 성공 응답의 몸이 잘렸거나 깨졌으면 InvalidRequest 이고, 몸에 든 토큰을 믿지 않는다 */
SW_TEST_CASE( AccountClientTest, TruncatedOrJunkOkBodyIsRefused )
{
    AccountClientFixture fixture;
    const vector<uint8>  whole = AccountClientTestUtil::makeGrantBody( LoginResult::Ok );
    SW_REQUIRE_TRUE( whole.size() > 8 );
    vector<vector<uint8>> listBody;
    listBody.emplace_back();
    listBody.push_back( vector<uint8>( whole.begin(), whole.begin() + 1 ) );
    listBody.push_back( vector<uint8>( whole.begin(), whole.begin() + static_cast<ptrdiff_t>( whole.size() / 2 ) ) );
    listBody.push_back( vector<uint8>( whole.begin(), whole.end() - 1 ) );
    listBody.push_back( vector<uint8>( 32, uint8( 0xFF ) ) );
    for ( const vector<uint8>& body : listBody )
    {
        fixture._service.setBody( AccountProtocol::Table::getIDOf<AccountLoginMethod>(), body );
        (void)fixture._account.login( "alice", "password123" );
        const AccountClientReply reply = fixture.take();
        SW_EXPECT_TRUE( reply._result.hasError( OnlineError::kUnavailable ) ); // 같은 스키마 해시인데 못 읽은 몸은 기반이 일시 장애로 알린다(`OnlineProtocolClient::onResponse`)
        SW_EXPECT_EQUAL( OnlineError::kUnavailable, reply._errorCode );
        SW_EXPECT_FALSE( fixture._account.isLoggedIn() );
        SW_EXPECT_TRUE( fixture._account.getToken().isEmpty() );
    }
}

/** @brief [AccountClientTest] 그 요청의 타입이 아닌 몸(메서드와 타입의 짝이 어긋남)은 스키마 해시 머리로 걸러 공통 범주 kUnavailable 이다. 티켓 · 연동 목록도 같다 */
SW_TEST_CASE( AccountClientTest, BodyOfAnotherTypeIsRefused )
{
    AccountClientFixture fixture;
    fixture._service.setBody( AccountProtocol::Table::getIDOf<AccountLoginMethod>(), AccountClientTestUtil::makeTicketBody() );
    (void)fixture._account.login( "alice", "password123" );
    SW_EXPECT_TRUE( fixture.take()._result.hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_FALSE( fixture._account.isLoggedIn() );

    fixture._service.setBody( AccountProtocol::Table::getIDOf<AccountIssueGameTicketMethod>(), AccountClientTestUtil::makeGrantBody( LoginResult::Ok ) );
    (void)fixture._account.issueGameTicket( "game" );
    const AccountClientReply ticket = fixture.take();
    SW_EXPECT_TRUE( ticket._result.hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_EQUAL( int64( 0 ), ticket._ticket._expiresAt.count() );

    fixture._service.setBody( AccountProtocol::Table::getIDOf<AccountListLinksMethod>(), AccountClientTestUtil::makeGrantBody( LoginResult::Ok ) );
    (void)fixture._account.listLinks();
    SW_EXPECT_TRUE( fixture.take()._result.hasError( OnlineError::kUnavailable ) );
}

/** @brief [AccountClientTest] 티켓 · 연동 목록 응답은 자기 칸에 담는다 */
SW_TEST_CASE( AccountClientTest, TicketAndLinkRepliesFillTheirProperties )
{
    AccountClientFixture fixture;
    fixture._service.setBody( AccountProtocol::Table::getIDOf<AccountIssueGameTicketMethod>(), AccountClientTestUtil::makeTicketBody() );
    (void)fixture._account.issueGameTicket( "game" );
    SW_EXPECT_TRUE( fixture.take()._ticket._expiresAt == kNow + Duration::fromMilliseconds( 1000 ) );

    fixture._service.setBody( AccountProtocol::Table::getIDOf<AccountListLinksMethod>(), AccountClientTestUtil::makeLinkBody() );
    (void)fixture._account.listLinks();
    SW_EXPECT_TRUE( fixture.take()._linkSummary._bHasCredential == SW_TRUE );
}

/** @brief [AccountClientTest] 공통 오류는 결과에도 같은 범주로 남는다(업무 결과로 바꾸지 않는다). `_errorCode` 는 받은 그대로다 */
SW_TEST_CASE( AccountClientTest, ErrorCodesStayCommonCategories )
{
    AccountClientFixture fixture;
    const uint16         arrErrorCode[] = { OnlineError::kRateLimited, OnlineError::kUpdateRequired, OnlineError::kVersionMismatch, OnlineError::kUnauthenticated, OnlineError::kInvalidRequest,
                                            OnlineError::kUnavailable, OnlineError::kForbidden, OnlineError::kNotFound, OnlineError::kInternal, uint16( 999 ) };
    for ( const uint16 errorCode : arrErrorCode )
    {
        fixture._service._errorCode = errorCode;
        (void)fixture._account.login( "alice", "password123" );
        const AccountClientReply reply = fixture.take();
        SW_EXPECT_TRUE( reply._result.hasError( errorCode ) );
        SW_EXPECT_FALSE( reply._result == LoginResult::Ok );
        SW_EXPECT_EQUAL( errorCode, reply._errorCode );
        SW_EXPECT_FALSE( fixture._account.isLoggedIn() );
    }
}

/** @brief [AccountClientTest] 시도 제한의 상세 몸: 기다릴 시간을 읽는다. 없거나 잘렸거나 int64 를 넘는 값이면 0 이다(음수로 감기지 않는다) */
SW_TEST_CASE( AccountClientTest, RateLimitDetailIsBounded )
{
    AccountClientFixture fixture;
    fixture._service._errorCode = OnlineError::kRateLimited;

    fixture._service._detailBytes = AccountClientTestUtil::makeVarUintBody( 1500 );
    (void)fixture._account.login( "alice", "password123" );
    SW_EXPECT_TRUE( fixture.take()._grant._retryAfter == sw::Duration::fromMilliseconds( 1500 ) );

    fixture._service._detailBytes.clear();
    (void)fixture._account.login( "alice", "password123" );
    SW_EXPECT_TRUE( fixture.take()._grant._retryAfter == sw::Duration::fromMilliseconds( 0 ) );

    fixture._service._detailBytes = AccountClientTestUtil::makeVarUintBody( 0xFFFFFFFFFFFFFFFFull );
    (void)fixture._account.login( "alice", "password123" );
    const AccountClientReply overflowed = fixture.take();
    SW_EXPECT_TRUE( overflowed._result.hasError( OnlineError::kRateLimited ) );
    SW_EXPECT_TRUE( overflowed._grant._retryAfter == sw::Duration::fromMilliseconds( 0 ) );

    fixture._service._detailBytes = { 0xFF };
    (void)fixture._account.login( "alice", "password123" );
    SW_EXPECT_TRUE( fixture.take()._grant._retryAfter == sw::Duration::fromMilliseconds( 0 ) );
}

/** @brief [AccountClientTest] 업데이트 필요의 상세 몸: 상점 주소를 읽고, 없거나 깨졌으면 결과는 그대로 주소만 빈다 */
SW_TEST_CASE( AccountClientTest, UpdateDetailIsOptional )
{
    AccountClientFixture fixture;
    fixture._service._errorCode = OnlineError::kUpdateRequired;

    fixture._service._detailBytes = AccountClientTestUtil::makeStoreURLBody( "https://store.example/x" );
    (void)fixture._account.login( "alice", "password123" );
    SW_EXPECT_EQUAL( string( "https://store.example/x" ), fixture.take()._grant._storeURL );

    for ( const vector<uint8>& detail : { vector<uint8>{}, vector<uint8>( 16, uint8( 0xFF ) ) } )
    {
        fixture._service._detailBytes = detail;
        (void)fixture._account.login( "alice", "password123" );
        const AccountClientReply reply = fixture.take();
        SW_EXPECT_TRUE( reply._result.hasError( OnlineError::kUpdateRequired ) );
        SW_EXPECT_TRUE( reply._grant._storeURL.empty() );
    }
}

/** @brief [AccountClientTest] 토큰 없는 재접속은 보내지 않고 바로 InvalidToken 이다 */
SW_TEST_CASE( AccountClientTest, ResumeWithoutTokenIsNotSent )
{
    AccountClientFixture fixture;
    const uint64         requestID = fixture._account.resume();
    SW_EXPECT_NOT_EQUAL( uint64( 0 ), requestID );
    const AccountClientReply reply = fixture.take();
    SW_EXPECT_EQUAL( requestID, reply._requestID );
    SW_EXPECT_TRUE( reply._result == LoginResult::InvalidToken );
    SW_EXPECT_TRUE( fixture._service._listMethod.empty() );
}

/** @brief [AccountClientTest] 재접속 결과: 토큰이 죽었다는 답(InvalidToken · Expired · Revoked)만 토큰을 버린다. 저장소 오류 · 깨진 몸은 토큰을 지켜 다시 시도하게 한다 */
SW_TEST_CASE( AccountClientTest, ResumeDropsTokenOnlyWhenDead )
{
    AccountClientFixture fixture;
    fixture.logIn();
    fixture._service._errorCode = OnlineError::kUnavailable; // 저장소 장애는 공통 범주로 온다
    (void)fixture._account.resume();
    SW_EXPECT_TRUE( fixture.take()._result.hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_FALSE( fixture._account.getToken().isEmpty() );
    fixture._service._errorCode = OnlineError::kOk;

    fixture._service.setBody( AccountProtocol::Table::getIDOf<AccountResumeMethod>(), vector<uint8>{ 1, 2, 3 } );
    (void)fixture._account.resume();
    SW_EXPECT_TRUE( fixture.take()._result.hasError( OnlineError::kUnavailable ) ); // 못 읽은 몸
    SW_EXPECT_FALSE( fixture._account.getToken().isEmpty() );

    for ( LoginResult dead : { LoginResult::InvalidToken, LoginResult::Expired, LoginResult::Revoked } )
    {
        fixture._account.setToken( AccountClientTestUtil::makeToken() );
        fixture._service.setBody( AccountProtocol::Table::getIDOf<AccountResumeMethod>(), AccountClientTestUtil::makeGrantBody( dead ) );
        (void)fixture._account.resume();
        SW_EXPECT_TRUE( fixture.take()._result == dead );
        SW_EXPECT_TRUE( fixture._account.getToken().isEmpty() );
    }
}

/** @brief [AccountClientTest] 재접속 성공은 서버가 준 새 비밀로 토큰을 갈아 끼운다 */
SW_TEST_CASE( AccountClientTest, ResumeReplacesTheSecret )
{
    AccountClientFixture fixture;
    fixture.logIn();
    fixture._service.setBody( AccountProtocol::Table::getIDOf<AccountResumeMethod>(), AccountClientTestUtil::makeGrantBody( LoginResult::Ok, 9 ) );
    (void)fixture._account.resume();
    SW_EXPECT_TRUE( fixture.take()._result == LoginResult::Ok );
    SW_EXPECT_EQUAL( uint8( 9 ), fixture._account.getToken()._secret.reveal()[0] );
}

/** @brief [AccountClientTest] Hello 뒤 자동 재접속: 세션 요청을 보류해 모았다가, 성공하면 순서대로 보내고 보류를 푼다. 다른 키트의 요청도 그때 나간다 */
SW_TEST_CASE( AccountClientTest, AutoResumeHoldsSessionRequestsUntilItSucceeds )
{
    const LoginSessionToken token = AccountClientTestUtil::makeToken();
    AccountClientFixture    fixture( &token );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._service._listMethod.size() );
    SW_EXPECT_EQUAL( AccountProtocol::Table::getIDOf<AccountResumeMethod>(), fixture._service._listMethod[0] );
    SW_EXPECT_TRUE( fixture.getClient().isHoldingSessionRequests() );

    const uint64 listRequestID = fixture._account.listLinks();
    fixture._rig._clients.login( fixture._clientIndex, kAccountID ); // 다른 영역(테스트 로그인) — 문 앞에서 기다린다
    fixture.poll();
    SW_EXPECT_EQUAL( size_t( 1 ), fixture._service._listMethod.size() );

    fixture._service.setBody( AccountProtocol::Table::getIDOf<AccountResumeMethod>(), AccountClientTestUtil::makeGrantBody( LoginResult::Ok, 9 ) );
    fixture._service.setBody( AccountProtocol::Table::getIDOf<AccountListLinksMethod>(), AccountClientTestUtil::makeLinkBody() );
    fixture._service._bHold = SW_FALSE;
    fixture._service.answerHeld( fixture._rig._server._host );

    const vector<AccountClientReply> listReply = fixture.takeAll();
    SW_REQUIRE_EQUAL( size_t( 2 ), listReply.size() );
    SW_EXPECT_TRUE( listReply[0].isReplyOf<AccountResumeMethod>() );
    SW_EXPECT_TRUE( listReply[0]._bAutomatic == SW_TRUE );
    SW_EXPECT_EQUAL( listRequestID, listReply[1]._requestID );
    SW_EXPECT_TRUE( listReply[1]._result == LoginResult::Ok );
    SW_EXPECT_TRUE( fixture._account.isLoggedIn() );
    SW_EXPECT_FALSE( fixture.getClient().isHoldingSessionRequests() );
    StreamConnectionHandle connection;
    SW_EXPECT_TRUE( fixture._rig._server._host.tryGetConnection( kAccountID, connection ) ); // 문 뒤의 테스트 로그인이 닿았다
}

/** @brief [AccountClientTest] 자동 재접속이 저장소 오류로 지면 모은 요청도 같은 범주(kUnavailable)로 끝난다 — 산 세션을 "로그인 안 됨" 으로 알리지 않는다. 보류는 풀린다 */
SW_TEST_CASE( AccountClientTest, DeferredRequestsEndWithTheResumeResult )
{
    const LoginSessionToken token = AccountClientTestUtil::makeToken();
    AccountClientFixture    fixture( &token );
    const uint64            listRequestID = fixture._account.listLinks();
    const uint64            ticketID      = fixture._account.issueGameTicket( "game" );

    fixture._service._errorCode = OnlineError::kUnavailable;
    fixture._service._bHold     = SW_FALSE;
    fixture._service.answerHeld( fixture._rig._server._host );

    const vector<AccountClientReply> listReply = fixture.takeAll();
    SW_REQUIRE_EQUAL( size_t( 3 ), listReply.size() );
    SW_EXPECT_TRUE( listReply[0]._result.hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_EQUAL( listRequestID, listReply[1]._requestID );
    SW_EXPECT_TRUE( listReply[1]._result.hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_EQUAL( ticketID, listReply[2]._requestID );
    SW_EXPECT_TRUE( listReply[2]._result.hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_FALSE( fixture._account.getToken().isEmpty() );
    SW_EXPECT_FALSE( fixture.getClient().isHoldingSessionRequests() );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture._service._listMethod.size() ); // 모은 요청은 나가지 않았다
}

/** @brief [AccountClientTest] 자동 재접속이 죽은 토큰으로 지면 토큰을 버리고 모은 요청은 "로그인 안 됨"(kUnauthenticated)으로 끝난다 */
SW_TEST_CASE( AccountClientTest, DeadTokenEndsDeferredRequests )
{
    const LoginSessionToken token = AccountClientTestUtil::makeToken();
    AccountClientFixture    fixture( &token );
    (void)fixture._account.logout();

    fixture._service.setBody( AccountProtocol::Table::getIDOf<AccountResumeMethod>(), AccountClientTestUtil::makeGrantBody( LoginResult::Expired ) );
    fixture._service._bHold = SW_FALSE;
    fixture._service.answerHeld( fixture._rig._server._host );

    const vector<AccountClientReply> listReply = fixture.takeAll();
    SW_REQUIRE_EQUAL( size_t( 2 ), listReply.size() );
    SW_EXPECT_TRUE( listReply[0]._result == LoginResult::Expired );
    SW_EXPECT_TRUE( listReply[1].isReplyOf<AccountLogoutMethod>() );
    SW_EXPECT_TRUE( listReply[1]._result.hasError( OnlineError::kUnauthenticated ) );
    SW_EXPECT_TRUE( fixture._account.getToken().isEmpty() );
    SW_EXPECT_FALSE( fixture._account.isLoggedIn() );
}

/** @brief [AccountClientTest] 재접속 도중 끊기면 재접속과 모은 요청이 모두 kUnavailable 로 끝난다(멈춰 있지 않다). 토큰은 다음 연결을 위해 남는다 */
SW_TEST_CASE( AccountClientTest, DisconnectDuringResumeFinishesEverything )
{
    const LoginSessionToken token = AccountClientTestUtil::makeToken();
    AccountClientFixture    fixture( &token );
    (void)fixture._account.listLinks();
    fixture._rig._clients.drop( fixture._clientIndex );

    const vector<AccountClientReply> listReply = fixture.takeAll();
    SW_REQUIRE_EQUAL( size_t( 2 ), listReply.size() );
    SW_EXPECT_TRUE( listReply[0].isReplyOf<AccountResumeMethod>() );
    SW_EXPECT_TRUE( listReply[0]._result.hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_EQUAL( OnlineError::kUnavailable, listReply[0]._errorCode );
    SW_EXPECT_TRUE( listReply[1]._result.hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_FALSE( fixture._account.getToken().isEmpty() );
}

/** @brief [AccountClientTest] 로그아웃 · 탈퇴 성공만 토큰을 버린다. 실패한 로그아웃은 세션을 그대로 둔다 */
SW_TEST_CASE( AccountClientTest, LogoutAndDeletionDropTheToken )
{
    AccountClientFixture fixture;
    fixture.logIn();
    fixture._service.setBody( AccountProtocol::Table::getIDOf<AccountLogoutMethod>(), AccountClientTestUtil::makeGrantBody( LoginResult::InvalidToken ) );
    (void)fixture._account.logout();
    SW_EXPECT_TRUE( fixture.take()._result == LoginResult::InvalidToken );
    SW_EXPECT_TRUE( fixture._account.isLoggedIn() );
    SW_EXPECT_FALSE( fixture._account.getToken().isEmpty() );

    fixture._service.setBody( AccountProtocol::Table::getIDOf<AccountLogoutMethod>(), AccountClientTestUtil::makeGrantBody( LoginResult::Ok ) );
    (void)fixture._account.logout();
    SW_EXPECT_TRUE( fixture.take()._result == LoginResult::Ok );
    SW_EXPECT_FALSE( fixture._account.isLoggedIn() );
    SW_EXPECT_TRUE( fixture._account.getToken().isEmpty() );

    fixture.logIn();
    fixture._service.setBody( AccountProtocol::Table::getIDOf<AccountRequestDeletionMethod>(), AccountClientTestUtil::makeGrantBody( LoginResult::WrongCredentials ) );
    (void)fixture._account.requestDeletion( "wrong pass!" );
    SW_EXPECT_TRUE( fixture.take()._result == LoginResult::WrongCredentials );
    SW_EXPECT_TRUE( fixture._account.isLoggedIn() ); // 틀린 비밀번호는 서버 세션을 살려 두므로 클라이언트도 로그인 상태를 지키지 않는다
    SW_EXPECT_FALSE( fixture._account.getToken().isEmpty() );

    fixture._service.setBody( AccountProtocol::Table::getIDOf<AccountRequestDeletionMethod>(), AccountClientTestUtil::makeGrantBody( LoginResult::Ok ) );
    (void)fixture._account.requestDeletion( "password123" );
    SW_EXPECT_TRUE( fixture.take()._result == LoginResult::Ok );
    SW_EXPECT_FALSE( fixture._account.isLoggedIn() );
    SW_EXPECT_TRUE( fixture._account.getToken().isEmpty() );
}

/** @brief [AccountClientTest] 다른 계정으로 로그인하면 키트에 계정 전환을 알린다. 같은 계정의 다시 로그인에는 알리지 않는다 */
SW_TEST_CASE( AccountClientTest, AnotherAccountNotifiesKits )
{
    AccountClientFixture fixture;
    fixture.logIn();
    fixture._service.setBody( AccountProtocol::Table::getIDOf<AccountLogoutMethod>(), AccountClientTestUtil::makeGrantBody( LoginResult::Ok ) );
    (void)fixture._account.logout();
    SW_EXPECT_TRUE( fixture.take()._result == LoginResult::Ok );
    fixture.logIn();
    SW_EXPECT_EQUAL( 0u, fixture._account.getAccountRevision() );

    fixture._service.setBody( AccountProtocol::Table::getIDOf<AccountLoginMethod>(), AccountClientTestUtil::makeGrantBody( LoginResult::Ok, 5, "bob", kAccountID + 1 ) );
    (void)fixture._account.login( "bob", "password123" );
    SW_EXPECT_TRUE( fixture.take()._result == LoginResult::Ok );
    SW_EXPECT_EQUAL( 1u, fixture._account.getAccountRevision() );
}

/** @brief [AccountClientTest] 연동 성공은 신원만 갈아 끼우고 토큰은 그대로다(연동 응답은 토큰을 싣지 않는다) */
SW_TEST_CASE( AccountClientTest, LinkUpdatesIdentityOnly )
{
    AccountClientFixture fixture;
    fixture.logIn();
    fixture._service.setBody( AccountProtocol::Table::getIDOf<AccountLinkCredentialMethod>(), AccountClientTestUtil::makeGrantBody( LoginResult::Ok, 9, "renamed" ) );
    (void)fixture._account.linkCredential( "renamed", "password123" );
    SW_EXPECT_TRUE( fixture.take()._result == LoginResult::Ok );
    SW_EXPECT_EQUAL( string( "renamed" ), fixture._account.getIdentity()._displayName );
    SW_EXPECT_EQUAL( uint8( 5 ), fixture._account.getToken()._secret.reveal()[0] );
}

/** @brief [AccountClientTest] 밀려남 알림: 토큰을 버리고 이유 · 사유 코드를 이벤트로 낸다. 깨진 몸 · 모르는 종류는 무시하고 세션을 지킨다 */
SW_TEST_CASE( AccountClientTest, RevokedPush )
{
    AccountClientFixture fixture;
    fixture.logIn();
    fixture._rig._clients.login( fixture._clientIndex, kAccountID );
    fixture.poll();
    OnlineServiceHost& host = fixture._rig._server._host;

    const BitWriter junk = AccountClientTestUtil::toWriter( vector<uint8>( 8, uint8( 0xFF ) ) );
    SW_EXPECT_TRUE( host.sendPush( kAccountID, AccountProtocol::Table::getPushTypeOf<AccountRevokedPush>(), junk ) );
    SW_EXPECT_TRUE( host.sendPush( kAccountID, AccountProtocol::Table::getPushTypeOf<AccountRevokedPush>(), BitWriter{} ) );
    AccountRevokedPush push;
    push._reasonCode = "ban.spam";
    push._reason     = LoginRevokeReason::Sanctioned;
    BitWriter body;
    SW_REQUIRE_TRUE( AccountProtocol::MessageTypes::write( body, push ) );
    SW_EXPECT_TRUE( host.sendPush( kAccountID, static_cast<uint16>( AccountProtocol::Table::getPushTypeOf<AccountRevokedPush>() + 1 ), body ) );
    fixture.poll();
    vector<AccountRevokedPush> listEvent;
    SW_EXPECT_EQUAL( 0, fixture._account.pollEvents( listEvent ) );
    SW_EXPECT_TRUE( fixture._account.isLoggedIn() );
    SW_EXPECT_FALSE( fixture._account.getToken().isEmpty() );

    SW_EXPECT_TRUE( host.sendPush( kAccountID, AccountProtocol::Table::getPushTypeOf<AccountRevokedPush>(), body ) );
    fixture.poll();
    SW_REQUIRE_EQUAL( 1, fixture._account.pollEvents( listEvent ) );
    SW_EXPECT_EQUAL( string( "ban.spam" ), listEvent[0]._reasonCode );
    SW_EXPECT_TRUE( listEvent[0]._reason == LoginRevokeReason::Sanctioned );
    SW_EXPECT_FALSE( fixture._account.isLoggedIn() );
    SW_EXPECT_TRUE( fixture._account.getToken().isEmpty() );
    SW_EXPECT_EQUAL( 0, fixture._account.pollEvents( listEvent ) ); // 꺼낸 이벤트는 다시 나오지 않는다
}

/** @brief [AccountClientTest] 범위 밖 값(상한을 넘는 이름 · 서버 id)은 보내지 않고 kInvalidRequest 로 끝난다. 재접속 중의 세션 요청도 몸을 먼저 쓰므로 같다 */
SW_TEST_CASE( AccountClientTest, OutOfRangeRequestIsNotSent )
{
    SW_EXPECT_LOG( "OnlineProtocol.MessageOutOfRange" );
    const string tooLong( static_cast<size_t>( LoginConstant::kMaxLoginNameWireSize ) + 1, 'a' );
    {
        AccountClientFixture     fixture;
        const uint64             requestID = fixture._account.login( tooLong, "password123" );
        const AccountClientReply reply     = fixture.take();
        SW_EXPECT_EQUAL( requestID, reply._requestID );
        SW_EXPECT_TRUE( reply._result.hasError( OnlineError::kInvalidRequest ) );
        SW_EXPECT_EQUAL( OnlineError::kInvalidRequest, reply._errorCode );
        SW_EXPECT_TRUE( fixture._service._listMethod.empty() );

        (void)fixture._account.issueGameTicket( string( static_cast<size_t>( LoginConstant::kMaxServerIDSize ) + 1, 's' ) );
        SW_EXPECT_TRUE( fixture.take()._result.hasError( OnlineError::kInvalidRequest ) );
        SW_EXPECT_TRUE( fixture._service._listMethod.empty() );
    }
    const LoginSessionToken token = AccountClientTestUtil::makeToken();
    AccountClientFixture    resuming( &token );
    (void)resuming._account.issueGameTicket( string( static_cast<size_t>( LoginConstant::kMaxServerIDSize ) + 1, 's' ) );
    SW_EXPECT_TRUE( resuming.take()._result.hasError( OnlineError::kInvalidRequest ) ); // 재접속을 기다리지 않는다
}

/** @brief [AccountClientTest] 접속 자격: 티켓과 비밀을 그대로 옮기고 티켓 길이를 적는다 */
SW_TEST_CASE( AccountClientTest, ConnectCredentialsCopyTheTicket )
{
    NetGameTicket ticket;
    ticket._arrToken[0]                                     = 11;
    ticket._arrToken[NetGameTicket::kTokenSize - 1]         = 12;
    ticket._secret.reveal()[0]                              = 21;
    ticket._secret.reveal()[NetGameTicket::kSecretSize - 1] = 22;
    NetConnectCredentials credentials;
    AccountClient::makeConnectCredentials( ticket, credentials );
    SW_EXPECT_EQUAL( NetGameTicket::kTokenSize, credentials._tokenSize );
    SW_EXPECT_EQUAL( uint8( 11 ), credentials._arrToken[0] );
    SW_EXPECT_EQUAL( uint8( 12 ), credentials._arrToken[NetGameTicket::kTokenSize - 1] );
    SW_EXPECT_EQUAL( uint8( 21 ), credentials._secret._arrByte[0] );
    SW_EXPECT_EQUAL( uint8( 22 ), credentials._secret._arrByte[NetGameTicket::kSecretSize - 1] );
}

SW_TEST_FILE_END()
