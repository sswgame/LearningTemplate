/**
 * @file FightingRollbackSession.h
 * @brief 격투 한 판의 2 인 롤백 넷코드입니다. 게임 넷 세션(`NetSessionSubsystem`)이 열려 있으면 서버(리슨 호스트)가 0 번, 붙은 클라이언트가 1 번을 맡고,
 *        버튼 한 바이트(`FightingMatch::encodeInput`)만 프레임마다 나눠 두 프로세스가 같은 판을 돌립니다. 상대 입력은 기다리지 않고 예측하며 틀리면 되감아 다시 돌립니다.
 * @details `FightingMatch` 의 저장 · 불러오기(`saveState` · `loadState`)를 롤백 세션(`RollbackSession`, 락스텝 키트)의 게임 인터페이스(`IRollbackGame`)에 잇는 어댑터다.
 *          - 알림(소리 · 라운드 끝 · 판 끝)은 판 상태가 아니다. 예측 프레임의 알림은 되감으면 틀릴 수 있고 판 끝은 한 번만 낼 수 있어(`MatchGameModeComponent::finishMatch`),
 *            프레임 번호를 붙여 들고 있다가 모든 입력이 확인된 프레임(`RollbackSession::getConfirmedFrame` 이하)의 것만 내보낸다. 되감으면 그 프레임 이후의 알림을 버리고 다시 돌린 프레임이 다시 쌓는다.
 *          - 프레임 번호는 저장 상태 바이트 앞에 4 바이트로 함께 싣는다(되감을 때 같이 돌아온다).
 *          - 상대가 판의 월드에 들어오기 전에는 진행하지 않는다(같은 프레임 0 에서 함께 시작한다). 판 도중 상대를 잃으면 세션을 놓는다(`releaseLostSession`).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"

#include "Game/Framework/Kits/Feature/Network/NetLockstep/RollbackSession.h"
#include "Game/Framework/Kits/Genre/Action/Fighting/FightingMatch.h"

namespace sw
{
    class NetSessionSubsystem;

    /**
     * @class FightingRollbackSession
     * @brief 롤백 세션 하나와 넷 세션 연결, 판 상태 저장 · 불러오기 어댑터입니다. 게임 스레드에서 씁니다.
     */
    class FightingRollbackSession final : public IRollbackGame
    {
    public:
        static constexpr int32 kPlayerCount = FightingMatch::kPlayerCount;

        FightingRollbackSession();
        ~FightingRollbackSession();

        // 구독이 세션의 주소를 든다 — 옮기면 옛 주소를 가리킨다.
        FightingRollbackSession( const FightingRollbackSession& )            = delete;
        FightingRollbackSession& operator=( const FightingRollbackSession& ) = delete;

        /**
         * @brief 넷 세션이 열려 있으면 롤백을 엽니다(서버 0 번, 클라이언트 1 번). 넷 세션이 없으면 혼자 하는 판이라 아무것도 하지 않고 true 입니다.
         * @return 넷 세션은 열렸는데 처리기를 달지 못하거나 세션이 시작을 거절하면 오류를 남기고 false 입니다(판을 열지 않는다).
         */
        [[nodiscard]] bool open();
        void               close();

        bool isActive() const { return _handlerSubscription.isActive(); }
        /** @brief 이 화면이 맡은 플레이어입니다(혼자 하면 0). 세션이 닫힌 뒤에도 그 판이 끝날 때까지 같다. */
        int32 getLocalPlayer() const { return _localPlayer; }
        /**
         * @brief 판 도중에 상대를 잃었으면 롤백을 놓고 true 입니다(한 번). 맡은 플레이어는 그대로다.
         * @details 잃은 것은 셋이다 — 넷 세션이 닫혔다, 판의 월드에 들어왔던 상대가 나갔다, 되감을 상태 바이트를 읽지 못했다(`loadState` 실패 — 판이 갈라졌다).
         */
        [[nodiscard]] bool releaseLostSession();
        /**
         * @brief 내 입력 하나로 한 프레임을 냅니다. 필요하면 먼저 되감습니다. 상대가 아직 월드에 없거나 너무 앞서 기다리면 false 입니다(판은 그대로).
         */
        bool advance( FightingMatch& match, const InputFrame& localInput );
        /** @brief 모든 입력이 확인된 프레임의 알림을 @p outListEvent 에 더하고 들고 있던 것에서 뺍니다. 열려 있지 않으면 할 일이 없습니다. */
        void collectConfirmedEvents( vector<FightingEvent>& outListEvent );

        const RollbackSession& getSession() const { return _session; }

        // ---- IRollbackGame ----
        void saveState( vector<uint8>& outStateBuffer ) override;
        void loadState( const vector<uint8>& stateBuffer ) override;
        void advanceFrame( const vector<uint8>& listInput, bool bResimulating ) override;

    private:
        /** @brief 프레임 번호를 붙여 들고 있는 알림입니다. */
        struct HeldEvent
        {
            int32         _frame{ 0 };
            FightingEvent _event{};
        };

        /** @brief 상대가 이 판의 월드(씬)에 들어와 있으면 true 입니다. 붙기만 하고 씬을 읽는 상대에게 낸 입력은 받을 처리기가 없다. */
        [[nodiscard]] bool isPeerInWorld() const;

    private:
        RollbackSession        _session;
        Subscription           _handlerSubscription;
        vector<HeldEvent>      _listHeldEvent;
        vector<FightingEvent>  _listPolled;       ///< 한 프레임에 난 알림(버퍼 재사용)
        vector<uint8>          _listStateScratch; ///< 저장 상태에서 프레임 번호를 뺀 판 바이트(버퍼 재사용)
        NetSessionSubsystem*   _pNetSession;
        FightingMatch*         _pMatch; ///< `advance` 가 도는 동안만 판을 가리킨다(롤백이 저장 · 불러오기 · 진행을 부르는 때)
        int32                  _localPlayer;
        int32                  _nextFrame; ///< 다음에 돌릴 프레임 번호(세션의 프레임과 같다)
        uint32                 _matchID;   ///< 판 번호 = 연 때의 서버 월드 세대(클라이언트가 서버의 씬 전환을 알아보는 값)
        uint8                  _bFault      : 1;
        uint8                  _bPeerJoined : 1; ///< 상대가 판의 월드에 들어온 적이 있다 — 그 뒤 없으면 나간 것이다
        [[maybe_unused]] uint8 _reserved    : 6;
    };
} // namespace sw
