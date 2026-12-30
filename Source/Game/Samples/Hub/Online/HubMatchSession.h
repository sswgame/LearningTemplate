/**
 * @file HubMatchSession.h
 * @brief 허브의 매치 세션입니다. 줄 서기 · 배정 · 접속 티켓 · 매치 서버 접속 · 허브로 돌아오기의 걸음을 돌립니다.
 * @details 매치형 미니게임(`hub.minigames.xml` 의 `shooter3d_match`)의 매칭 창구(`IMinigameMatchmaking`)다. 입구가 열면 정의의 매칭 모드(`hub.matchmodes.xml`)에 줄을 서고, 배정 알림
 *          (`MatchAssignment`)을 받으면 배정된 게임 서버의 접속 티켓을 청해 허브 세션을 떠나 그 서버에 붙은 뒤 그 미니게임으로 들어간다. 혼자 하는 허브도 같다 — 판은 늘 매치 서버가 돈다.
 *          붙지 못하거나 판 도중 서버를 잃으면 허브로 돌아온다. 판이 끝나면 점수는 매치 서버가 정의의 순위표에 내고(`ILeaderboardScoreSink` — 클라이언트 제출은 그 보드가 거절한다),
 *          접속했던 허브로 새 티켓을 받아 돌아온다. 줄 · 배정 · 접속 허가(티켓 · 명단) · 점수는 서버가 판정한다 — 이 객체는 요청하고 옮길 뿐이다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountTypes.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchmakingProtocol.h"
#include "Game/Framework/Runtime/Base/Minigame/IMinigameMatchmaking.h"
#include "Game/Framework/Runtime/Online/Service/OnlineProtocolClient.h"

#include "Foundation/Network/NetAddress.h"
#include "Foundation/Network/NetConnectionState.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameInstance;
    class JoinedLobby;
    class OnlineSessionSubsystem;
    class SessionKickClient;
    struct NetShutdownNotification;

    /** @brief 매치 세션 하나의 걸음입니다. 매치는 한 번에 하나다. */
    ENUM()
    enum class HubMatchState : uint8
    {
        None = 0,     ///< 매치가 없다
        Queued,       ///< 줄에 섰다 — 배정을 기다린다(허브에 그대로 있다)
        MatchTicket,  ///< 배정됐다 — 매치 서버의 접속 티켓을 기다린다
        MatchConnect, ///< 허브 세션을 떠났다 — 매치 서버에 붙기를 기다린다
        Playing,      ///< 매치 미니게임 안이다
        Leaving,      ///< 판이 끝났다 — 허브 씬이 서기를 기다린다
        HubLost,      ///< 허브 서버를 잃었다 — 씬의 처리기가 내려간 다음 프레임에 다시 붙거나 세션 전 자리로 돌아간다
        HubTicket,    ///< 허브 씬이 섰다 — 허브 서버의 접속 티켓을 기다린다
        RoomQueued,   ///< 방 설정을 바꿔 로비를 만들었다 — 로비 경기의 배정을 기다린다(허브에 그대로 있다)
    };

    /**
     * @class HubMatchSession
     * @brief 매치 세션 하나의 걸음과 떠나온 허브입니다. `HubOnlineFlow` 가 들고 돌리며, 게임이 매칭 창구로 게임 범위에 겁니다. 게임 스레드에서 씁니다.
     */
    REFLECT( DevReflect )
    class HubMatchSession final : public IMinigameMatchmaking
    {
    public:
        REFLECT_BODY( DevReflect );
        static constexpr const utf8* kResultDisconnected = "disconnected"; ///< 판 도중 서버를 잃고 나온 결과 이름

        /** @param lobby 방 설정을 바꾼 판의 방과 로비 경기의 미니게임입니다. @param sessionKick 내보내진 까닭을 읽습니다. 둘 다 이 객체보다 오래 산다. */
        HubMatchSession( JoinedLobby& lobby, SessionKickClient& sessionKick );
        HubMatchSession( const HubMatchSession& )            = delete; // 응답 델리게이트가 this 를 가리킨다
        HubMatchSession& operator=( const HubMatchSession& ) = delete;

        // IMinigameMatchmaking
        [[nodiscard]] bool requestMatch( const MinigameDef& definition ) override;
        [[nodiscard]] bool isLocalPlayer( const GameObject& activator ) const override;

        /** @brief 허브 서버 @p address 에 접속 티켓(gamesettings `onlineHubServerID`)으로 붙습니다 — 티켓을 청하고 답이 오면 세션을 엽니다. 허브 이름이 없거나 매치 중이면 알리고 false 입니다. */
        [[nodiscard]] bool requestJoinHub( OnlineSessionSubsystem& session, const NetAddress& address );

        /** @brief 허브 서버를 잃었는지(거절당했는지) 봅니다 — 다시 붙거나(`shouldReconnectHub`) 세션 전 자리로 돌아갑니다(`GameInstance::leaveServerWorld`). 계정 없이 붙은 허브도 본다. */
        void updateHubLoss( OnlineSessionSubsystem& session, GameInstance& instance );
        /** @brief 앞 프레임에 받아 둔 티켓으로 기다리던 세션(매치 · 허브)을 엽니다. */
        void openTicketSession( OnlineSessionSubsystem& session );
        /** @brief 배정 알림을 꺼내고 매치 서버 접속 · 매치에서 나온 뒤의 걸음을 돌립니다. */
        void update( OnlineSessionSubsystem& session );
        /** @brief 티켓이 왔습니다 — 씬의 링크를 떼고 티켓을 맡겨 둡니다(다음 프레임의 `openTicketSession` 이 연다). */
        void onGameTicket( const NetGameTicket& ticket );
        /** @brief 티켓을 받지 못했습니다 — 매치 전이면 허브에 남고, 돌아오는 길이면 서버의 허브를 떠납니다. */
        void onGameTicketRefused();
        /** @brief 계정이 바뀌었습니다 — 배정을 기다리던 줄 · 방을 잊습니다. */
        void clearWaiting();

        /** @brief 받은 배정의 경기 id 입니다. 아직 없으면 0 입니다. */
        uint64        getMatchID() const { return _assignment._matchID; }
        HubMatchState getMatchState() const { return _matchState; }
        /** @brief 마지막 줄 서기의 결과입니다(업무 결과 또는 공통 범주). */
        const MatchmakingServiceResult& getLastQueueResult() const { return _lastQueueResult; }

    private:
        /** @brief 지금 허브를 떠나 매치 @p minigame 에 갈 수 있는지입니다. 갈 수 없으면 까닭을 남기고 false 입니다. */
        [[nodiscard]] bool canLeaveForMatch( OnlineSessionSubsystem& session, string_view minigame ) const;
        void               onQueueJoined( const OnlineResult<MatchmakingTicketReply>& result );
        /** @brief 방 설정을 바꾼 판의 걸음입니다 — 로비 만들기 → 시작(방장의 준비는 서버가 보지 않는다). 배정은 대기열과 같은 알림(`pollMatches`)으로 온다. */
        void onRoomLobbyCreated( const OnlineResult<MatchmakingLobbyReply>& result );
        void onRoomLobbyStarted( const OnlineResult<MatchmakingLobbyReply>& result );
        /** @brief 방을 만들거나 시작하지 못했습니다 — 알리고 방 대기를 끝냅니다. */
        void failRoomMatch( const OnlineResult<MatchmakingLobbyReply>& result );
        /** @brief 매칭 클라이언트의 배정 알림을 꺼냅니다. 처음 부를 때 알림 표를 받습니다. */
        void pollMatches( OnlineSessionSubsystem& session );
        /** @brief 매치 서버에 붙었는지 봅니다 — 붙었으면 미니게임으로 들어가고, 붙지 못했으면 허브로 돌아갑니다. */
        void updateMatchConnect( OnlineSessionSubsystem& session );
        /** @brief 매치 미니게임에서 나왔는지 보고(판 도중 서버를 잃으면 나오게 하고) 허브 세션으로 돌아갑니다. */
        void updateMatchExit( OnlineSessionSubsystem& session );
        /** @brief 배정된 매치로 옮기기 시작합니다 — 지금 허브를 적어 두고 매치 서버의 티켓을 청합니다. */
        void startMatch( OnlineSessionSubsystem& session );
        /** @brief 떠나온 허브에 다시 붙을 수 있는지입니다 — 한도(`onlineHubReconnect`)가 있고, 티켓으로 붙었던 허브는 로그인과 허브 서버 이름이 있어야 새 티켓을 청한다. */
        [[nodiscard]] bool canReturnToHub( OnlineSessionSubsystem& session ) const;
        /** @brief 서버의 허브를 떠나기 시작합니다 — 링크를 먼저 떼고, 씬의 처리기가 내려간 다음 프레임에 세션을 닫고 세션 전 자리로 보낸다. */
        void leaveHub();
        /** @brief 떠나온 허브에 다시 붙습니다(티켓으로 붙었던 허브면 새 티켓을 청한다). 떠나온 허브가 없으면 매치를 끝낸다. */
        void reconnectHub( OnlineSessionSubsystem& session );
        /** @brief 매치를 잊습니다(줄 · 배정 · 떠나온 허브). */
        void clearMatch();
        /**
         * @brief 잃은 허브에 다시 붙을지입니다 — 시간 초과 · 줄 넘침(회선 · 서버가 죽음, 앱이 멈춘 동안 밀림)과 서버 재시작이면 붙고, 점검 · 운영자 종료 · 추방이면 붙지 않습니다.
         * @details 까닭 없이 서버가 닫은 것(`Remote`)은 추방이나 같은 계정의 다른 접속일 수 있다 — 저절로 다시 붙으면 두 쪽이 서로 밀어낸다.
         */
        FUNCTION( TestCallable )
        static bool shouldReconnectHub( NetDisconnectReason reason, const optional<NetShutdownNotification>& notification );

    private:
        JoinedLobby&             _lobby;
        SessionKickClient&       _sessionKick;
        vector<MatchAssignment>  _listAssignmentScratch;
        ConsumerToken            _matchToken;    ///< 매칭 클라이언트의 알림 표(세션의 클라이언트가 먼저 사라지면 게이트가 표를 놓는다)
        MatchAssignment          _assignment;    ///< 받은 배정(`_matchID` 가 0 이면 없다)
        optional<NetGameTicket>  _pendingTicket; ///< 받은 접속 티켓 — 앞 세션의 처리기가 내려간 다음 프레임에 연다
        hashed_string            _matchMinigame; ///< 줄에 선 매치형 미니게임
        NetAddress               _hubAddress;    ///< 매치로 옮기며 떠나온 허브 서버(혼자 하는 허브면 빈 주소)
        MatchmakingServiceResult _lastQueueResult;
        MonotonicNanoseconds     _reconnectDeadline; ///< 허브에 다시 붙기를 그만둘 시각(엔진 시계). 다시 붙는 중이 아니면 기준점(틱 0)
        uint64                   _queueTicketID;     ///< 기다리는 줄의 티켓(0 이면 응답 전이거나 줄에 없다)
        HubMatchState            _matchState;
        uint8                    _bHubTicket    : 1; ///< 떠나온 허브에 접속 티켓으로 붙어 있었다
        uint8                    _bReconnectHub : 1; ///< 잃은 허브에 다시 붙는다(`HubLost`)
    };
} // namespace sw
