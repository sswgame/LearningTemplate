#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountClient.h"

#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountProtocol.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Service/OnlineClientFactory.h"
#include "Game/Framework/Runtime/Online/Service/OnlineSessionSubsystem.h"

#include "Foundation/Network/Connection/NetSecurityDesc.h"

namespace sw
{
    namespace
    {
        struct AccountClientInternal
        {
            static bool isGrantOperation( AccountMethodID operation )
            {
                return operation == AccountMethodID::Login || operation == AccountMethodID::GuestLogin ||
                       operation == AccountMethodID::PlatformLogin || operation == AccountMethodID::Resume;
            }

            /** @brief 계정 클라이언트는 로그인에 빌드 글 · 플랫폼을 싣는다. */
            static unique_ptr<OnlineClientService> create( OnlineServiceClient& client, const OnlineSessionDesc& info )
            {
                AccountClientInfo clientInfo;
                clientInfo._build                 = info._gameBuild;
                clientInfo._platform              = info._platform;
                unique_ptr<AccountClient> pClient = make_unique<AccountClient>();
                pClient->initialize( &client, clientInfo );
                return pClient;
            }
        };
    } // namespace

    string AccountClientReply::describeFailure() const
    {
        StringBuilder<constant::buffer::kMax256> builder;
        builder.appendFormat( "error %#, result %#", static_cast<int32>( _errorCode ), static_cast<int32>( _result._result ) );
        return builder.toString();
    }

    AccountClient::AccountClient()
        : _replyBuffer{}
        , _eventBuffer{}
        , _clientInfo{}
        , _identity{}
        , _token{}
        , _bLoggedIn{ SW_FALSE }
        , _bResuming{ SW_FALSE }
        , _bAutomaticResume{ SW_FALSE }
    {
    }

    OnlineSessionSubsystem* AccountClient::findSignedSession()
    {
        OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
        const AccountClient* const    pAccount = pSession != nullptr ? pSession->find<AccountClient>() : nullptr;
        return pAccount != nullptr && pAccount->isLoggedIn() ? pSession : nullptr;
    }

    void AccountClient::initialize( OnlineServiceClient* pClient, const AccountClientInfo& clientInfo )
    {
        OnlineProtocolClient::initialize( pClient );
        _clientInfo = clientInfo;
    }

    uint64 AccountClient::registerAccount( string_view loginName, const SecretText& password )
    {
        return call<AccountMethod::Register>( AccountCredentialRequest{ string( loginName ), password },
                                              SW_DELEGATE_METHOD( OnlineReplyDelegate<AccountMethod::Register>, &AccountClient::onGrantReply, this ) );
    }

    uint64 AccountClient::login( string_view loginName, const SecretText& password )
    {
        return call<AccountMethod::Login>( AccountLoginRequest{ string( loginName ), password, _clientInfo }, SW_DELEGATE_METHOD( OnlineReplyDelegate<AccountMethod::Login>, &AccountClient::onGrantReply, this ) );
    }

    uint64 AccountClient::guestLogin( const uint8 ( &arrDeviceSecret )[LoginConstant::kDeviceSecretSize] )
    {
        AccountGuestLoginRequest request;
        Memory::copy( request._deviceSecret.reveal(), arrDeviceSecret, LoginConstant::kDeviceSecretSize );
        request._clientInfo = _clientInfo;
        return call<AccountMethod::GuestLogin>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<AccountMethod::GuestLogin>, &AccountClient::onGrantReply, this ) );
    }

    uint64 AccountClient::platformLogin( string_view provider, const SecretBuffer& ticket )
    {
        return call<AccountMethod::PlatformLogin>( AccountPlatformRequest{ string( provider ), SecretBytes( ticket.data(), ticket.size() ), _clientInfo },
                                                   SW_DELEGATE_METHOD( OnlineReplyDelegate<AccountMethod::PlatformLogin>, &AccountClient::onGrantReply, this ) );
    }

    uint64 AccountClient::resume()
    {
        if ( _token.isEmpty() )
        {
            _replyBuffer.push( AccountClientReply{} );
            AccountClientReply& reply = _replyBuffer.getLast();
            reply._requestID          = allocateRequestID();
            reply._operation          = AccountMethodID::Resume;
            reply._result             = LoginResult::InvalidToken;
            return reply._requestID;
        }
        return sendResume( false );
    }

    uint64 AccountClient::logout()
    {
        return call<AccountMethod::Logout>( SW_DELEGATE_METHOD( OnlineReplyDelegate<AccountMethod::Logout>, &AccountClient::onGrantReply, this ) );
    }

    uint64 AccountClient::linkCredential( string_view loginName, const SecretText& password )
    {
        return call<AccountMethod::LinkCredential>( AccountCredentialRequest{ string( loginName ), password },
                                                    SW_DELEGATE_METHOD( OnlineReplyDelegate<AccountMethod::LinkCredential>, &AccountClient::onGrantReply, this ) );
    }

    uint64 AccountClient::linkPlatform( string_view provider, const SecretBuffer& ticket, const SecretText& password )
    {
        return call<AccountMethod::LinkPlatform>( AccountLinkPlatformRequest{ string( provider ), SecretBytes( ticket.data(), ticket.size() ), password },
                                                  SW_DELEGATE_METHOD( OnlineReplyDelegate<AccountMethod::LinkPlatform>, &AccountClient::onGrantReply, this ) );
    }

    uint64 AccountClient::issueGameTicket( string_view serverID )
    {
        return call<AccountMethod::IssueGameTicket>( AccountGameTicketRequest{ string( serverID ) }, SW_DELEGATE_METHOD( OnlineReplyDelegate<AccountMethod::IssueGameTicket>, &AccountClient::onTicketReply, this ) );
    }

    uint64 AccountClient::unlinkPlatform( string_view provider )
    {
        return call<AccountMethod::UnlinkPlatform>( AccountProviderRequest{ string( provider ) }, SW_DELEGATE_METHOD( OnlineReplyDelegate<AccountMethod::UnlinkPlatform>, &AccountClient::onGrantReply, this ) );
    }

    uint64 AccountClient::listLinks()
    {
        return call<AccountMethod::ListLinks>( SW_DELEGATE_METHOD( OnlineReplyDelegate<AccountMethod::ListLinks>, &AccountClient::onLinkReply, this ) );
    }

    uint64 AccountClient::requestDeletion( const SecretText& password )
    {
        return call<AccountMethod::RequestDeletion>( AccountDeletionRequest{ password }, SW_DELEGATE_METHOD( OnlineReplyDelegate<AccountMethod::RequestDeletion>, &AccountClient::onGrantReply, this ) );
    }

    uint64 AccountClient::cancelDeletion()
    {
        return call<AccountMethod::CancelDeletion>( SW_DELEGATE_METHOD( OnlineReplyDelegate<AccountMethod::CancelDeletion>, &AccountClient::onGrantReply, this ) );
    }

    uint64 AccountClient::issueLoginNonce()
    {
        return call<AccountMethod::IssueLoginNonce>( SW_DELEGATE_METHOD( OnlineReplyDelegate<AccountMethod::IssueLoginNonce>, &AccountClient::onNonceReply, this ) );
    }

    uint64 AccountClient::submitAppeal( ServiceSanctionType type, string_view text )
    {
        return call<AccountMethod::SubmitAppeal>( AccountAppealRequest{ string( text ), type }, SW_DELEGATE_METHOD( OnlineReplyDelegate<AccountMethod::SubmitAppeal>, &AccountClient::onSanctionReply, this ) );
    }

    uint64 AccountClient::readSanctions()
    {
        return call<AccountMethod::ReadSanctions>( SW_DELEGATE_METHOD( OnlineReplyDelegate<AccountMethod::ReadSanctions>, &AccountClient::onSanctionReply, this ) );
    }

    int32 AccountClient::pollReplies( vector<AccountClientReply>& outListReply )
    {
        return static_cast<int32>( _replyBuffer.takeAll( outListReply ) );
    }

    int32 AccountClient::pollEvents( vector<AccountRevokedPush>& outListEvent )
    {
        return static_cast<int32>( _eventBuffer.takeAll( outListEvent ) );
    }

    void AccountClient::makeConnectCredentials( const NetGameTicket& ticket, NetConnectCredentials& outCredentials )
    {
        static_assert( NetGameTicket::kTokenSize <= NetSecurityConstant::kMaxTokenSize );
        static_assert( NetGameTicket::kSecretSize == sizeof( outCredentials._secret._arrByte ) );
        Memory::copy( outCredentials._arrToken, ticket._arrToken, NetGameTicket::kTokenSize );
        outCredentials._tokenSize = NetGameTicket::kTokenSize;
        Memory::copy( outCredentials._secret._arrByte, ticket._secret.reveal(), NetGameTicket::kSecretSize );
    }

    void AccountClient::onPush( AccountMethod::Revoked, const AccountRevokedPush& body )
    {
        _bLoggedIn = SW_FALSE;
        _token     = LoginSessionToken{}; // 밀려난 세션은 돌아올 수 없으므로 다시 로그인해야 한다
        _eventBuffer.push( body );
    }

    void AccountClient::onClientReady( OnlineServiceClient& /*client*/ )
    {
        _bLoggedIn = SW_FALSE; // 새 연결이므로 서버는 아직 주체를 모른다
        if ( _token.isEmpty() == false && _bResuming == SW_FALSE )
            (void)sendResume( true );
    }

    void AccountClient::onClientDisconnected( OnlineServiceClient& /*client*/ )
    {
        _bLoggedIn = SW_FALSE;
    }

    uint64 AccountClient::sendResume( bool bAutomatic )
    {
        OnlineServiceClient* pServiceClient = getServiceClient();
        if ( pServiceClient != nullptr )
            pServiceClient->holdSessionRequests(); // 모든 키트의 세션 요청(이 키트 포함)은 재접속 응답 뒤에 간다. 재접속 자신은 익명이라 바로 간다
        _bResuming        = SW_TRUE;
        _bAutomaticResume = bAutomatic ? SW_TRUE : SW_FALSE;
        return call<AccountMethod::Resume>( AccountResumeRequest{ _token, _clientInfo }, SW_DELEGATE_METHOD( OnlineReplyDelegate<AccountMethod::Resume>, &AccountClient::onGrantReply, this ) );
    }

    template <typename TReply>
    AccountClientReply AccountClient::makeReply( const OnlineResult<TReply>& result )
    {
        const uint16         errorCode   = result._errorCode;
        const vector<uint8>& errorDetail = result._errorDetail;
        AccountClientReply   reply;
        reply._requestID = result._requestID;
        reply._operation = AccountMethod::toMethodName( result._method );
        reply._errorCode = errorCode;
        if ( errorCode == OnlineError::kOk )
        {
            reply._result = result._reply._result;
            return reply;
        }
        reply._result = LoginServiceResult::fail( errorCode );
        if ( errorCode == OnlineError::kUpdateRequired )
        {
            BitReader           detail( errorDetail.data(), static_cast<int32>( errorDetail.size() ) );
            AccountUpdateDetail updateDetail;
            if ( errorDetail.empty() == false && AccountProtocol::MessageTypes::read( detail, updateDetail ) == LayoutReadResult::Ok )
                reply._grant._storeURL = std::move( updateDetail._storeURL ); // 상세가 없거나 깨졌으면 상점 주소만 빈다(스키마 해시가 다를 때도 그렇다)
        }
        else if ( errorCode == OnlineError::kRateLimited )
        {
            reply._grant._retryAfter = OnlineError::readRetryAfter( errorDetail.data(), static_cast<int32>( errorDetail.size() ) );
        }
        return reply;
    }

    void AccountClient::onGrantReply( const OnlineResult<AccountGrantReply>& result )
    {
        AccountClientReply reply = makeReply( result );
        if ( result._errorCode == OnlineError::kOk )
            reply._grant = result._reply._grant;
        const bool bOk = reply._result == LoginResult::Ok;
        if ( bOk && AccountClientInternal::isGrantOperation( reply._operation ) )
        {
            // 로그아웃 뒤에도 `_identity` 는 남는다 — 다른 계정으로 들어오면 앞 계정의 캐시를 비운다
            const bool                 bAccountChanged = _identity._accountID != kInvalidAccountID && _identity._accountID != reply._grant._identity._accountID;
            OnlineServiceClient* const pServiceClient  = getServiceClient();
            _bLoggedIn                                 = SW_TRUE;
            _token                                     = reply._grant._token;
            _identity                                  = reply._grant._identity;
            if ( bAccountChanged && pServiceClient != nullptr )
                pServiceClient->notifyAccountChanged();
        }
        const bool bLinkOperation = reply._operation == AccountMethodID::LinkCredential || reply._operation == AccountMethodID::LinkPlatform;
        if ( bOk && bLinkOperation )
            _identity = reply._grant._identity;
        const bool bSessionEnding = reply._operation == AccountMethodID::Logout || reply._operation == AccountMethodID::RequestDeletion;
        if ( bOk && bSessionEnding )
        {
            _bLoggedIn = SW_FALSE;
            _token     = LoginSessionToken{};
        }
        if ( reply._operation != AccountMethodID::Resume )
        {
            _replyBuffer.push( std::move( reply ) );
            return;
        }
        reply._bAutomatic = _bAutomaticResume;
        _replyBuffer.push( reply );
        finishResume( reply );
    }

    void AccountClient::onSanctionReply( const OnlineResult<AccountSanctionReply>& result )
    {
        AccountClientReply reply = makeReply( result );
        if ( result._errorCode == OnlineError::kOk )
        {
            reply._listSanction   = result._reply._listSanction;
            reply._maxAppealCount = result._reply._maxAppealCount;
        }
        _replyBuffer.push( std::move( reply ) );
    }

    template <auto ReplyMember, auto ClientMember, typename TReply>
    void AccountClient::pushFieldReply( const OnlineResult<TReply>& result )
    {
        AccountClientReply reply = makeReply( result );
        if ( result._errorCode == OnlineError::kOk )
            reply.*ClientMember = result._reply.*ReplyMember;
        _replyBuffer.push( std::move( reply ) );
    }

    void AccountClient::onTicketReply( const OnlineResult<AccountTicketReply>& result )
    {
        pushFieldReply<&AccountTicketReply::_ticket, &AccountClientReply::_ticket>( result );
    }

    void AccountClient::onNonceReply( const OnlineResult<AccountNonceReply>& result )
    {
        pushFieldReply<&AccountNonceReply::_nonce, &AccountClientReply::_loginNonce>( result );
    }

    void AccountClient::onLinkReply( const OnlineResult<AccountLinkReply>& result )
    {
        pushFieldReply<&AccountLinkReply::_summary, &AccountClientReply::_linkSummary>( result );
    }

    void AccountClient::finishResume( const AccountClientReply& reply )
    {
        const bool bTokenDead = reply._result == LoginResult::InvalidToken || reply._result == LoginResult::Expired || reply._result == LoginResult::Revoked;
        if ( bTokenDead )
            _token = LoginSessionToken{};
        _bResuming                          = SW_FALSE;
        _bAutomaticResume                   = SW_FALSE;
        OnlineServiceClient* pServiceClient = getServiceClient();
        if ( pServiceClient == nullptr || pServiceClient->isHoldingSessionRequests() == false )
            return;
        // 모은 세션 요청은 재접속의 결과로 끝난다 — 저장소 장애(공통 범주)를 "로그인 안 됨" 으로 바꾸면 산 세션을 죽었다고 알린다
        uint16 failureCode = OnlineError::kOk;
        if ( reply._result.isFailed() )
            failureCode = reply._result._errorCode;
        else if ( reply._result != LoginResult::Ok )
            failureCode = OnlineError::kUnauthenticated;
        pServiceClient->releaseSessionRequests( failureCode );
    }

    SW_GAME_REGISTER_ONLINE_CLIENT_WITH( AccountClient, &AccountClientInternal::create );
} // namespace sw
