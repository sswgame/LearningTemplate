/**
 * @file HubCardTableComponent.h
 * @brief 접속한 허브의 카드 탁자입니다 — 두 사람이 셰딩 카드 게임 · 맞고 · 포커 한 판을 턴 중계(`Game_NetTurnRelay`)로 둡니다.
 * @details 서버는 행동의 순서와 규칙만 본다: 방마다 받은 행동을 처음부터 다시 돌려(`HubCardTurnPolicy::replay` — 판은 비밀 키와 방의 세대가 정해 결정적이다) 다음 행동이 규칙에 맞는지 정하고, 맞는 것에만
 *          번호를 붙여 두 자리에 보낸다. 방이 찼으면 다음 방으로 간다. 판이 끝나고 두 자리가 떠나면 중계가 방을 되돌려 다음 판이 쓴다 — 섞기는 방의 세대로 갈라 같은 방의 다음 판도 다른 판이다.
 *          게임 종류는 방 번호 구간이 정한다(`HubCardTurnPolicy::getKindOfRoom` — 종류마다 `kRoomsPerKind` 개). 중계 서버는 세션에 하나뿐이라(라우터가 같은 메시지 구간의 두 번째 등록을 거절한다) 종류마다 중계를 세우지 않고 정책이 방으로 갈라 받는다.
 *          서버는 접속 티켓(계정)을 요구하는 세션에서만 선다(`SceneNetContext::_bTicketRequired`) — 허브 서버와 같은 문턱이다.
 *          패는 서버만 안다. 서버가 운영체제 난수에서 만든 비밀 키로 섞고, 자리마다 자기 손패(포커는 홀 카드) · 낼 수 있는 행동 · 상대 장수만 담은 모습(`HubCardSeatView`)을 보낸다. 클라이언트에는 키도
 *          씨앗도 남의 패도 없어 판을 다시 돌릴 수 없다. 낼 수 있는 행동도 서버가 골라 보낸다(하스스톤의 선택지 — 규칙을 클라이언트에 두 벌 두지 않는다).
 *          개발 명령 `hub.cards` 와 감시 값 `Hub.Cards*`, HUD(`hub_cards.ui.xml` — 같은 오브젝트의 HUD 컨트롤러)가 시나리오의 손과 눈이다(`automation/net_pair/hub_walk_*`).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Hash/SecureUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Network/Session/NetSessionSubsystem.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Kits/Feature/Network/NetTurnRelay/NetTurnRelayMessage.h"
#include "Game/Framework/Kits/Genre/Casual/CardGame/Matgo/MatgoGame.h"
#include "Game/Framework/Kits/Genre/Casual/CardGame/Poker/PokerTable.h"
#include "Game/Framework/Kits/Genre/Casual/CardGame/SheddingCardGame.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct SceneNetContext;

    class GameObjectManager;
    class HubCardHUDViewModel;

    /** @brief 카드 탁자의 게임 종류입니다. 방 번호 구간이 정한다(`HubCardTurnPolicy::getKindOfRoom`). */
    ENUM()
    enum class HubCardGameKind : uint8
    {
        Shedding = 0,
        Matgo,
        Poker
    };

    /**
     * @brief 자리 하나가 보는 판입니다(서버 → 그 자리, 스키마 결합형). 자기 손패(포커는 홀 카드)만 있고 상대는 장수뿐이다.
     * @details 게임마다 쓰는 칸이 다르다: 셰딩 카드 게임은 `_topCardID` · `_color`, 맞고는 바닥(`_listTableCardID`) · 점수(`_myValue`), 포커는 보드(`_listTableCardID`) · 칩(`_myValue`) · 팟(`_pot`).
     */
    REFLECT()
    struct HubCardSeatView
    {
        REFLECT_BODY();

        // 칸 수의 상한은 세 덱(셰딩 108 · 맞고 48 · 포커 52) 가운데 가장 큰 셰딩 카드 게임 덱이다.
        PROPERTY()
        HubCardGameKind _gameKind{ HubCardGameKind::Shedding };
        PROPERTY( MaxCount = SheddingCardGame::kDeckCardCount )
        vector<uint16> _listHandCardID{};
        PROPERTY( MaxCount = SheddingCardGame::kDeckCardCount )
        vector<uint16> _listPlayableCardID{}; ///< 지금 낼 수 있는 패(내 차례가 아니면 비었다)
        PROPERTY( MaxCount = SheddingCardGame::kDeckCardCount )
        vector<uint16> _listTableCardID{}; ///< 맞고의 바닥 · 포커의 보드
        PROPERTY()
        uint16 _topCardID{ 0 }; ///< 셰딩 카드 게임 버린 더미의 맨 위
        PROPERTY( Min = 0, Max = SheddingCardGame::kDeckCardCount )
        int32 _opponentCardCount{ 0 };
        PROPERTY( Min = 0, Max = 1 )
        int32 _currentSeat{ 0 };
        PROPERTY( Min = -1, Max = 2 )
        int32 _winner{ constant::invalid_index::kInt32 }; ///< 이긴 자리, 승자가 없는 판(나가리 · 비김)은 `HubCardTurnPolicy::kDrawSeat`, 두는 중이면 -1
        PROPERTY()
        SheddingCardColor _color{ SheddingCardColor::Red }; ///< 지금 색(와일드가 정한 색 포함)
        PROPERTY( Min = 0 )
        int32 _myValue{ 0 }; ///< 맞고의 내 점수 · 포커의 내 칩
        PROPERTY( Min = 0 )
        int32 _opponentValue{ 0 };
        PROPERTY( Min = 0 )
        int32 _pot{ 0 }; ///< 포커의 팟
        PROPERTY( Min = 0 )
        int32 _raiseAmount{ 0 }; ///< 포커에서 레이즈를 고를 때 보내는 최소 금액(레이즈 투)
        PROPERTY()
        uint8 _choiceMask{ 0 }; ///< 카드를 내지 않는 행동 가운데 지금 할 수 있는 것(`1 << 행동 종류` — 맞고의 고 · 스톱, 포커의 폴드 · 체크 · 콜 · 레이즈 · 올인)

        bool hasChoice( uint8 actionKind ) const { return ( ( _choiceMask >> actionKind ) & 1u ) != 0; }
    };

    /** @class HubCardTurnPolicy @brief 카드 탁자의 차례 규칙입니다(서버) — 방의 행동을 다시 돌려 판정하므로 비밀 키 말고는 상태가 없습니다. */
    class HubCardTurnPolicy final : public ITurnGame
    {
    public:
        static constexpr int32  kSeatCount    = 2;
        static constexpr int32  kDrawSeat     = kSeatCount; ///< `HubCardSeatView::_winner` 가 승자 없이 끝난 판을 가리키는 값
        static constexpr uint32 kRoomsPerKind = 16;
        static constexpr uint32 kFirstRoomID  = 1;
        static constexpr uint32 kMaxRoomID    = kFirstRoomID + kRoomsPerKind * 3 - 1; ///< 세 종류의 방이 모두 들어가는 끝 번호

        static constexpr uint32 getFirstRoomID( HubCardGameKind kind ) { return kFirstRoomID + static_cast<uint32>( kind ) * kRoomsPerKind; }
        static constexpr uint32 getLastRoomID( HubCardGameKind kind ) { return getFirstRoomID( kind ) + kRoomsPerKind - 1; }
        /** @brief 방 번호가 속한 종류입니다. 번호는 `kFirstRoomID` ~ `kMaxRoomID` 안이어야 한다(`canCreateRoom` 이 그 밖의 방을 만들지 못하게 한다). */
        static constexpr HubCardGameKind getKindOfRoom( uint32 roomID ) { return static_cast<HubCardGameKind>( ( roomID - kFirstRoomID ) / kRoomsPerKind ); }

        HubCardTurnPolicy();

        /** @brief 섞기의 비밀 키를 정합니다(서버가 세션을 세울 때마다 새 키). */
        void setShuffleKey( const SipHashKey& key ) { _shuffleKey = key; }

        /** @brief 방 @p room 의 행동을 처음부터 돌려 @p outGame 에 판을 만듭니다(섞기는 방의 세대로). 규칙 밖 행동이 있으면 false 입니다. */
        [[nodiscard]] bool replay( const TurnRoom& room, SheddingCardGame& outGame ) const;
        [[nodiscard]] bool replay( const TurnRoom& room, MatgoGame& outGame ) const;
        /** @brief 포커는 한 방이 한 판이다 — 칩은 방마다 같은 값으로 시작한다. */
        [[nodiscard]] bool replay( const TurnRoom& room, PokerTable& outGame ) const;

        [[nodiscard]] bool canCreateRoom( uint32 roomID, uint64 principalID ) const override;
        bool               isActionAllowed( const TurnRoom& room, int32 seat, const vector<uint8>& actionBuffer ) const override;
        void               applyAction( TurnRoom& room, int32 seat, const vector<uint8>& actionBuffer ) const override;
        bool               isRoomFinished( const TurnRoom& room ) const override;
        bool               writeSeatView( const TurnRoom& room, int32 seat, vector<uint8>& outView ) const override;
        /** @brief 서버가 보낸 모습을 읽습니다. 깨졌거나 덱에 없는 카드가 있으면 false 이고 @p outView 는 그대로입니다. */
        [[nodiscard]] static bool readSeatView( const vector<uint8>& bytes, HubCardSeatView& outView );
        /**
         * @brief 받은 모습에서 고를 행동입니다 — 규칙은 서버가 모습에 실어 보냈으므로 여기서 다시 판정하지 않는다.
         * @details 기본(@p bAlternate 가 false): 셰딩 카드 게임은 낼 수 있는 첫 패(없으면 뽑기), 맞고는 낼 수 있는 첫 패(고 · 스톱 차례면 고), 포커는 체크(못 하면 콜).
         *          다른 길(@p bAlternate): 셰딩 카드 게임은 뽑기, 맞고는 스톱, 포커는 폴드. 내 차례가 아니어도 행동을 만든다 — 거절은 서버가 한다.
         */
        [[nodiscard]] static CardAction chooseAction( const HubCardSeatView& view, bool bAlternate );

    private:
        template <typename TFunction>
        [[nodiscard]] bool visitReplay( const TurnRoom& room, TFunction&& visit ) const;

    private:
        SipHashKey _shuffleKey;
    };

    /**
     * @class HubCardTableComponent
     * @brief 카드 탁자 하나의 중계(서버)와 자리(클라이언트)입니다.
     */
    REFLECT( Category = "Hub", DisplayName = "Hub Card Table", Tooltip = "Two connected players play a shedding card game, Matgo or poker; the server relays and checks their turns" )
    class HubCardTableComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( HubCardTableComponent );

        static constexpr int32 kMaxActionsPerRoom = 512; ///< 한 판의 행동 상한(판정이 행동을 다시 돌리는 비용의 상한이기도 하다)

        explicit HubCardTableComponent( GameObject& owner );
        ~HubCardTableComponent() override;

        /** @brief @p manager 의 월드에서 접속한(클라이언트) 카드 탁자를 찾습니다. 없거나 여럿이면 nullptr 입니다. */
        [[nodiscard]] static HubCardTableComponent* findClientTable( GameObjectManager& manager );

        void onBeginPlay() override;
        void onEndPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief @p kind 의 빈 방에 앉습니다(클라이언트). 끝난 판에 앉아 있으면 떠나고 새 판에 앉습니다. 접속하지 않았거나 두는 판에 앉아 있으면 false 입니다. */
        [[nodiscard]] bool requestSeat( HubCardGameKind kind );
        /** @brief 앉은 탁자를 떠납니다. 앉지 않았으면 false 입니다. */
        [[nodiscard]] bool requestLeave();
        /** @brief 서버가 보낸 모습에서 행동을 골라 보냅니다(`HubCardTurnPolicy::chooseAction`). 내 차례가 아니어도 보낸다 — 거절은 서버가 한다. 판이 없으면 false 입니다. */
        [[nodiscard]] bool requestPlay( bool bAlternate );
        /**
         * @brief 카드를 내지 않는 행동 하나를 이름으로 골라 보냅니다(맞고 `Go` · `Stop`, 포커 `Fold` · `Check` · `Call` · `Raise` · `AllIn`). 레이즈는 최소 금액이다.
         * @return 지금 판의 게임에 없는 이름이거나 서버가 보낸 모습(`HubCardSeatView::_choiceMask`)이 허락하지 않은 행동이면 보내지 않고 false 입니다.
         */
        [[nodiscard]] bool requestChoice( const hashed_string& choice );
        /** @brief 이 판이 끝날 때까지 내 차례마다 기본 행동(`requestPlay( false )`)을 보냅니다(시나리오). 탁자를 떠나면 풀린다. 앉지 않았으면 false 입니다. */
        [[nodiscard]] bool requestAutoPlay();

        bool isClient() const { return _role == NetSessionRole::Client; }
        /** @brief 앉은 자리입니다(0 · 1). 앉지 않았으면 -1 입니다. */
        FUNCTION( Watch = "Hub.CardsSeat", Tooltip = "Seat at the card table (-1 without one)" )
        int32 getSeat() const { return _role == NetSessionRole::Client ? _client.getSeat() : constant::invalid_index::kInt32; }
        FUNCTION( Watch = "Hub.CardsStarted", Tooltip = "1 once both seats of the card table are taken" )
        int32 getStartedValue() const { return _role == NetSessionRole::Client && _client.isStarted() ? 1 : 0; }
        FUNCTION( Watch = "Hub.CardsMyTurn", Tooltip = "1 while it is this client's turn at the card table" )
        int32 getMyTurnValue() const;
        FUNCTION( Watch = "Hub.CardsHand", Tooltip = "Cards in this client's hand as dealt by the server" )
        int32 getHandCount() const { return static_cast<int32>( _view._listHandCardID.size() ); }
        FUNCTION( Watch = "Hub.CardsOpponentHand", Tooltip = "Number of cards the other seat holds (the cards themselves never reach this client)" )
        int32 getOpponentCardCount() const { return _view._opponentCardCount; }
        FUNCTION( Watch = "Hub.CardsActions", Tooltip = "Actions the server applied at this client's card table" )
        int32 getActionCount() const { return static_cast<int32>( _client.getActions().size() ); }
        FUNCTION( Watch = "Hub.CardsFinished", Tooltip = "1 once the game at this client's card table is over" )
        int32 getFinishedValue() const { return _view._winner >= 0 ? 1 : 0; }
        FUNCTION( Watch = "Hub.CardsWinnerSeat", Tooltip = "Seat that won the card game (2 without a winner, -1 while it is played)" )
        int32 getWinnerSeat() const { return _view._winner; }
        FUNCTION( Watch = "Hub.CardsChips", Tooltip = "Poker chips (Matgo score) of this client's seat" )
        int32 getChipCount() const { return _view._myValue; }
        /** @brief HUD 화면에 걸려 탁자 값이 보이면 1 입니다. */
        FUNCTION( Watch = "Hub.CardsHUDShown", Tooltip = "1 while the HUD shows the hand dealt by the server" )
        int32                  getHUDShownValue() const { return _bHUDShown != SW_FALSE ? 1 : 0; }
        const HubCardSeatView& getView() const { return _view; }

    private:
        void startRole( const SceneNetContext& link );
        void stopRole();
        /** @brief 앉은 자리 · 끊겼다 돌아온 자리 · 닫힌 탁자를 로그에 남깁니다(서버). */
        void pollServerEvents();
        void pollClientEvents();
        /** @brief 고른 행동을 서버에 보냅니다. 앉은 판이 없으면 false 입니다. */
        [[nodiscard]] bool submitAction( const CardAction& action );
        /** @brief 탁자에서 일어났습니다 — 마지막 모습을 버리고 다음에는 첫 방부터 빈 자리를 찾습니다. */
        void clearTable();
        /** @brief 받은 모습을 HUD 뷰모델에 넣습니다. 전용 서버 · 헤드리스에는 HUD 창구가 없어 보일 곳이 없다. */
        void updateHUD();

    private:
        PROPERTY( Transient )
        TurnRelayServer _server;
        PROPERTY( Transient )
        TurnRelayClient _client;
        PROPERTY( Transient )
        HubCardTurnPolicy _policy;
        Subscription      _routerSubscription; ///< 라우터에 단 `_server` 또는 `_client` 의 등록(처리기보다 뒤에 선언 — 먼저 풀린다)
        PROPERTY( Transient )
        vector<TurnRelayEvent> _listEventScratch;
        PROPERTY( Transient )
        HubCardSeatView _view; ///< 클라이언트 — 서버가 마지막으로 보낸 내 자리의 모습
        PROPERTY( Transient )
        unique_ptr<HubCardHUDViewModel> _hudViewModel;
        PROPERTY( Transient )
        uint32 _roomID;
        PROPERTY( Transient )
        HubCardGameKind _gameKind; ///< 앉으려는 종류 — 방이 찼을 때 다음 방을 이 종류의 구간에서 찾는다
        PROPERTY( Transient, ReadOnly, Watch = "Hub.CardsRejected", Tooltip = "Actions of this client the card table refused" )
        int32 _rejectedCount{ 0 };
        PROPERTY( Transient )
        NetSessionRole _role;
        PROPERTY( Transient )
        uint8 _bStartTried; ///< 걸린 링크로 세워 봤다(실패해도 다시 하지 않는다)
        PROPERTY( Transient )
        uint8 _bHUDShown; ///< HUD 에 뷰모델이 걸렸고 탁자가 보인다
        PROPERTY( Transient )
        uint8 _bActionPending; ///< 보낸 행동의 답(새 모습 · 거절)이 아직 오지 않았다
        PROPERTY( Transient )
        uint8 _bAutoPlay; ///< 이 판을 끝까지 스스로 둔다(`requestAutoPlay`)
    };
} // namespace sw
