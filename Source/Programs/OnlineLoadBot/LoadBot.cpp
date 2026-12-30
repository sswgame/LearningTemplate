#include "pch.h"

#include "Programs/OnlineLoadBot/LoadBot.h"

#include "Core/Base/Constants.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Memory/Memory.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"
#include "Engine/System/Config/Network/NetSendThrottleSettings.h"

#include "Programs/OnlineLoadBot/LoadBotRunner.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include <algorithm>

namespace sw
{
    bool LoadBotGameSession::start( const NetSessionParams& params )
    {
        stop();
        NetEndpointDesc settings = params._hostSettings;
        NetSendThrottleSettings::applyEngineConfigTo( settings ); // 게임 클라이언트와 같은 송신 속도 조절(봇도 HostLaunch 로 엔진 설정을 읽었다)
        // 서버가 루프백이면 루프백 소켓, 아니면 모든 인터페이스이고 주소군은 서버 주소를 따른다(`NetSessionSubsystem::createUDPTransport` 와 같은 규칙).
        if ( _transport.open( 0, params._serverAddress.isLoopback(), UDPPortSharing::Exclusive, params._serverAddress._family ) == false )
            return false;
        if ( _host.initialize( &_transport, settings ) == false )
        {
            _transport.close();
            return false;
        }
        const NetConnectCredentials* const pCredentials = params._credentials._tokenSize > 0 ? &params._credentials : nullptr;
        _failReason                                     = NetDisconnectReason::None;
        _state                                          = _host.connect( NetConnectDesc{ params._serverAddress, pCredentials } ) ? AsyncLoadState::Pending : AsyncLoadState::Failed;
        if ( _state == AsyncLoadState::Failed )
            _failReason = NetDisconnectReason::Rejected;
        return true;
    }

    void LoadBotGameSession::stop()
    {
        if ( _state == AsyncLoadState::Idle )
            return;
        _host.disconnectAll();
        _host.update( LoadBotRunner::kRunStart ); // 끊김 패킷이 나가게 한 번 돈다
        _transport.close();
        _state = AsyncLoadState::Idle;
    }

    void LoadBotGameSession::update( MonotonicNanoseconds now )
    {
        if ( _state == AsyncLoadState::Idle )
            return;
        _host.update( now );

        _host.pollInbound( _inbound ); // 받은 메시지도 꺼내 버린다 — 쌓아 두면 받기 상한(`NetConnection::kMaxPendingReceiveBytes`)에 닿아 끊긴다
        for ( const NetEndpointEvent& event : _inbound._listEvent )
        {
            if ( event._type == NetEndpointEvent::Type::Connected )
            {
                _state = AsyncLoadState::Ready;
                continue;
            }
            _state      = AsyncLoadState::Failed;
            _failReason = event._reason;
        }
    }

    namespace
    {
        struct LoadBotInternal
        {
            static constexpr string_view kGameBuild           = "loadbot";
            static constexpr string_view kClientBuild         = "1.0.0";
            static constexpr string_view kClientPlatform      = "loadbot";
            static constexpr string_view kPassword            = "loadbot-password";
            static constexpr string_view kDefaultType         = "game";
            static constexpr uint32      kLiveOpsBuild        = 1;
            static constexpr int32       kSecretWordCount     = LoginConstant::kDeviceSecretSize / static_cast<int32>( sizeof( uint64 ) );
            static constexpr string_view kBotPlaceholder      = "{bot}";
            static constexpr string_view kSequencePlaceholder = "{seq}";
            static constexpr string_view kFakeStoreName       = "fake"; ///< 개발 서버의 테스트 공급자(`FakeReceiptValidator`) — 실제 상점을 부르지 않는다
            static constexpr int32       kPurchaseCount       = 1;

            /** @brief 비밀번호 로그인의 계정 이름 · 길드 이름의 머리입니다. 가입과 로그인이 같은 머리를 써야 한다. */
            static constexpr string_view kLoginNamePrefix = "bot";
            static constexpr string_view kGuildNamePrefix = "lb";

            /** @brief 봇마다 다른 씨앗 — 시나리오 씨앗과 봇 번호를 섞는다(같은 씨앗 → 같은 난수열). */
            static uint64 makeBotKey( uint32 seed, int32 botIndex ) { return RandomMix::mix64( ( static_cast<uint64>( seed ) << 32 ) | static_cast<uint32>( botIndex ) ); }

            /** @brief 시나리오 상태 낱말의 값입니다. 비면 online, 표에 없으면 빈 값입니다(시나리오 읽기가 이미 거절한다 — 대신할 값을 고르지 않는다). */
            static optional<SocialPresenceStatus> findStatus( string_view name )
            {
                if ( name.empty() )
                    return SocialPresenceStatus::Online;
                SocialPresenceStatus status{};
                if ( EnumRange<SocialPresenceStatus>::tryGetEnumIf( [name]( SocialPresenceStatus key )
                { return LoadBotStep::kArrPresenceStatus[key] == name; }, status ) == false )
                    return nullopt;
                return status;
            }
        };
    } // namespace

    template <typename... TArgs>
    void LoadBot::finishStepFormat( const utf8* pFormat, const TArgs&... args )
    {
        StringBuilder<constant::buffer::kMax64> errorKey; // 글 인자(열거 이름)도 받는다 — 키는 잘리면 안 된다
        errorKey.appendFormat( pFormat, args... );
        finishStep( errorKey.view() );
    }

    void LoadBotTradeProgress::start( const TradeSnapshot& lastSnapshot )
    {
        *this         = LoadBotTradeProgress{};
        _staleTradeID = lastSnapshot._tradeID;
    }

    void LoadBotTradeProgress::awaitReply( uint64 requestID )
    {
        _requestID      = requestID;
        _bAwaitingReply = SW_TRUE;
    }

    LoadBotTradeProgress::ReplyType LoadBotTradeProgress::applyReply( const TradeClientReply& reply )
    {
        const bool bOk = reply._errorCode == OnlineError::kOk && reply._result == TradeResult::Ok;
        if ( _bAwaitingReply == SW_FALSE || reply._requestID != _requestID )
        {
            const bool bOtherTrade = reply._snapshot._tradeID != 0 && reply._snapshot._tradeID != _tradeID;
            return bOk && bOtherTrade && reply._method == TradeProtocol::Table::getIDOf<TradeInviteMethod>() ? ReplyType::LateInvite : ReplyType::Ignored;
        }
        _bAwaitingReply = SW_FALSE;
        if ( bOk == false )
            return ReplyType::Failed;
        if ( _tradeID == 0 )
            _tradeID = reply._snapshot._tradeID;
        return ReplyType::Accepted;
    }

    void LoadBotTradeProgress::applyInvite( const TradeSnapshot& snapshot, AccountID accountID )
    {
        const bool bNewInvite = _tradeID == 0 && snapshot._tradeID != _staleTradeID && snapshot._state == TradeState::Invited;
        if ( bNewInvite && snapshot.findSideIndex( accountID ).value_or( 0 ) == 1 )
            _tradeID = snapshot._tradeID;
    }

    const MatchAssignment* LoadBotMatchProgress::takeResult( const vector<MatchAssignment>& listAssignment )
    {
        for ( const MatchAssignment& assignment : listAssignment )
        {
            if ( assignment.isForTicket( _ticketID ) == false )
                continue;
            clear();
            return &assignment;
        }
        return nullptr;
    }

    LoadBot::LoadBot( LoadBotRunner* pRunner, int32 botIndex )
        : _client{}
        , _accountClient{}
        , _directoryClient{}
        , _chatClient{}
        , _socialClient{}
        , _leaderboardClient{}
        , _matchmakingClient{}
        , _liveOpsClient{}
        , _economyClient{}
        , _mailboxClient{}
        , _tradeClient{}
        , _random{ static_cast<uint32>( LoadBotInternal::makeBotKey( pRunner->getScenario()._seed, botIndex ) ) }
        , _schedule{ pRunner->getScenario()._pacing }
        , _listFrame{}
        , _listAccountReply{}
        , _listChatMessage{}
        , _listSocialNotification{}
        , _listMatchAssignment{}
        , _listPartySnapshot{}
        , _listPartyInvite{}
        , _listLobbySnapshot{}
        , _listNewMail{}
        , _listTradeReply{}
        , _listTradeUpdate{}
        , _listTradeLeg{}
        , _displayName{}
        , _pRunner{ pRunner }
        , _connection{}
        , _accountID{ kInvalidAccountID }
        , _tradeProgress{}
        , _matchProgress{}
        , _waitUntil{}
        , _requestStart{}
        , _botIndex{ botIndex }
        , _sendSequence{ 0 }
        , _pendingAccountOperation{ AccountProtocol::Table::getIDOf<AccountLoginMethod>() }
        , _pendingAction{ LoadBotAction::Wait }
        , _awaitType{ AwaitType::None }
        , _bPasswordLogin{ SW_FALSE }
        , _bConnecting{ SW_FALSE }
        , _bConnectionOpen{ SW_FALSE }
        , _bFinished{ SW_FALSE }
        , _bTradeInvited{ SW_FALSE }
    {
        AccountClientInfo clientInfo;
        clientInfo._build    = LoadBotInternal::kClientBuild;
        clientInfo._platform = LoadBotInternal::kClientPlatform;
        _accountClient.initialize( &_client, clientInfo );
        _directoryClient.initialize( &_client );
        _chatClient.initialize( &_client );
        _socialClient.initialize( &_client );
        _leaderboardClient.initialize( &_client );
        _matchmakingClient.initialize( &_client );
        _liveOpsClient.initialize( &_client );
        _economyClient.initialize( &_client );
        _mailboxClient.initialize( &_client );
        _tradeClient.initialize( &_client );
        const bool bClaimed = _chatClient.makeMessagePoller().claim( _chatToken ) && _socialClient.makeNotificationPoller().claim( _socialToken ) && _matchmakingClient.makePartyPoller().claim( _partyToken ) &&
                              _matchmakingClient.makeInvitePoller().claim( _inviteToken ) && _matchmakingClient.makeLobbyPoller().claim( _lobbyToken ) && _matchmakingClient.makeMatchPoller().claim( _matchToken ) &&
                              _mailboxClient.makeNewMailPoller().claim( _mailboxToken );
        if ( bClaimed == false )
            SW_LOG_ERROR_ID( "LoadBot.LoadBotCouldNot", "Load bot %# could not claim its notification buffers", botIndex );
        const bool bRegistered = _client.registerClientService( &_accountClient ) && _client.registerClientService( &_directoryClient ) &&
                                 _client.registerClientService( &_chatClient ) && _client.registerClientService( &_socialClient ) &&
                                 _client.registerClientService( &_leaderboardClient ) && _client.registerClientService( &_matchmakingClient ) &&
                                 _client.registerClientService( &_liveOpsClient ) && _client.registerClientService( &_economyClient ) &&
                                 _client.registerClientService( &_mailboxClient ) && _client.registerClientService( &_tradeClient );
        if ( bRegistered == false )
            SW_LOG_ERROR_ID( "LoadBot.LoadBotCouldNot2", "Load bot %# could not register its kit clients - two kits claim one method range", botIndex );
        _listFrame.push_back( Frame{ &pRunner->getScenario()._listStep, 0, 1 } );
    }

    LoadBot::~LoadBot()
    {
        shutdown();
    }

    void LoadBot::start()
    {
        _requestStart = _pRunner->getNow(); // 첫 단계 전에 멈춘 봇의 지연은 띄운 때부터 잰다
        _schedule.start( _requestStart );
        _connection  = _pRunner->connectBot( _botIndex );
        _bConnecting = _connection.isValid() ? SW_TRUE : SW_FALSE;
        if ( _connection.isValid() == false )
            fail( "connection.failed" );
    }

    void LoadBot::shutdown()
    {
        _bFinished = SW_TRUE; // 내리는 동안 끝나는 요청은 지표에 적지 않는다
        _gameSession.stop();
        _client.shutdown();
    }

    void LoadBot::stop()
    {
        _bFinished = SW_TRUE;
        _gameSession.stop();
        if ( _bConnectionOpen == SW_TRUE )
            _pRunner->closeBot( _connection );
    }

    void LoadBot::fail( string_view errorKey )
    {
        if ( _bFinished == SW_TRUE )
            return;
        _pRunner->getMutableMetrics().recordLatency( _pendingAction, _pRunner->getNow() - _requestStart, errorKey );
        _awaitType = AwaitType::None; // 뒤늦은 닫힘이 `disconnect` 단계의 성공으로 적히지 않는다
        stop();
    }

    void LoadBot::handleOpened( StreamMessageEndpoint* pEndpoint, NetRequestClient* pRequestClient, StreamConnectionHandle handle )
    {
        _bConnecting     = SW_FALSE;
        _bConnectionOpen = SW_TRUE;
        OnlineServiceClientDesc settings{ OnlineClientSecurity::sharedEndpoint(), OnlineServiceClientDesc::RetryPolicy::none() }; // TLS 는 실행기의 공유 엔드포인트가 정한다. 다시 보내지 않는다 — 봇은 kBusy · kRateLimited 비율을 잰다
        settings._gameBuild = LoadBotInternal::kGameBuild;
        if ( _client.initializeOnSharedEndpoint( pEndpoint, pRequestClient, handle, settings ) == false )
            fail( "connection.setup" );
    }

    void LoadBot::handleFrame( StreamFrameType type, const uint8* pBody, int32 bodySize )
    {
        _client.handleFrame( type, pBody, bodySize );
    }

    void LoadBot::handleClosed( StreamCloseReason reason )
    {
        const bool bNeverOpened = _bConnecting == SW_TRUE;
        _bConnecting            = SW_FALSE;
        _bConnectionOpen        = SW_FALSE;
        _client.handleClosed( reason );
        if ( _bFinished == SW_FALSE )
            pollAccountReplies(); // 닫힘과 함께 온 답이 버퍼에 있다 — 마지막 로그아웃의 답이면 이 봇은 다 돌았다
        _client.shutdown();       // 다시 연결하면 새 연결로 다시 올린다(Hello — 계정 클라이언트는 토큰으로 재접속)
        _matchProgress.clear();   // 서버는 떠난 계정을 줄에서 뺀다
        if ( _awaitType == AwaitType::Closed )
        {
            finishStep( string_view{} );
            return;
        }
        // 시나리오가 끊지 않았는데 끊겼다 — 더 돌 수 없다. 기다리던 것 · 머무는 시간 · 남은 단계가 있으면 도중에 끊긴 것이라 오류 하나다(내리는 중에 닫힌 것은 `fail` 이 거른다).
        // 날아가던 요청의 ConnectionLost 는 그 요청의 오류로 이미 세었고, 이것은 남은 단계를 못 돈 오류다.
        const bool bCutShort = _awaitType != AwaitType::None || _pRunner->getNow() < _waitUntil || findCurrentStep() != nullptr;
        if ( bCutShort )
            fail( _awaitType == AwaitType::Ready ? "reconnect.closed" : ( bNeverOpened ? "connection.failed" : "connection.closed" ) );
        else
            stop();
    }

    bool LoadBot::update( MonotonicNanoseconds now )
    {
        if ( _bFinished == SW_TRUE )
            return false;
        if ( _bConnecting == SW_TRUE )
            return true; // 열림 · 닫힘을 기다린다
        if ( _gameSession.getState() != AsyncLoadState::Idle )
            _gameSession.update( now ); // 서비스 연결과 따로 사는 게임 UDP 세션도 같은 스레드에서 펌프한다
        if ( _bConnectionOpen == SW_TRUE )
            _client.update( MonotonicMilliseconds{ now.count() / constant::time::kNanosecondsPerMillisecond } ); // 서비스 클라이언트의 시계는 밀리초다(`IClock::nowMilliseconds`)
        pollNotifications();
        pollAccountReplies();
        switch ( _awaitType )
        {
            case AwaitType::Match:
            {
                pollMatchResult( now );
                return _bFinished == SW_FALSE;
            }
            case AwaitType::Ready:
            {
                if ( _client.isReady() && _accountClient.getToken().isEmpty() )
                    finishStep( string_view{} ); // 토큰이 없으면 재접속할 것이 없다 — Hello 로 끝
                return _bFinished == SW_FALSE;
            }
            case AwaitType::Game:
            {
                pollGameSession();
                return _bFinished == SW_FALSE;
            }
            case AwaitType::Trade:
            {
                pollTrade( now );
                return _bFinished == SW_FALSE;
            }
            case AwaitType::Response:
            case AwaitType::Closed:
            {
                return true;
            }
            case AwaitType::None:
            {
                break;
            }
        }
        if ( now < _waitUntil )
            return true;
        const LoadBotStep* pStep = findCurrentStep();
        if ( pStep == nullptr )
        {
            stop(); // 다 돌았다
            return false;
        }
        if ( pStep->_action != LoadBotAction::Reconnect )
        {
            if ( _bConnectionOpen == SW_FALSE )
            {
                fail( "connection.none" ); // `disconnect` 뒤에 `reconnect` 없이 이어진 단계다 — 조용히 끝내면 남은 단계를 돌지 않은 실행이 통과한다
                return false;
            }
            if ( _client.isReady() == false )
                return true; // Hello 를 기다린다
        }
        startStep( *pStep, now );
        return _bFinished == SW_FALSE;
    }

    const LoadBotStep* LoadBot::findCurrentStep() const
    {
        if ( _listFrame.empty() )
            return nullptr;
        const Frame& frame = _listFrame.back();
        if ( frame._stepIndex >= static_cast<int32>( frame._pListStep->size() ) )
            return nullptr;
        return &( *frame._pListStep )[static_cast<size_t>( frame._stepIndex )];
    }

    void LoadBot::advance()
    {
        while ( _listFrame.empty() == false )
        {
            Frame& frame = _listFrame.back();
            if ( frame._bSingle == SW_FALSE && ++frame._stepIndex < static_cast<int32>( frame._pListStep->size() ) )
                return; // `pick` 이 고른 단계(하나만)는 다음 단계로 가지 않고 끝난다
            if ( --frame._repeatRemaining > 0 )
            {
                frame._stepIndex = 0; // 반복 — 처음부터
                return;
            }
            _listFrame.pop_back(); // 이 반복이 끝났다 — 고리가 바깥 프레임의 번호를 올린다(맨 바깥이면 비어 다 돈 것이다)
        }
    }

    void LoadBot::startStep( const LoadBotStep& step, MonotonicNanoseconds now )
    {
        _pendingAction = step._action;
        if ( step._action == LoadBotAction::Wait )
        {
            const LoadBotWaitParams& wait   = step.getParams<LoadBotWaitParams>();
            const int32              waitMs = _random.nextInt( static_cast<int32>( wait._minWait.toMilliseconds() ), static_cast<int32>( wait.getEffectiveMaxWait().toMilliseconds() ) );
            _waitUntil                      = _schedule.addWait( Duration::fromMilliseconds( waitMs ), now ); // 열린 루프에서 이미 지났으면 다음 틱에 바로 보낸다
            advance();
            return;
        }
        if ( step._action == LoadBotAction::Repeat )
        {
            _listFrame.push_back( Frame{ &step._listStep, 0, step.getParams<LoadBotRepeatParams>()._count, SW_FALSE } ); // 단계를 묶기만 한다 — 시각표를 건드리지 않는다
            return;
        }
        if ( step._action == LoadBotAction::Pick )
        {
            startPick( step ); // 고르기만 한다 — 시각표를 건드리지 않는다
            return;
        }
        _requestStart = _schedule.beginStep( now );
        switch ( step._action )
        {
            case LoadBotAction::WaitMatch:
            {
                _awaitType = AwaitType::Match;
                _waitUntil = now + step.getParams<LoadBotTimeoutParams>()._timeout;
                return;
            }
            case LoadBotAction::Disconnect:
            {
                _awaitType = AwaitType::Closed;
                _pRunner->closeBot( _connection );
                return;
            }
            case LoadBotAction::GameConnect:
            {
                const LoadBotRunnerDesc& settings = _pRunner->getSettings();
                if ( settings._gameAddress.isValid() == false )
                {
                    finishStep( "game.noaddress" );
                    return;
                }
                if ( settings._gameServerID.empty() == false )
                {
                    _awaitType               = AwaitType::Response; // 티켓이 오면 `pollAccountReplies` 가 UDP 를 연다. 지연은 티켓 발급까지 포함한 접속 시간이다
                    _pendingAccountOperation = AccountProtocol::Table::getIDOf<AccountIssueGameTicketMethod>();
                    (void)_accountClient.issueGameTicket( settings._gameServerID );
                    return;
                }
                NetSessionParams params;
                params._role          = NetSessionRole::Client;
                params._serverAddress = settings._gameAddress;
                startGameSession( params );
                return;
            }
            case LoadBotAction::GameDisconnect:
            {
                if ( _gameSession.getState() == AsyncLoadState::Failed )
                {
                    pollGameSession(); // 머무는 동안 끊겼다 — 성공으로 세지 않는다
                    return;
                }
                _gameSession.stop();
                finishStep( string_view{} );
                return;
            }
            case LoadBotAction::Reconnect:
            {
                if ( _bConnectionOpen == SW_TRUE )
                {
                    finishStep( string_view{} ); // 이미 붙어 있다
                    return;
                }
                _awaitType   = AwaitType::Ready;
                _connection  = _pRunner->connectBot( _botIndex );
                _bConnecting = _connection.isValid() ? SW_TRUE : SW_FALSE;
                if ( _connection.isValid() == false )
                {
                    finishStep( "reconnect.failed" );
                    _bFinished = SW_TRUE;
                }
                return;
            }
            case LoadBotAction::Login:
            {
                startLogin( step );
                return;
            }
            case LoadBotAction::Trade:
            {
                startTrade( step, now );
                return;
            }
            case LoadBotAction::Logout:
            {
                _awaitType               = AwaitType::Response;
                _pendingAccountOperation = AccountProtocol::Table::getIDOf<AccountLogoutMethod>();
                (void)_accountClient.logout();
                return;
            }
            case LoadBotAction::SocialFriendRandom:
            {
                const LoadBot* pOther           = _pRunner->findBot( _random.nextInt( 0, _pRunner->getBotCount() - 1 ) );
                const bool     bNoPeerAvailable = pOther == nullptr || pOther == this || pOther->getAccountID() == kInvalidAccountID;
                if ( bNoPeerAvailable )
                {
                    advance(); // 고를 상대가 아직 없다 — 건너뛴다(지표에 적지 않는다)
                    return;
                }
                _awaitType = AwaitType::Response;
                (void)_socialClient.call<SocialRequestFriendMethod>( SocialAccountRequest{ pOther->getAccountID() }, SW_DELEGATE_METHOD( OnlineReplyDelegate<SocialLinkReply>, &LoadBot::onFriendRequested, this ) );
                return;
            }
            default:
            {
                _awaitType = AwaitType::Response; // 응답이 그 자리에서 올 수 있다 — 보내기 전에
                if ( startRemoteStep( step ) == false )
                    finishStep( "unsupported" );
                return;
            }
        }
    }

    void LoadBot::startLogin( const LoadBotStep& step )
    {
        _awaitType      = AwaitType::Response;
        _bPasswordLogin = step.getParams<LoadBotModeParams>()._mode == LoadBotStep::kLoginModePassword ? SW_TRUE : SW_FALSE;
        if ( _bPasswordLogin == SW_TRUE )
        {
            _pendingAccountOperation = AccountProtocol::Table::getIDOf<AccountRegisterMethod>();                                  // 처음이면 가입 — 이름이 있으면 그대로 로그인
            (void)_accountClient.registerAccount( makeBotName( LoadBotInternal::kLoginNamePrefix ), LoadBotInternal::kPassword ); // 요청 id 는 쓰지 않는다 — 결과는 답(완료)으로 받는다
            return;
        }
        // 게스트 — 장치 비밀은 씨앗 · 봇 번호에서 정해진다(같은 시나리오를 다시 돌리면 같은 계정)
        uint8        arrSecret[LoginConstant::kDeviceSecretSize];
        const uint64 botKey = LoadBotInternal::makeBotKey( _pRunner->getScenario()._seed, _botIndex );
        for ( int32 wordIndex = 0; wordIndex < LoadBotInternal::kSecretWordCount; ++wordIndex )
        {
            const uint64 word = RandomMix::mix64( botKey + RandomMix::kGoldenRatio64 * static_cast<uint64>( wordIndex + 1 ) );
            Memory::copy( arrSecret + static_cast<size_t>( wordIndex ) * sizeof( uint64 ), &word, sizeof( uint64 ) );
        }
        _pendingAccountOperation = AccountProtocol::Table::getIDOf<AccountGuestLoginMethod>();
        (void)_accountClient.guestLogin( arrSecret );
    }

    bool LoadBot::startRemoteStep( const LoadBotStep& step )
    {
        const string& region = _pRunner->getScenario()._region;
        switch ( step._action )
        {
            case LoadBotAction::DirectoryStatus:
            {
                callKit<ServerDirectoryGetStatusMethod>( _directoryClient, OnlineNoBody{} );
                return true;
            }
            case LoadBotAction::DirectoryAssign:
            {
                const string&           type = step.getParams<LoadBotTypeParams>()._type;
                ServerAssignmentRequest request;
                request._type   = type.empty() ? string( LoadBotInternal::kDefaultType ) : type;
                request._region = region;
                callKit<ServerDirectoryAssignServerMethod>( _directoryClient, request ); // NoServer · Maintenance 결과는 실패로 센다
                return true;
            }
            case LoadBotAction::ChatJoin:
            {
                ChatChannelRequest request;
                request._channelID = step.getParams<LoadBotChannelParams>()._channel;
                callKit<ChatJoinMethod>( _chatClient, request );
                return true;
            }
            case LoadBotAction::ChatSend:
            {
                const LoadBotChatSendParams& params = step.getParams<LoadBotChatSendParams>();
                ChatSendRequest              request;
                request._channelID = params._channel;
                request._text      = expandText( params._text );
                callKit<ChatSendMethod>( _chatClient, request );
                return true;
            }
            case LoadBotAction::ChatHistory:
            {
                const LoadBotChatHistoryParams& params = step.getParams<LoadBotChatHistoryParams>();
                ChatHistoryRequest              request;
                request._channelID = params._channel;
                request._maxCount  = params._count;
                callKit<ChatHistoryMethod>( _chatClient, request );
                return true;
            }
            case LoadBotAction::SocialPresence:
            {
                const LoadBotPresenceParams&         params = step.getParams<LoadBotPresenceParams>();
                const optional<SocialPresenceStatus> status = LoadBotInternal::findStatus( params._status );
                if ( status.has_value() == false )
                    return false;
                SocialPresenceRequest request;
                request._status = *status;
                request._text   = params._activity;
                callKit<SocialSetPresenceMethod>( _socialClient, request );
                return true;
            }
            case LoadBotAction::LeaderboardTop:
            {
                const LoadBotBoardRangeParams& params = step.getParams<LoadBotBoardRangeParams>();
                LeaderboardTopRequest          request;
                request._boardID = params._board;
                request._count   = params._count;
                callKit<LeaderboardGetTopMethod>( _leaderboardClient, request );
                return true;
            }
            case LoadBotAction::LeaderboardAround:
            {
                const LoadBotBoardRangeParams& params = step.getParams<LoadBotBoardRangeParams>();
                LeaderboardAroundRequest       request;
                request._boardID = params._board;
                request._radius  = params._count;
                callKit<LeaderboardGetAroundMethod>( _leaderboardClient, request );
                return true;
            }
            case LoadBotAction::MatchmakingQueue:
            {
                MatchmakingModeRequest request;
                request._modeID = step.getParams<LoadBotModeParams>()._mode;
                request._region = region;
                (void)_matchmakingClient.call<MatchmakingQueueJoinMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingTicketReply>, &LoadBot::onQueueJoined, this ) );
                return true;
            }
            case LoadBotAction::PartyCreate:
            {
                callKit<MatchmakingPartyCreateMethod>( _matchmakingClient, OnlineNoBody{} ); // 결과는 onKitReply 로 온다
                return true;
            }
            case LoadBotAction::LiveOpsState:
            {
                (void)_liveOpsClient.requestLiveState( region, LoadBotInternal::kLiveOpsBuild, SW_DELEGATE_METHOD( OnlineReplyDelegate<LiveOpsStateReply>, &LoadBot::onKitReply<LiveOpsStateReply>, this ) );
                return true;
            }
            case LoadBotAction::EconomyWallet:
            {
                callKit<EconomyGetWalletMethod>( _economyClient, OnlineNoBody{} );
                return true;
            }
            case LoadBotAction::EconomyPurchase:
            {
                EconomyPurchaseRequest request;
                request._offerID = step.getParams<LoadBotOfferParams>()._offer;
                request._count   = LoadBotInternal::kPurchaseCount;
                callKit<EconomyPurchaseMethod>( _economyClient, request );
                return true;
            }
            case LoadBotAction::EconomyRedeem:
            {
                EconomyRedeemRequest request;
                request._storeName = string( LoadBotInternal::kFakeStoreName );
                request._payload   = makeReceiptPayload( step.getParams<LoadBotProductParams>()._product );
                callKit<EconomyRedeemReceiptMethod>( _economyClient, request );
                return true;
            }
            case LoadBotAction::MailboxClaimAll:
            {
                callKit<MailboxClaimAllMethod>( _mailboxClient, OnlineNoBody{} );
                return true;
            }
            case LoadBotAction::GuildCreate:
            {
                SocialTextRequest request;
                request._text = makeBotName( LoadBotInternal::kGuildNamePrefix );
                (void)_socialClient.call<SocialGuildCreateMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<GuildInfoReply>, &LoadBot::onGuildCreated, this ) );
                return true;
            }
            case LoadBotAction::GuildDeposit:
            {
                const LoadBotAssetParams& params = step.getParams<LoadBotAssetParams>();
                GuildAssetRequest         request;
                request._assetID = LedgerAssetID::parseOrEmpty( params._asset ); // 규칙 밖 글은 빈 id 로 보내 서버의 거절을 본다
                request._amount  = params._amount;
                callKit<SocialGuildDepositMethod>( _socialClient, request );
                return true;
            }
            case LoadBotAction::GuildWithdraw:
            {
                const LoadBotAssetParams& params = step.getParams<LoadBotAssetParams>();
                GuildAssetRequest         request;                               // 맡긴 사람을 비우면 공용 창고(이전 가능 자산) — 길드장인 봇이 꺼낸다
                request._assetID = LedgerAssetID::parseOrEmpty( params._asset ); // 규칙 밖 글은 빈 id 로 보내 서버의 거절을 본다
                request._amount  = params._amount;
                callKit<SocialGuildWithdrawMethod>( _socialClient, request );
                return true;
            }
            case LoadBotAction::LeaderboardSubmit:
            {
                const LoadBotBoardSubmitParams& params = step.getParams<LoadBotBoardSubmitParams>();
                LeaderboardSubmitRequest        request;
                request._boardID = params._board;
                request._score   = params._amount;
                callKit<LeaderboardSubmitScoreMethod>( _leaderboardClient, request );
                return true;
            }
            default:
            {
                return false;
            }
        }
    }

    void LoadBot::startGameSession( const NetSessionParams& params )
    {
        if ( _gameSession.start( params ) == false )
        {
            finishStep( "game.open" );
            return;
        }
        _awaitType = AwaitType::Game;
    }

    void LoadBot::startTicketGameSession( const NetGameTicket& ticket )
    {
        const LoadBotRunnerDesc& settings = _pRunner->getSettings();
        NetConnectCredentials    credentials;
        AccountClient::makeConnectCredentials( ticket, credentials );
        optional<NetSessionParams> params = NetSessionParams::tryMakeTicketClient( settings._gameAddress, credentials, engine::EngineScopeUtil::getSubsystem<NetSessionSubsystem>().getConnectSecurity() );
        credentials.secureZero();
        if ( params.has_value() == false )
        {
            finishStep( "game.ticket" ); // 까닭은 세션이 로그에 남겼다. 자격 없이 대신 붙지 않는다
            return;
        }
        params->_hostSettings._wireVersion = settings._gameWireVersion; // 봇에는 게임 콘텐츠가 없어 섞을 수 없다 — 서버가 알린 최종 값을 쓴다
        startGameSession( *params );
        params->_credentials.secureZero();
    }

    void LoadBot::pollGameSession()
    {
        switch ( _gameSession.getState() )
        {
            case AsyncLoadState::Ready:
            {
                finishStep( string_view{} );
                return;
            }
            case AsyncLoadState::Failed:
            {
                _gameSession.stop(); // 센 실패를 뒤의 `game_disconnect` 가 다시 세지 않는다
                finishStepFormat( "game.%#", EnumNameCache::getEnumName( _gameSession.getFailReason() ) );
                return;
            }
            case AsyncLoadState::Idle:
            case AsyncLoadState::Pending:
            {
                return;
            }
        }
    }

    void LoadBot::startPick( const LoadBotStep& step )
    {
        int32 totalWeight = 0;
        for ( const LoadBotStep& child : step._listStep )
        {
            totalWeight += child._weight;
        }
        int32 roll = _random.nextInt( 0, totalWeight - 1 ); // 읽기가 자식마다 `_weight` > 0 을 지켰다
        for ( size_t childIndex = 0; childIndex < step._listStep.size(); ++childIndex )
        {
            if ( roll < step._listStep[childIndex]._weight )
            {
                _listFrame.push_back( Frame{ &step._listStep, static_cast<int32>( childIndex ), 1, SW_TRUE } );
                return;
            }
            roll -= step._listStep[childIndex]._weight;
        }
    }

    void LoadBot::startTrade( const LoadBotStep& step, MonotonicNanoseconds now )
    {
        if ( _pRunner->findBot( _botIndex ^ 1 ) == nullptr )
        {
            advance(); // 짝이 없다(홀수 마지막 봇) — 건너뛴다(지표에 적지 않는다)
            return;
        }
        _listTradeLeg.clear();
        const LoadBotTradeParams& params = step.getParams<LoadBotTradeParams>();
        if ( ( _botIndex & 1 ) == 0 )
        {
            LedgerAssetAmount& leg = _listTradeLeg.emplace_back();                 // 신청하는 쪽만 내놓는다 — 받는 쪽은 빈 제시로 잠근다
            leg._assetID           = LedgerAssetID::parseOrEmpty( params._asset ); // 규칙 밖 글은 빈 id 로 보내 서버의 거절을 본다
            leg._amount            = params._amount;
        }
        _tradeProgress.start( _tradeClient.getSnapshot() );
        _bTradeInvited = SW_FALSE;
        _awaitType     = AwaitType::Trade;
        _waitUntil     = now + params._timeout;
    }

    void LoadBot::pollTrade( MonotonicNanoseconds now )
    {
        _listTradeReply.clear();
        (void)_tradeClient.pollReplies( _listTradeReply );
        for ( const TradeClientReply& reply : _listTradeReply )
        {
            const LoadBotTradeProgress::ReplyType type = _tradeProgress.applyReply( reply );
            if ( type == LoadBotTradeProgress::ReplyType::LateInvite )
                (void)_tradeClient.cancel( reply._snapshot._tradeID );
            if ( type != LoadBotTradeProgress::ReplyType::Failed )
                continue;
            if ( _tradeProgress.hasTrade() )
                (void)_tradeClient.cancel( _tradeProgress.getTradeID() ); // 짝이 시한까지 기다리지 않게 닫는다
            if ( reply._errorCode != OnlineError::kOk )
                finishStepFormat( "code%#", reply._errorCode );
            else
                finishStepFormat( "trade.result%#", static_cast<int64>( reply._result ) );
            return;
        }
        const TradeSnapshot& snapshot = _tradeClient.getSnapshot();
        _tradeProgress.applyInvite( snapshot, _accountID );
        const uint64          tradeID    = _tradeProgress.getTradeID();
        const optional<int32> sideIndex  = snapshot.findSideIndex( _accountID );
        const bool            bThisTrade = _tradeProgress.hasTrade() && snapshot._tradeID == tradeID && sideIndex.has_value();
        if ( bThisTrade && snapshot.isClosed() )
        {
            if ( snapshot._state != TradeState::Settled )
                finishStepFormat( "trade.closed%#", static_cast<int64>( snapshot._closeReason ) );
            else
                finishStep( string_view{} );
            return;
        }
        if ( now >= _waitUntil )
        {
            if ( _tradeProgress.hasTrade() )
                (void)_tradeClient.cancel( tradeID );
            finishStep( "trade.timeout" );
            return;
        }
        if ( _tradeProgress.isAwaitingReply() )
            return;
        const bool bInviter = ( _botIndex & 1 ) == 0;
        if ( _tradeProgress.hasTrade() == false )
        {
            const LoadBot* pPeer        = bInviter && _bTradeInvited == SW_FALSE ? _pRunner->findBot( _botIndex ^ 1 ) : nullptr;
            const bool     bPeerWaiting = pPeer != nullptr && pPeer->isWaitingTradeInvite() && pPeer->getDisplayName().empty() == false;
            if ( bPeerWaiting == false )
                return; // 받는 쪽은 신청을, 신청하는 쪽은 짝이 거래 단계에 오기를 기다린다
            _bTradeInvited = SW_TRUE;
            _tradeProgress.awaitReply( _tradeClient.invite( pPeer->getDisplayName() ) );
            return;
        }
        if ( bThisTrade == false )
            return; // 이 거래의 스냅샷이 아직 오지 않았다
        if ( snapshot._state == TradeState::Invited )
        {
            if ( *sideIndex == 1 )
                _tradeProgress.awaitReply( _tradeClient.respond( tradeID, true ) );
            return;
        }
        // 열린 거래 — 스냅샷마다 다음 명령 하나. 짝이 제시를 바꾸면 잠금이 풀린 스냅샷이 와서 다시 잠근다
        const TradeSide& own  = snapshot._arrSide[*sideIndex];
        const TradeSide& peer = snapshot._arrSide[1 - *sideIndex];
        if ( _listTradeLeg.empty() == false && own._offerRevision == 0 )
            _tradeProgress.awaitReply( _tradeClient.setOffer( tradeID, _listTradeLeg ) );
        else if ( own._bLocked == SW_FALSE )
            _tradeProgress.awaitReply( _tradeClient.lock( tradeID ) );
        else if ( peer._bLocked == SW_TRUE && own._bConfirmed == SW_FALSE )
            _tradeProgress.awaitReply( _tradeClient.confirm( tradeID ) ); // 지금 스냅샷의 두 제시 버전으로 확정한다
    }

    string LoadBot::makeBotName( string_view prefix ) const
    {
        StringBuilder<constant::buffer::kMax64> name;
        name.appendFormat( "%#%#_%#", prefix, _pRunner->getScenario()._seed, _botIndex );
        return name.toString();
    }

    string LoadBot::makeReceiptPayload( const string& productID )
    {
        // 가짜 스토어 영수증 `fake|<상품>|<거래 id>|ok` — 거래 id 는 실행마다(`getRunID`) · 봇마다 · 순번마다 달라 같은 계정이 다시 돌려도 새 지급이다
        StringBuilder<constant::buffer::kMax256> payload;
        payload.appendFormat( "%#|%#|lb%#.%#.%#.%#|ok", LoadBotInternal::kFakeStoreName, productID, _pRunner->getRunID(), _pRunner->getScenario()._seed, _botIndex, _sendSequence );
        ++_sendSequence;
        return payload.toString();
    }

    void LoadBot::finishStep( string_view errorKey )
    {
        _pRunner->getMutableMetrics().recordLatency( _pendingAction, _pRunner->getNow() - _requestStart, errorKey );
        _awaitType = AwaitType::None;
        _waitUntil = LoadBotRunner::kRunStart; // 시한(`wait_match` · `trade`)을 쓴 단계가 일찍 끝나도 다음 단계가 그 시한까지 기다리지 않는다
        advance();
    }

    void LoadBot::finishWithResult( uint16 errorCode, uint8 result )
    {
        if ( _bFinished == SW_TRUE || _awaitType != AwaitType::Response )
            return; // 내리는 중 · 늦게 온 응답
        if ( errorCode != 0 )
        {
            finishStepFormat( "code%#", errorCode );
            return;
        }
        if ( result != 0 )
        {
            finishStepFormat( "%#.result%#", LoadBotStep::toString( _pendingAction ), static_cast<int32>( result ) );
            return;
        }
        finishStep( string_view{} );
    }

    string LoadBot::expandText( const string& text )
    {
        string expanded = StringUtil::replace( text, LoadBotInternal::kBotPlaceholder, to_string( _botIndex ) );
        expanded        = StringUtil::replace( expanded, LoadBotInternal::kSequencePlaceholder, to_string( _sendSequence ) );
        ++_sendSequence;
        return expanded;
    }

    void LoadBot::pollNotifications()
    {
        _listChatMessage.clear();
        _chatClient.makeMessagePoller().takeAll( _chatToken, _listChatMessage );
        _listPartySnapshot.clear();
        _matchmakingClient.makePartyPoller().takeAll( _partyToken, _listPartySnapshot );
        _listPartyInvite.clear();
        _matchmakingClient.makeInvitePoller().takeAll( _inviteToken, _listPartyInvite );
        _listLobbySnapshot.clear();
        _matchmakingClient.makeLobbyPoller().takeAll( _lobbyToken, _listLobbySnapshot );
        _listNewMail.clear();
        _mailboxClient.makeNewMailPoller().takeAll( _mailboxToken, _listNewMail ); // 새 우편은 `mailbox_claim_all` 이 받는다 — 알림은 비우기만 한다
        _listTradeUpdate.clear();
        (void)_tradeClient.pollUpdates( _listTradeUpdate ); // 거래 단계는 클라이언트의 스냅샷을 본다 — 알림은 비우기만 한다
        _listSocialNotification.clear();
        _socialClient.makeNotificationPoller().takeAll( _socialToken, _listSocialNotification );
        for ( const SocialNotification& notification : _listSocialNotification )
        {
            if ( notification._type == SocialNotificationType::FriendRequested ) // 받은 신청은 바로 수락한다(측정하지 않는다)
                (void)_socialClient.call<SocialRespondFriendMethod>( SocialRespondRequest{ notification._otherID, SW_TRUE }, OnlineReplyDelegate<SocialLinkReply>{} );
        }
    }

    void LoadBot::pollAccountReplies()
    {
        _listAccountReply.clear();
        (void)_accountClient.pollReplies( _listAccountReply );
        for ( const AccountClientReply& reply : _listAccountReply )
        {
            if ( reply._bAutomatic == SW_TRUE )
            {
                if ( _awaitType == AwaitType::Ready ) // 다시 연결 — 재접속 응답까지
                {
                    _awaitType = AwaitType::Response;
                    finishWithResult( reply._errorCode, static_cast<uint8>( reply._result._result ) );
                }
                continue;
            }
            if ( _awaitType != AwaitType::Response || reply._operation != _pendingAccountOperation )
                continue;
            if ( reply.isReplyOf<AccountRegisterMethod>() )
            {
                _pendingAccountOperation = AccountProtocol::Table::getIDOf<AccountLoginMethod>(); // 가입 결과(이미 있음 포함)와 상관없이 로그인
                (void)_accountClient.login( makeBotName( LoadBotInternal::kLoginNamePrefix ), LoadBotInternal::kPassword );
                continue;
            }
            if ( reply.isReplyOf<AccountIssueGameTicketMethod>() && reply.isOk() )
            {
                startTicketGameSession( reply._ticket );
                continue;
            }
            const bool bLoggedIn = reply.isOk() && ( reply.isReplyOf<AccountLoginMethod>() || reply.isReplyOf<AccountGuestLoginMethod>() );
            if ( bLoggedIn )
            {
                _accountID   = reply._grant._identity._accountID;
                _displayName = reply._grant._identity._displayName;
                _tradeClient.setAccountID( _accountID );
            }
            finishWithResult( reply._errorCode, static_cast<uint8>( reply._result._result ) );
        }
    }

    void LoadBot::pollMatchResult( MonotonicNanoseconds now )
    {
        _listMatchAssignment.clear();
        _matchmakingClient.makeMatchPoller().takeAll( _matchToken, _listMatchAssignment );
        if ( const MatchAssignment* const pAssignment = _matchProgress.takeResult( _listMatchAssignment ) )
        {
            if ( pAssignment->_result == MatchQueueResult::Found )
            {
                _pRunner->getMutableMetrics().recordMatch( pAssignment->_matchID );
                finishStep( string_view{} );
                return;
            }
            finishStepFormat( "wait_match.outcome%#", static_cast<int64>( pAssignment->_result ) );
            return;
        }
        if ( _matchProgress.hasTicket() && now < _waitUntil )
            return;
        // 줄을 남기면 다음 줄서기가 `AlreadyQueued` 로 거절된다. 답을 받고 나서 다음 단계로 간다. 티켓이 없어도(줄서기 실패 · 응답을 잃음) 서버에는 남았을 수 있다
        _awaitType = AwaitType::Response; // 응답이 그 자리에서 올 수 있다 — 보내기 전에
        (void)_matchmakingClient.call<MatchmakingQueueLeaveMethod>( SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingTicketReply>, &LoadBot::onQueueLeft, this ) );
    }

    void LoadBot::onQueueJoined( const OnlineResult<MatchmakingTicketReply>& result )
    {
        if ( result.isOk() )
            _matchProgress.start( result._reply._ticketID );
        onKitReply( result );
    }

    void LoadBot::onQueueLeft( const OnlineResult<MatchmakingTicketReply>& /*result*/ )
    {
        if ( _bFinished == SW_TRUE || _awaitType != AwaitType::Response )
            return; // 내리는 중
        const string_view errorKey = _matchProgress.hasTicket() ? "wait_match.timeout" : "wait_match.noticket";
        _matchProgress.clear();
        finishStep( errorKey );
    }

    void LoadBot::onGuildCreated( const OnlineResult<GuildInfoReply>& result )
    {
        // 같은 씨앗으로 다시 돌리면(저장소가 남는 PostgreSQL) 게스트 계정이 같아 이미 길드에 있다 — 창고 단계가 그 길드를 쓴다
        const bool bAlreadyIn = result._errorCode == OnlineError::kOk && result._reply._result == SocialResult::AlreadyInGuild;
        finishWithResult( result._errorCode, bAlreadyIn ? uint8{ 0 } : static_cast<uint8>( result._reply._result ) );
    }

    void LoadBot::onFriendRequested( const OnlineResult<SocialLinkReply>& result )
    {
        const SocialResult reply          = result._reply._result;
        const bool         bAlreadyLinked = result._errorCode == OnlineError::kOk && ( reply == SocialResult::AlreadyFriend || reply == SocialResult::AlreadyRequested );
        finishWithResult( result._errorCode, bAlreadyLinked ? uint8{ 0 } : static_cast<uint8>( reply ) );
    }
} // namespace sw
