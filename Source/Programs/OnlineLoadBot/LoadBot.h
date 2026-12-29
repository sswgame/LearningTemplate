/**
 * @file LoadBot.h
 * @brief 봇 하나 — 연결 하나의 `OnlineServiceClient`(공유 엔드포인트 모드)와 키트 클라이언트 열(계정 · 서버 디렉터리 · 채팅 · 친구 · 순위 · 매칭 · 라이브 운영 · 경제 · 우편 · 거래),
 *        단계 스택(반복), 기다림 · 응답 대기 상태입니다. 응답이 오면 지연을 지표에 적고 다음 단계로 갑니다.
 * @details - 키트 클라이언트를 그대로 쓴다 — 봇이 측정하는 것은 실제 게임 클라이언트가 내는 와이어다.
 *          - 받은 알림(채팅 메시지 · 친구 알림 · 파티 갱신)은 틱마다 비운다. 친구 신청을 받으면 바로 수락한다(측정하지 않는다).
 *          - 원장 경로: 구매 · 가짜 스토어 영수증 · 우편 모두 받기 · 거래 · 길드 창고 · 점수 제출. 거래는 짝 봇(번호 ^ 1)과 둘이서 한다 — 짝수 봇이 신청하고 내놓고,
 *            둘 다 받은 스냅샷(`TradeClient::getSnapshot`)을 보고 다음 명령(수락 · 제시 · 잠금 · 확정)을 하나씩 낸다. 짝이 없으면(홀수 마지막 봇) 건너뛴다.
 *          - 실행기 스레드 하나에서 돈다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountClient.h"
#include "Game/Framework/Kits/Feature/Online/Chat/Runtime/ChatClient.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyClient.h"
#include "Game/Framework/Kits/Feature/Online/Leaderboard/Runtime/LeaderboardClient.h"
#include "Game/Framework/Kits/Feature/Online/LiveOps/Runtime/LiveOpsClient.h"
#include "Game/Framework/Kits/Feature/Online/Mailbox/Runtime/MailboxClient.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchmakingClient.h"
#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Runtime/ServerDirectoryClient.h"
#include "Game/Framework/Kits/Feature/Online/Social/Runtime/SocialClient.h"
#include "Game/Framework/Kits/Feature/Online/Trade/Runtime/TradeClient.h"
#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Service/OnlineServiceClient.h"

#include "Programs/OnlineLoadBot/LoadBotScenario.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Message/StreamFrameDecoder.h"
#include "Foundation/Network/NetConnectionState.h"
#include "Foundation/Network/Transport/StreamTransportDesc.h"
#include "Foundation/Network/Transport/UDPNetTransport.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct NetSessionParams;

    /**
     * @class LoadBotGameSession
     * @brief 봇의 게임 UDP 세션 하나 — 전용 서버의 게임 포트(UDP)에 붙는 클라이언트 `NetEndpoint` 입니다(서버 디버깅 S5: Profiler 탭이 보는 `net.stats` 는 이 세션의 것이다). 실행기 스레드 하나에서만 부릅니다.
     * @details 서비스 연결(TCP — 로그인 · 채팅 …)과 따로 산다. 봇 수천이 한 스레드에서 `update` 로 펌프하므로 네트워크 스레드를 두지 않는다(`NetEndpointThread` 는 봇마다 스레드).
     *          연결 인자는 게임 클라이언트와 같은 `NetSessionParams` 다. 접속 티켓이 실렸으면(`NetSessionSubsystem::tryMakeTicketClientParams`) 전용 서버에 암호화로, 없으면 로컬 서버에 평문으로 붙는다.
     *          게임 안 메시지는 보내지 않고 받은 것은 비우기만 한다(연결 유지 패킷과 RTT 가 서버 쪽 연결 통계를 채운다 — 서버의 연결 수 · 틱 · 드레인을 재는 것이 목적이다).
     */
    class LoadBotGameSession
    {
    public:
        ENUM()
        enum class State : uint8
        {
            Idle = 0,
            Connecting,
            Connected,
            Failed ///< 거절 · 시간 초과 · 끊김 — `getFailReason` 이 까닭
        };

        LoadBotGameSession() = default;
        ~LoadBotGameSession() { stop(); }

        LoadBotGameSession( const LoadBotGameSession& )            = delete;
        LoadBotGameSession& operator=( const LoadBotGameSession& ) = delete;

        /** @brief 소켓을 열고 @p params 의 서버에 연결을 시작합니다. 이미 있으면 먼저 닫습니다. 소켓을 열 수 없으면 false 입니다. 자격은 이 호출 안에서 복사합니다. */
        [[nodiscard]] bool start( const NetSessionParams& params );
        /** @brief 연결을 끊고 소켓을 닫습니다. 두 번 불러도 됩니다. */
        void stop();
        /** @brief 호스트를 돌리고 사건으로 상태를 갱신합니다. @p now 는 실행기 시계(`LoadBotRunner::getNow`)입니다. */
        void update( MonotonicNanoseconds now );

        State               getState() const { return _state; }
        NetDisconnectReason getFailReason() const { return _failReason; }

    private:
        UDPNetTransport     _transport{};
        NetEndpoint         _host{};
        NetInbound          _inbound{}; ///< 틱마다 다시 쓴다
        NetDisconnectReason _failReason{ NetDisconnectReason::None };
        State               _state{ State::Idle }; ///< `Idle` 이 아니면 소켓 · 호스트가 열려 있다(`start` 가 연 뒤에는 `Failed` 여도 `stop` 이 닫는다)
    };

    /**
     * @class LoadBotTradeProgress
     * @brief 거래 단계 하나의 상태 — 이 단계의 거래 id 와 답을 기다리는 명령 하나입니다. 보내기는 봇이 하고, 받은 답 · 스냅샷이 이 단계의 것인지는 여기서만 가린다.
     */
    class LoadBotTradeProgress
    {
    public:
        ENUM()
        enum class ReplyType : uint8
        {
            Ignored = 0, ///< 기다리는 명령의 답이 아니다(지난 단계의 취소 · 시한을 넘긴 명령)
            LateInvite,  ///< 지난 단계가 시한까지 답을 못 받은 신청이 성사됐다 — 그 거래를 닫아야 두 계정이 다음 신청에서 `AlreadyTrading` · `PeerBusy` 를 받지 않는다
            Accepted,
            Failed
        };

        /** @brief 새 단계를 시작합니다. 짝은 이 봇이 단계에 온 뒤에만 신청하므로 @p lastSnapshot 의 거래는 지난 것이다. */
        void start( const TradeSnapshot& lastSnapshot );
        /** @brief 거래 명령 하나를 냈다 — @p requestID 의 답이 올 때까지 다음 명령을 내지 않는다. 클라이언트가 보내지 않고 거절한 명령(`TradeClient::refuse`)은 0 이다. */
        void awaitReply( uint64 requestID );
        /** @brief 답 하나를 가립니다. 기다리던 답이면 기다림을 풀고, 신청의 답이면 그 거래를 이 단계의 거래로 삼는다. */
        [[nodiscard]] ReplyType applyReply( const TradeClientReply& reply );
        /** @brief 받는 쪽 — @p snapshot 이 @p accountID 가 받은 새 신청이면 이 단계의 거래로 삼는다. */
        void applyInvite( const TradeSnapshot& snapshot, AccountID accountID );

        /** @brief 이 단계의 거래입니다(0 이면 아직 없다). */
        uint64 getTradeID() const { return _tradeID; }
        bool   hasTrade() const { return _tradeID != 0; }
        bool   isAwaitingReply() const { return _bAwaitingReply == SW_TRUE; }

    private:
        uint64 _tradeID{ 0 };
        uint64 _staleTradeID{ 0 }; ///< 단계를 시작할 때 스냅샷에 남아 있던 지난 거래
        uint64 _requestID{ 0 };    ///< 답을 기다리는 명령의 요청 번호(`_bAwaitingReply` 일 때만 뜻이 있다)
        uint8  _bAwaitingReply{ SW_FALSE };
    };

    /**
     * @class LoadBotMatchProgress
     * @brief 봇이 선 줄의 티켓 하나입니다. 받은 매칭 결과가 이 줄의 것인지는 여기서만 가린다.
     */
    class LoadBotMatchProgress
    {
    public:
        /** @brief 줄을 섰다 — 줄서기 응답의 티켓입니다. */
        void start( uint64 ticketID ) { _ticketID = ticketID; }
        void clear() { _ticketID = 0; }
        bool hasTicket() const { return _ticketID != 0; }
        /** @brief 이 줄의 결과를 찾아 줄을 끝냅니다. 지난 줄의 늦은 결과는 건너뜁니다. 없으면 nullptr 이고 줄은 그대로다. 반환값은 @p assignments 의 항목입니다. */
        [[nodiscard]] const MatchAssignment* takeResult( const vector<MatchAssignment>& assignments );

    private:
        uint64 _ticketID{ 0 };
    };

    class LoadBotRunner;
    class NetRequestClient;
    class StreamMessageEndpoint;

    /**
     * @class LoadBot
     * @brief 봇 하나입니다.
     */
    class LoadBot
    {
    public:
        LoadBot( LoadBotRunner* pRunner, int32 botIndex );
        ~LoadBot();

        LoadBot( const LoadBot& )            = delete;
        LoadBot& operator=( const LoadBot& ) = delete;

        /** @brief 서버에 연결을 겁니다(실행기가 늘리는 순서대로 부른다). */
        void start();
        void shutdown();

        /** @brief 단계를 진행합니다(기다림 · 응답 대기면 시한만 본다). 시나리오를 다 돌았거나 연결을 잃고 멈췄으면 false. */
        bool update( MonotonicNanoseconds now );

        /**
         * @brief 시나리오를 다 돌지 못한 봇을 멈추고 하던 동작에 오류 @p errorKey 하나를 적습니다. 끝난 봇이면 아무것도 하지 않습니다.
         * @details 실행 시한(실행기가 `run.timeout` 으로 부른다)과 연결을 잃은 봇이 같은 길로 멈춘다 — 다 돌지 못했는데 오류 없이 끝나는 길을 두지 않는다.
         */
        void fail( string_view errorKey );

        // 실행기가 넘긴다 — 이 봇의 연결 사건
        void handleOpened( StreamMessageEndpoint* pEndpoint, NetRequestClient* pRequestClient, StreamConnectionHandle handle );
        void handleFrame( StreamFrameType type, const uint8* pBody, int32 bodySize );
        void handleClosed( StreamCloseReason reason );

        bool                   isFinished() const { return _bFinished == SW_TRUE; }
        bool                   isConnectionOpen() const { return _bConnectionOpen == SW_TRUE; }
        StreamConnectionHandle getConnection() const { return _connection; }
        AccountID              getAccountID() const { return _accountID; }
        const string&          getDisplayName() const { return _displayName; }
        /** @brief 거래 단계에서 짝의 신청을 기다리는 중인가 — 신청하는 짝이 이것을 보고 신청을 낸다(받을 쪽이 단계에 오기 전에 내면 그 쪽이 단계를 지나 버린다). */
        bool isWaitingTradeInvite() const { return _awaitType == AwaitType::Trade && _tradeProgress.hasTrade() == false; }

    private:
        struct Frame
        {
            const vector<LoadBotStep>* _pSteps{ nullptr };
            int32                      _stepIndex{ 0 };
            int32                      _repeatRemaining{ 1 };
            uint8                      _bSingle{ SW_FALSE }; ///< `pick` 이 고른 단계 하나만 돈다
        };

        ENUM()
        enum class AwaitType : uint8
        {
            None = 0,
            Response, ///< 키트 응답 · 계정 응답(GameConnect 의 접속 티켓 포함)
            Match,    ///< 매칭 결과 알림
            Closed,   ///< Disconnect — 닫힘
            Ready,    ///< Reconnect — Hello(+ 재접속)
            Game,     ///< GameConnect — 게임 UDP 연결이 열리거나 실패할 때까지
            Trade     ///< Trade — 거래가 닫히거나(정산 · 실패 · 취소) 시한까지
        };

        const LoadBotStep* findCurrentStep() const;
        void               advance();
        void               startStep( const LoadBotStep& step, MonotonicNanoseconds now );
        void               startLogin( const LoadBotStep& step );
        bool               startRemoteStep( const LoadBotStep& step );
        void               finishStep( string_view errorKey );
        /** @brief 오류 키를 @p pFormat 으로 짜서 `finishStep` 합니다. 정의는 LoadBot.cpp 에 있다 — 그 TU 만 부른다. */
        template <typename... TArgs>
        void   finishStepFormat( const utf8* pFormat, const TArgs&... args );
        void   finishWithResult( uint16 errorCode, uint8 result );
        string expandText( const string& text );
        void   pollNotifications();
        void   pollAccountReplies();
        void   pollMatchResult( MonotonicNanoseconds now );
        void   startGameSession( const NetSessionParams& params );
        /** @brief 받은 접속 티켓으로 전용 서버의 게임 포트에 붙기 시작합니다. */
        void startTicketGameSession( const NetGameTicket& ticket );
        void pollGameSession();
        void startPick( const LoadBotStep& step );
        void startTrade( const LoadBotStep& step, MonotonicNanoseconds now );
        void pollTrade( MonotonicNanoseconds now );
        /** @brief 머리 @p prefix 에 씨앗 · 봇 번호를 붙인 이름입니다(계정 · 길드). */
        string makeBotName( string_view prefix ) const;
        string makeReceiptPayload( const string& productID );
        /** @brief 연결과 게임 세션을 닫고 끝냅니다. 오류는 적지 않으므로 시나리오를 다 돈 봇에만 부릅니다(그 밖은 `fail`). */
        void stop();

        /** @brief 키트 응답 처리기입니다(지연 · 오류만 본다). 응답 타입마다 하나가 생긴다 — 결과 칸이 없는 응답은 끝났으면 0 이다. */
        template <typename TReply>
        void onKitReply( const OnlineResult<TReply>& result )
        {
            if constexpr ( OnlineReplyHasResult<TReply>::value )
                finishWithResult( result._errorCode, static_cast<uint8>( result._reply._result ) );
            else
                finishWithResult( result._errorCode, 0 );
        }

        /** @brief 키트 @p client 의 메서드 @p TKey 를 부르고 응답을 `onKitReply` 로 받습니다. */
        template <typename TKey, typename TClient>
        void callKit( TClient& client, const typename TClient::template MethodOf<TKey>::Request& request )
        {
            (void)client.template call<TKey>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<typename TClient::template MethodOf<TKey>::Reply>, &LoadBot::onKitReply<typename TClient::template MethodOf<TKey>::Reply>, this ) );
        }

        /** @brief 길드 만들기 응답입니다. 이미 든 길드(`AlreadyInGuild`)는 성공으로 센다 — 그 밖의 키트 응답은 `onKitReply` 가 받는다. */
        void onGuildCreated( const OnlineResult<GuildInfoReply>& result );
        /** @brief 친구 신청 응답입니다. 무작위로 고른 상대가 이미 친구이거나 이미 신청한 사람이면(`AlreadyFriend` · `AlreadyRequested`) 성공으로 센다 — 상한 초과 같은 나머지는 오류다. */
        void onFriendRequested( const OnlineResult<SocialLinkReply>& result );
        /** @brief 줄서기 응답입니다. 성공이면 그 티켓을 적어 `wait_match` 가 그 결과만 받는다. */
        void onQueueJoined( const OnlineResult<MatchmakingTicketReply>& result );
        /** @brief 결과를 받지 못한 `wait_match` 가 줄에서 빠진 응답입니다. 여기서 단계가 실패로 끝난다. */
        void onQueueLeft( const OnlineResult<MatchmakingTicketReply>& result );

    private:
        OnlineServiceClient        _client;
        AccountClient              _accountClient;
        ServerDirectoryClient      _directoryClient;
        ChatClient                 _chatClient;
        SocialClient               _socialClient;
        LeaderboardClient          _leaderboardClient;
        MatchmakingClient          _matchmakingClient;
        LiveOpsClient              _liveOpsClient;
        EconomyClient              _economyClient;
        MailboxClient              _mailboxClient;
        TradeClient                _tradeClient;
        LoadBotGameSession         _gameSession;
        ConsumerToken              _chatToken;
        ConsumerToken              _socialToken;
        ConsumerToken              _partyToken;
        ConsumerToken              _inviteToken;
        ConsumerToken              _lobbyToken;
        ConsumerToken              _matchToken;
        ConsumerToken              _mailboxToken;
        DeterministicRandom32      _random;
        LoadBotSchedule            _schedule; ///< 기다림이 끝나는 시각과 지연을 잴 기준 시각이다(시나리오 `_pacing`)
        vector<Frame>              _frames;
        vector<AccountClientReply> _accountReplies;
        vector<ChatMessage>        _chatMessages;
        vector<SocialNotification> _socialNotifications;
        vector<MatchAssignment>    _matchAssignments;
        vector<PartySnapshot>      _partySnapshots;
        vector<PartyInvite>        _partyInvites;
        vector<LobbySnapshot>      _lobbySnapshots;
        vector<MailboxNewMail>     _newMails;
        vector<TradeClientReply>   _tradeReplies;
        vector<TradeClientUpdate>  _tradeUpdates;
        vector<LedgerAssetAmount>  _tradeLegs;   ///< 이 거래에서 내놓을 것(신청하는 짝수 봇만)
        string                     _displayName; ///< 로그인 응답의 표시 이름 — 짝이 거래 신청에 쓴다
        LoadBotRunner*             _pRunner;
        StreamConnectionHandle     _connection;
        AccountID                  _accountID;
        LoadBotTradeProgress       _tradeProgress;
        LoadBotMatchProgress       _matchProgress;
        MonotonicNanoseconds       _waitUntil;
        MonotonicNanoseconds       _requestStart; ///< 지연을 잴 기준 시각이다. 열린 루프면 보내려던 시각이다
        int32                      _botIndex;
        int32                      _sendSequence;
        uint16                     _pendingAccountOperation;
        LoadBotAction              _pendingAction;
        AwaitType                  _awaitType;
        uint8                      _bPasswordLogin;
        uint8                      _bConnecting; ///< 연결을 걸었고 열림 · 닫힘을 기다린다
        uint8                      _bConnectionOpen;
        uint8                      _bFinished;
        uint8                      _bTradeInvited; ///< 신청하는 봇이 신청을 냈다
    };
} // namespace sw
