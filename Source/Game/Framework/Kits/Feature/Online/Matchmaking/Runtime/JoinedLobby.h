/**
 * @file JoinedLobby.h
 * @brief 로비 화면이 읽는 내 로비 한 벌입니다. 매칭 클라이언트로 로비 요청을 내고, 지금 든 로비와 마지막으로 받은 로비 목록을 듭니다.
 * @details 값은 모두 서버가 답하거나 알린 스냅숏입니다. 스냅숏에 내 계정이 없으면 로비에서 빠진 것입니다. 내보내진 것은 `consumeRemoval` 로 한 번 알리고, 플레이어에게 보이는 글은 게임이 정합니다.
 *          로비 경기가 배정되면 들어갈 매치형 미니게임(`getMinigame`)도 함께 듭니다. 배정은 매칭 클라이언트의 경기 알림으로 오므로 이 객체는 받지 않습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchmakingProtocol.h"
#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Service/OnlineProtocolClient.h"

namespace sw
{
    class OnlineSessionSubsystem;

    /**
     * @class JoinedLobby
     * @brief 내 로비 한 벌입니다. 게임 스레드에서 씁니다.
     */
    class SW_KIT_API JoinedLobby final
    {
    public:
        JoinedLobby();
        JoinedLobby( const JoinedLobby& )            = delete; // 응답 델리게이트가 this 를 가리킨다
        JoinedLobby& operator=( const JoinedLobby& ) = delete;

        /** @brief 내 계정을 알립니다. @p accountID 가 든 스냅숏만 내 로비로 봅니다. 앞과 다르면 앞 계정의 로비 · 목록 · 결과를 버립니다. 프레임마다 불러도 됩니다. */
        void setAccountID( AccountID accountID );
        /** @brief 로비 알림을 꺼냅니다. 처음 부를 때 알림 표를 받습니다. 프레임마다 부릅니다. */
        void update( OnlineSessionSubsystem& session );

        /** @brief 이름 @p name 의 로비를 매칭 모드 @p modeID, 정원 @p maxMemberCount 로 만듭니다(모드 정원을 넘으면 서버가 거절한다). @p minigame 은 로비 경기가 배정되면 들어갈 매치형 미니게임입니다(비면 로비만). */
        void requestCreate( OnlineSessionSubsystem& session, string_view name, string_view modeID, int32 maxMemberCount, string_view minigame );
        /** @brief 모드 @p modeID 의 로비 목록에서 첫 로비에 들어갑니다. 목록이 비었으면 거절로 셉니다(`getLastResult`). @p minigame 은 만들기와 같습니다. */
        void requestJoinFirst( OnlineSessionSubsystem& session, string_view modeID, string_view minigame );
        /** @brief 로비 @p lobbyID 에 들어갑니다. @p minigame 은 만들기와 같습니다. */
        void requestJoin( OnlineSessionSubsystem& session, uint64 lobbyID, string_view minigame );
        /** @brief 모드 @p modeID 의 로비 목록을 청합니다. 답은 `getOpenLobbies` 에 남습니다. */
        void requestOpenLobbies( OnlineSessionSubsystem& session, string_view modeID );
        /** @brief 지금 로비에서 준비를 알립니다. */
        void requestReady( OnlineSessionSubsystem& session );
        /** @brief 지금 로비를 시작합니다(방장). 배정은 멤버마다 알림으로 옵니다. */
        void requestStart( OnlineSessionSubsystem& session );
        /** @brief 지금 로비의 멤버 @p memberIndex(0 이 방장)를 내보냅니다. @p bVote 면 투표 추방의 한 표입니다. 그 번호의 멤버가 없으면 false 입니다. */
        [[nodiscard]] bool requestKickMember( OnlineSessionSubsystem& session, int32 memberIndex, KickReason reason, bool bVote );
        void               requestLeave( OnlineSessionSubsystem& session );
        /** @brief 로비를 돌려주는 요청의 답입니다. 이 객체를 거치지 않고 로비를 만든 쪽(방 설정 판)도 답을 넘겨 그 방이 내 로비가 되게 합니다. */
        void onLobbyReply( const OnlineResult<MatchmakingLobbyReply>& result );

        /** @brief 지금 든 로비입니다. 멤버가 비어 있으면 로비에 없습니다. */
        const LobbySnapshot& getLobby() const { return _lobby; }
        /** @brief 마지막으로 받은 로비 목록입니다. */
        const vector<LobbySnapshot>& getOpenLobbies() const { return _listOpenLobby; }
        /** @brief 마지막 로비 요청의 결과입니다(업무 결과 또는 공통 범주). */
        const MatchmakingServiceResult& getLastResult() const { return _lastResult; }
        /** @brief 마지막으로 로비에서 빠지며 받은 사유입니다. 내보내진 것이 아니면 None 입니다. */
        KickReason getRemovedReason() const { return _removedReason; }
        /** @brief 아직 꺼내지 않은 내보냄이 있으면 true 이고 꺼냅니다. 사유는 `getRemovedReason` 입니다. */
        [[nodiscard]] bool consumeRemoval();
        /** @brief 로비 경기가 배정되면 들어갈 매치형 미니게임입니다. 비면 로비만 씁니다. */
        const hashed_string& getMinigame() const { return _minigame; }
        void                 clearMinigame() { _minigame = hashed_string{}; }
        /** @brief 로비 · 로비 목록이 바뀔 때와 거절을 받을 때마다 커지는 수입니다. 화면이 다시 그릴지 판단합니다. */
        uint64 getRevision() const { return _revision; }

    private:
        void onLobbiesToJoin( const OnlineResult<MatchmakingLobbyListReply>& result );
        void onOpenLobbies( const OnlineResult<MatchmakingLobbyListReply>& result );
        /** @brief 서버가 보낸 로비 스냅숏(응답 · 알림)을 반영합니다. 내 계정이 빠졌으면 로비를 비우고 사유를 적습니다. */
        void applyLobby( const LobbySnapshot& lobby );

    private:
        LobbySnapshot            _lobby;         ///< 지금 든 로비(멤버가 비어 있으면 없다)
        vector<LobbySnapshot>    _listOpenLobby; ///< 마지막으로 받은 로비 목록
        vector<LobbySnapshot>    _listPolled;
        ConsumerToken            _consumerToken; ///< 매칭 클라이언트의 로비 알림 표
        hashed_string            _minigame;
        AccountID                _accountID;
        uint64                   _revision;
        MatchmakingServiceResult _lastResult;
        KickReason               _removedReason;
        uint8                    _bRemovalPending : 1; ///< 내보냄을 아직 꺼내지 않았다
    };
} // namespace sw
