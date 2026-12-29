#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/AccountService.h"

#include "Core/Serialization/BitWriter.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountProtocol.h"
#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"
#include "Game/Framework/Runtime/Online/Scheduler/Server/ServicePeriodicJob.h"

namespace sw
{
    struct AccountService::PendingCall
    {
        StreamConnectionHandle _connection{};
        uint8                  _bLogin{ SW_FALSE }; ///< 로그인 메서드이다. 끝나면 겹친 로그인 표에서 뺀다
    };

    AccountService::AccountService( MetricRegistry& metricRegistry )
        : _logins{}
        , _mapAccountToSession{}
        , _mapAccountToReasonCode{}
        , _mapLoginConnectionToCall{}
        , _mapConnectionToAppeal{}
        , _listCompletionScratch{}
        , _listEventScratch{}
        , _metricRegistry{ metricRegistry }
        , _relayLog{ metricRegistry }
        , _presence{}
        , _sessionControl{ *this }
        , _settings{}
        , _pLoginLogic{ nullptr }
        , _now{ 0 }
        , _nextDelete{ 0 }
        , _nextRefresh{ 0 }
    {
    }

    void AccountService::initialize( LoginLogic* pLoginLogic, const AccountServiceDesc& settings )
    {
        // 앞이 틀려도 뒤를 함께 보고 알린다.
        const bool bPolicyOk   = ConfigRangeUtil::validateRanges( settings, "AccountService (account kit _server)" );
        const bool bPresenceOk = ConfigRangeUtil::validateRanges( settings._presence, "AccountService (account kit _server._presence)" );
        if ( bPolicyOk == false || bPresenceOk == false )
            return; // 준비되지 않은 서비스로 남는다
        _pLoginLogic = pLoginLogic;
        _settings    = settings;
        _presence.setSettings( settings._presence );
        initializeCalls( _metricRegistry, OnlineServerKitName::kAccount, pLoginLogic != nullptr );
    }

    void AccountService::shutdown()
    {
        _logins.discardAll();
        _calls.clear();
        setReady( false );
        _mapAccountToSession.clear();
        _mapAccountToReasonCode.clear();
        _mapLoginConnectionToCall.clear();
        _mapConnectionToAppeal.clear();
        detachHost();
        _presence.shutdown();
        _pLoginLogic = nullptr;
    }

    void AccountService::onHostShutdown( OnlineServiceHost& /*host*/ )
    {
        detachHost();       // attachHost 가 건 구독을 같은 짝에서 푼다(다른 키트 서버와 같이)
        _presence.detach(); // 캐시 응답은 호스트가 이미 Unavailable 로 회수했다
    }

    uint16 AccountService::validateRequest( OnlineServiceHost& /*host*/, const OnlineCallContext& context )
    {
        _now = context._now;
        return OnlineError::kOk;
    }

    template <typename TKey>
    bool AccountService::beginLogin( OnlineServerCall<TKey> call, const OnlineCallContext& context )
    {
        // 한 연결에는 계정 하나만 쓴다. 겹쳐 보낸 로그인은 둘째 완료에서 묶지 못한 채 Ok 를 답해 응답의 세션과 연결의 주체가 갈린다.
        if ( context._accountID != kInvalidAccountID || _mapLoginConnectionToCall.count( context._connection.getPacked() ) != 0 )
        {
            (void)fail( call, OnlineError::kInvalidRequest );
            return false;
        }
        _mapConnectionToAppeal.erase( context._connection.getPacked() ); // 새 로그인 시도는 앞 계정의 이의 신청 자격을 거둔다
        trackLogin( call._callID, PendingCall{ context._connection, SW_TRUE } );
        _mapLoginConnectionToCall.emplace( context._connection.getPacked(), call._callID );
        return true;
    }

    template <typename TKey>
    const LoginSessionToken* AccountService::beginSessionCall( OnlineServerCall<TKey> call, const OnlineCallContext& context )
    {
        const auto sessionIt = _mapAccountToSession.find( context._accountID );
        if ( sessionIt == _mapAccountToSession.end() )
        {
            (void)fail( call, OnlineError::kUnauthenticated );
            return nullptr;
        }
        trackLogin( call._callID, PendingCall{ context._connection, SW_FALSE } );
        return &sessionIt->second._token;
    }

    void AccountService::handleCall( OnlineServerCall<AccountIssueLoginNonceMethod> call, const OnlineCallContext& context, const OnlineNoBody& /*request*/ )
    {
        trackLogin( call._callID, PendingCall{ context._connection, SW_FALSE } );
        _pLoginLogic->issueLoginNonce( context._remoteKey, call._callID );
    }

    void AccountService::handleCall( OnlineServerCall<AccountRegisterMethod> call, const OnlineCallContext& context, const AccountCredentialRequest& request )
    {
        trackLogin( call._callID, PendingCall{ context._connection, SW_FALSE } );
        _pLoginLogic->registerAccount( LoginCredential{ request._loginName, request._password }, context._remoteKey, context._now, call._callID );
    }

    void AccountService::handleCall( OnlineServerCall<AccountLoginMethod> call, const OnlineCallContext& context, const AccountLoginRequest& request )
    {
        if ( beginLogin( call, context ) )
            _pLoginLogic->login( LoginCredential{ request._loginName, request._password }, request._clientInfo, context._remoteKey, context._now, call._callID );
    }

    void AccountService::handleCall( OnlineServerCall<AccountGuestLoginMethod> call, const OnlineCallContext& context, const AccountGuestLoginRequest& request )
    {
        if ( beginLogin( call, context ) )
            _pLoginLogic->guestLogin( request._deviceSecret.reveal(), request._clientInfo, context._remoteKey, context._now, call._callID );
    }

    void AccountService::handleCall( OnlineServerCall<AccountPlatformLoginMethod> call, const OnlineCallContext& context, const AccountPlatformRequest& request )
    {
        if ( beginLogin( call, context ) )
            _pLoginLogic->platformLogin( request._provider, request._ticketBytes, request._clientInfo, context._remoteKey, context._now, call._callID );
    }

    void AccountService::handleCall( OnlineServerCall<AccountResumeMethod> call, const OnlineCallContext& context, const AccountResumeRequest& request )
    {
        if ( beginLogin( call, context ) )
            _pLoginLogic->resumeSession( request._token, request._clientInfo, context._remoteKey, context._now, call._callID );
    }

    void AccountService::handleCall( OnlineServerCall<AccountLogoutMethod> call, const OnlineCallContext& context, const OnlineNoBody& /*request*/ )
    {
        const LoginSessionToken* pToken = beginSessionCall( call, context );
        if ( pToken != nullptr )
            _pLoginLogic->logout( *pToken, context._now, call._callID );
    }

    void AccountService::handleCall( OnlineServerCall<AccountLinkCredentialMethod> call, const OnlineCallContext& context, const AccountCredentialRequest& request )
    {
        const LoginSessionToken* pToken = beginSessionCall( call, context );
        if ( pToken != nullptr )
            _pLoginLogic->linkCredential( *pToken, LoginCredential{ request._loginName, request._password }, context._remoteKey, context._now, call._callID );
    }

    void AccountService::handleCall( OnlineServerCall<AccountLinkPlatformMethod> call, const OnlineCallContext& context, const AccountLinkPlatformRequest& request )
    {
        const LoginSessionToken* pToken = beginSessionCall( call, context );
        if ( pToken != nullptr )
            _pLoginLogic->linkPlatform( *pToken, request._provider, request._ticketBytes, request._password, context._remoteKey, context._now, call._callID );
    }

    void AccountService::handleCall( OnlineServerCall<AccountIssueGameTicketMethod> call, const OnlineCallContext& context, const AccountGameTicketRequest& request )
    {
        if ( request._serverID.empty() )
        {
            (void)fail( call, OnlineError::kInvalidRequest ); // 서버 id 가 없으면 발급할 곳이 없다
            return;
        }
        const LoginSessionToken* pToken = beginSessionCall( call, context );
        if ( pToken != nullptr )
            _pLoginLogic->issueGameTicket( *pToken, hashed_string( request._serverID ), context._now, call._callID );
    }

    void AccountService::handleCall( OnlineServerCall<AccountUnlinkPlatformMethod> call, const OnlineCallContext& context, const AccountProviderRequest& request )
    {
        const LoginSessionToken* pToken = beginSessionCall( call, context );
        if ( pToken != nullptr )
            _pLoginLogic->unlinkPlatform( *pToken, request._provider, context._now, call._callID );
    }

    void AccountService::handleCall( OnlineServerCall<AccountListLinksMethod> call, const OnlineCallContext& context, const OnlineNoBody& /*request*/ )
    {
        const LoginSessionToken* pToken = beginSessionCall( call, context );
        if ( pToken != nullptr )
            _pLoginLogic->listLinks( *pToken, context._now, call._callID );
    }

    void AccountService::handleCall( OnlineServerCall<AccountRequestDeletionMethod> call, const OnlineCallContext& context, const AccountDeletionRequest& request )
    {
        const LoginSessionToken* pToken = beginSessionCall( call, context );
        if ( pToken != nullptr )
            _pLoginLogic->requestDeletion( *pToken, request._password, context._remoteKey, context._now, call._callID );
    }

    void AccountService::handleCall( OnlineServerCall<AccountCancelDeletionMethod> call, const OnlineCallContext& context, const OnlineNoBody& /*request*/ )
    {
        const LoginSessionToken* pToken = beginSessionCall( call, context );
        if ( pToken != nullptr )
            _pLoginLogic->cancelDeletion( *pToken, context._now, call._callID );
    }

    AccountID AccountService::findAppealAccount( const OnlineCallContext& context ) const
    {
        if ( context._accountID != kInvalidAccountID )
            return context._accountID; // 로그인한 계정(채팅 금지 · 매칭 제한)은 제 계정이다
        const auto appealIt = _mapConnectionToAppeal.find( context._connection.getPacked() );
        const bool bGranted = appealIt != _mapConnectionToAppeal.end() && context._now < appealIt->second._expiry;
        return bGranted ? appealIt->second._accountID : kInvalidAccountID;
    }

    void AccountService::handleCall( OnlineServerCall<AccountSubmitAppealMethod> call, const OnlineCallContext& context, const AccountAppealRequest& request )
    {
        const AccountID accountID = findAppealAccount( context );
        if ( accountID == kInvalidAccountID )
        {
            (void)fail( call, OnlineError::kUnauthenticated );
            return;
        }
        trackLogin( call._callID, PendingCall{ context._connection, SW_FALSE } );
        _pLoginLogic->submitAppeal( accountID, request._type, request._text, context._remoteKey, context._now, call._callID );
    }

    void AccountService::handleCall( OnlineServerCall<AccountReadSanctionsMethod> call, const OnlineCallContext& context, const OnlineNoBody& /*request*/ )
    {
        const AccountID accountID = findAppealAccount( context );
        if ( accountID == kInvalidAccountID )
        {
            (void)fail( call, OnlineError::kUnauthenticated );
            return;
        }
        trackLogin( call._callID, PendingCall{ context._connection, SW_FALSE } );
        _pLoginLogic->readSanctions( accountID, context._remoteKey, context._now, call._callID );
    }

    void AccountService::onServiceTick( OnlineServiceHost& host, UnixMilliseconds now )
    {
        _now = now;
        if ( getAttachedHost() == nullptr )
            attachHost( host );
        _calls.publishPendingCount();
        _pLoginLogic->update( now );
        _listCompletionScratch.clear();
        _pLoginLogic->takeCompletions( _listCompletionScratch );
        for ( const LoginCompletion& completion : _listCompletionScratch )
        {
            (void)_logins.answer( completion._requestTag, completion ); // 모르는 번호는 짝이 되는 호출이 없는 완료다(운영 끊기 · 세션 정리)
        }
        // 이벤트는 완료 뒤에 처리한다. 로그인 응답과 탈퇴 응답을 먼저 보내고, 밀려난 세션은 그 뒤에 끊는다.
        _listEventScratch.clear();
        _pLoginLogic->pollEvents( _listEventScratch );
        for ( const LoginEvent& event : _listEventScratch )
        {
            handleEvent( host, event );
        }
        publishRemoteRevocations( host );
        _presence.update( now );
        if ( ServicePeriodicJob::isPeriodDue( now, _nextDelete, _settings._deleteInterval ) )
        {
            _nextDelete = now + _settings._deleteInterval;
            _pLoginLogic->deleteDueAccounts( now, _settings._deleteCount );
        }
        if ( ServicePeriodicJob::isPeriodDue( now, _nextRefresh, _settings._refreshInterval ) )
        {
            _nextRefresh = now + _settings._refreshInterval;
            _pLoginLogic->refreshOnlineSessions( now, _settings._refreshCount );
        }
    }

    void AccountService::onAccountLeft( OnlineServiceHost& /*host*/, AccountID accountID )
    {
        _presence.recordOffline( accountID );
        const auto sessionIt = _mapAccountToSession.find( accountID );
        if ( sessionIt == _mapAccountToSession.end() )
            return; // 이 객체가 끊은 연결(밀려남, 로그아웃)이다. 세션 테이블에서 먼저 뺐다
        const uint64 sessionID = sessionIt->second._token._sessionID;
        _mapAccountToSession.erase( sessionIt );
        _pLoginLogic->markDisconnected( sessionID, _now ); // 클라이언트가 끊겼으므로 재접속 유예를 시작한다
    }

    void AccountService::onConnectionClosed( OnlineServiceHost& /*host*/, StreamConnectionHandle connection )
    {
        _mapConnectionToAppeal.erase( connection.getPacked() );
        const auto loginIt = _mapLoginConnectionToCall.find( connection.getPacked() );
        if ( loginIt == _mapLoginConnectionToCall.end() )
            return;
        if ( _pLoginLogic != nullptr )
            _pLoginLogic->abandonRequest( loginIt->second );
        _mapLoginConnectionToCall.erase( loginIt ); // 닫힌 연결의 늦은 완료는 이의 신청 자격을 남기지 않는다(`handleCompletion`)
    }

    void AccountService::onServerBusMessage( OnlineServiceHost& /*host*/, const ServerBus& bus, const ServerBusMessage& message )
    {
        if ( AccountService::kRevokeTopic.matches( message ) == false )
        {
            (void)_presence.handlePushMessage( bus, message );
            return;
        }
        AccountRevoked notification;
        if ( AccountService::kRevokeTopic.readFromPeer( bus, message, notification ) == false )
            return; // 이 서버가 보낸 알림은 이미 끊었다. 읽기 거절은 (타입, 결과, 버전)마다 한 번 로그와 카운터를 남겼고, 그 세션은 영속 레코드 다시 읽기로 끊긴다
        if ( notification._reasonCode.empty() == false && findSessionID( notification._accountID ) == notification._sessionID )
            _mapAccountToReasonCode[notification._accountID] = notification._reasonCode;
        _pLoginLogic->recordRevokedElsewhere( notification._accountID, notification._sessionID, notification._reason );
    }

    void AccountService::revokeAccountSessions( AccountID accountID, string_view reasonCode, UnixMilliseconds now )
    {
        _mapAccountToReasonCode[accountID] = string( reasonCode );
        _pLoginLogic->revokeAccountSessions( accountID, LoginRevokeReason::Administrative, now, 0 ); // 짝이 되는 호출이 없다(태그 0). 완료는 버리고 이벤트로 끊는다
    }

    uint64 AccountService::findSessionID( AccountID accountID ) const
    {
        const auto sessionIt = _mapAccountToSession.find( accountID );
        return sessionIt == _mapAccountToSession.end() ? 0 : sessionIt->second._token._sessionID;
    }

    void AccountService::trackLogin( uint64 callID, const PendingCall& call )
    {
        (void)_logins.track( callID, 0, [this, call]( const LoginCompletion& completion )
        {
            OnlineServiceHost* const pHost = getAttachedHost();
            if ( pHost != nullptr )
                handleCompletion( *pHost, call, completion );
        } ); // 호출 번호는 겹치지 않는다
    }

    void AccountService::handleCompletion( OnlineServiceHost& host, const PendingCall& call, const LoginCompletion& completion )
    {
        const uint64 callID          = completion._requestTag;
        const bool   bConnectionOpen = call._bLogin == SW_TRUE && _mapLoginConnectionToCall.erase( call._connection.getPacked() ) > 0;
        if ( bConnectionOpen && completion._suspendedAccountID != kInvalidAccountID )
            _mapConnectionToAppeal[call._connection.getPacked()] = AppealGrant{ completion._suspendedAccountID, completion._appealExpiry };
        if ( respondCommonError( callID, completion._result, completion._grant ) )
            return;

        BitWriter body     = BitWriter::makeSecret(); // 세션 토큰 · 게임 티켓 답
        bool      bWritten = false;
        switch ( completion._operation )
        {
            case LoginOperation::IssueGameTicket:
            {
                bWritten = AccountProtocol::MessageTypes::write( body, AccountTicketReply{ completion._ticket, completion._result._result } );
                break;
            }
            case LoginOperation::ListLinks:
            {
                bWritten = AccountProtocol::MessageTypes::write( body, AccountLinkReply{ completion._linkSummary, completion._result._result } );
                break;
            }
            case LoginOperation::IssueLoginNonce:
            {
                bWritten = AccountProtocol::MessageTypes::write( body, AccountNonceReply{ completion._loginNonce, completion._result._result } );
                break;
            }
            case LoginOperation::SubmitAppeal:
            case LoginOperation::ReadSanctions:
            {
                bWritten = AccountProtocol::MessageTypes::write( body, AccountSanctionReply{ completion._listSanction, completion._maxAppealCount, completion._result._result } );
                break;
            }
            case LoginOperation::Register:
            case LoginOperation::LinkCredential:
            case LoginOperation::LinkPlatform:
            {
                AccountGrantReply reply{ completion._grant, completion._result._result };
                reply._grant._identity = completion._identity;
                bWritten               = AccountProtocol::MessageTypes::write( body, reply );
                break;
            }
            default:
            {
                bWritten = AccountProtocol::MessageTypes::write( body, AccountGrantReply{ completion._grant, completion._result._result } );
                break;
            }
        }
        const bool bOk = completion._result == LoginResult::Ok;
        // 응답 형식 셋의 보존 판정은 결과 하나가 정한다(`OnlineResultRetry<LoginResult>`) — 다시 시도할 결과를 기억하면 같은 키의 재시도가 같은 답만 받는다.
        const NetResponseRetention retention = OnlineResultRetry<LoginResult>::isRetryable( completion._result._result ) ? NetResponseRetention::Discard : NetResponseRetention::Keep;
        if ( bWritten == false )
        {
            // 응답은 계정을 연결에 묶은 뒤에 보내야 하므로 먼저 써 둔다. 쓰지 못하면 같은 약속(kInternal)으로 응답한다.
            // 응답 몸은 저장소 작업이 만든 세션 토큰을 실으므로 작업 전에 쓸 수 없다. 클라이언트가 받지 못한 세션은 로그아웃 작업으로 지운다.
            // 그 작업의 완료는 짝이 되는 요청이 없어 버려진다.
            if ( bOk && completion.isGrantOperation() )
                _pLoginLogic->logout( completion._grant._token, _now, 0 );
            (void)_calls.fail( callID, OnlineError::kInternal );
            return;
        }

        if ( bOk && completion.isGrantOperation() )
        {
            const AccountID   accountID  = completion._grant._identity._accountID;
            AccountLinkResult linkResult = host.linkAccount( call._connection, accountID );
            if ( linkResult == AccountLinkResult::AccountLinkedElsewhere )
            {
                // 같은 계정이 이 프로세스의 다른 연결에 접속해 있으면 새 로그인이 이전 연결을 밀어낸다. 사용자가 정한 정책이다.
                revokeBound( host, accountID, LoginRevokeReason::DuplicateLogin );
                linkResult = host.linkAccount( call._connection, accountID );
            }
            if ( linkResult != AccountLinkResult::Linked )
            {
                // 이 연결이 이미 닫혔거나 묶을 수 없다. 멀쩡한 앞 연결은 그대로 두고, 이 세션은 재접속 유예로 둔다.
                _pLoginLogic->markDisconnected( completion._grant._token._sessionID, _now );
                (void)_calls.respondBody( callID, body, retention, static_cast<int32>( completion._result._result ) );
                return;
            }
            _mapAccountToSession[accountID] = BoundSession{ completion._grant._token, call._connection };
            _presence.recordOnline( completion._grant._identity );
        }
        const bool bPresenceRefresh = bOk && completion.isLinkOperation() && ContainerUtil::contains( _mapAccountToSession, completion._identity._accountID );
        if ( bPresenceRefresh )
            _presence.recordOnline( completion._identity ); // 표시 이름이나 게스트 플래그가 바뀌었다
        (void)_calls.respondBody( callID, body, retention, static_cast<int32>( completion._result._result ) );
        if ( bOk && completion._operation == LoginOperation::Logout )
        {
            for ( auto sessionIt = _mapAccountToSession.begin(); sessionIt != _mapAccountToSession.end(); ++sessionIt )
            {
                if ( sessionIt->second._connection != call._connection )
                    continue;
                const AccountID accountID = sessionIt->first;
                _mapAccountToSession.erase( sessionIt );
                host.unlinkAccount( accountID );
                break;
            }
        }
    }

    void AccountService::handleEvent( OnlineServiceHost& host, const LoginEvent& event )
    {
        if ( event._type != LoginEvent::Type::Revoked )
            return;
        const auto sessionIt = _mapAccountToSession.find( event._accountID );
        if ( sessionIt == _mapAccountToSession.end() || sessionIt->second._token._sessionID != event._sessionID )
            return; // 이 프로세스에 그 세션의 연결이 없다. 이미 새 세션으로 바뀌었다
        revokeBound( host, event._accountID, event._reason );
    }

    bool AccountService::respondCommonError( uint64 callID, LoginServiceResult result, const LoginGrant& grant )
    {
        if ( result.isFailed() == false )
            return false;
        BitWriter detail;
        switch ( result._errorCode )
        {
            case OnlineError::kRateLimited:
            {
                (void)failRateLimited( callID, grant._retryAfter );
                return true;
            }
            case OnlineError::kUpdateRequired:
            {
                if ( AccountProtocol::MessageTypes::write( detail, AccountUpdateDetail{ grant._storeURL } ) )
                    (void)_calls.fail( callID, OnlineError::kUpdateRequired, &detail );
                else
                    (void)_calls.fail( callID, OnlineError::kUpdateRequired ); // 상점 주소가 상한을 넘어 write 가 로그를 남겼다. 결과 코드는 그대로 보낸다
                return true;
            }
            default:
            {
                (void)_calls.fail( callID, result._errorCode ); // 저장소 장애 · 깨진 본문 등 — 자세한 몸이 없다
                return true;
            }
        }
    }

    void AccountService::revokeBound( OnlineServiceHost& host, AccountID accountID, LoginRevokeReason reason )
    {
        _mapAccountToSession.erase( accountID );
        BitWriter push;
        if ( AccountProtocol::MessageTypes::write( push, AccountRevokedPush{ takeReasonCode( accountID ), reason } ) ) // 쓰지 못했으면 write 가 로그를 남겼고, 연결은 아래에서 그대로 끊는다
            (void)host.sendPush( accountID, AccountProtocol::Table::getPushTypeOf<AccountRevokedPush>(), push );
        host.unlinkAccount( accountID );
    }

    string AccountService::takeReasonCode( AccountID accountID )
    {
        const auto codeIt = _mapAccountToReasonCode.find( accountID );
        if ( codeIt == _mapAccountToReasonCode.end() )
            return string{};
        string reasonCode = std::move( codeIt->second );
        _mapAccountToReasonCode.erase( codeIt );
        return reasonCode;
    }

    void AccountService::attachHost( OnlineServiceHost& host )
    {
        _presence.attach( &host, _relayLog );
        if ( _presence.isEnabled() == false )
        {
            (void)attachHostOnce( host ); // 서버가 한 대이거나 캐시가 없다. 주제는 접속 상태가 켜질 때만 듣는다
            return;
        }
        (void)attachHostOnce( host, { AccountService::kRevokeTopic.getName(), CacheAccountPresence::makePushTopic( host.getServerBus()->getServerID() ) } );
    }

    void AccountService::publishRemoteRevocations( OnlineServiceHost& host )
    {
        _listEventScratch.clear();
        _pLoginLogic->pollRemoteRevocations( _listEventScratch );
        ServerBus* pBus = host.getServerBus();
        for ( const LoginEvent& event : _listEventScratch )
        {
            const string reasonCode = takeReasonCode( event._accountID );
            if ( pBus == nullptr )
                continue;                                                                                                                         // 서버가 한 대이므로 접속해 있지 않은 세션(재접속 유예)은 알릴 곳이 없다
            (void)AccountService::kRevokeTopic.publish( *pBus, AccountRevoked{ reasonCode, event._accountID, event._sessionID, event._reason } ); // 실패는 발행이 오류 로그로 남겼다
        }
    }
} // namespace sw
