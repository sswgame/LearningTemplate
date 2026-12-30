/**
 * @file TurnRelayNetSimulationGame.cpp
 * @brief 턴 중계 키트(`Game_NetTurnRelay`)를 한 프로세스 가상 서버(`NetSimulationHarness`, 에디터 Multiplayer 창의 In process 탭)에서 돌리는 `INetSimulationGame` 입니다.
 * @details 카드 탁자(`HubCardTableComponent`)는 활성 씬 하나의 전역 세션에 붙어 하니스 월드에서 돌지 않는다 — 부하 시나리오(`editor.load.net_kits`)가 중계기를 밟게 월드마다 중계기만 세운다.
 *          - 서버 월드: 중계 서버 하나. 방은 `kRoomID` 하나만 받는다(하니스의 연결은 계정이 없어 기본 정책이면 방을 열지 못한다 — 서버가 방을 정해 둔 게임의 정책이다).
 *          - 클라이언트 월드: 그 방에 들어가고, 제 차례에 `kTurnInterval` 틱마다 한 바이트 행동을 낸다. 차례는 기본 정책(자리 순서)이다. 자리 수(`kSeatCount`)를 넘는 클라이언트는 거부당해 구경도 하지 않는다.
 *          - 읽을 값(`Editor.NetSimulationValue`): 서버 `Actions`(방의 행동 수) · `Started`, 클라이언트 `Actions`(받은 행동 수) · `Started` · `Seat`.
 *          행동 기록이 방 상한(`TurnRelayDesc::_maxActionsPerRoom`)에 닿으면 서버가 거절하고 클라이언트는 내기를 멈춘다(초당 4 개로 4 시간 반 뒤).
 */
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/Duration.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchValue.h"
#include "Dev/Tools/Network/Session/Interface/NetSimulationGameRegistry.h"
#include "Dev/Tools/Network/Session/Interface/NetSimulationHarness.h"

#include "Game/Framework/Kits/Feature/Network/NetTurnRelay/NetTurnRelayMessage.h"

namespace sw
{
    /** @brief 턴 중계 키트의 한 프로세스 재생 게임입니다. 파일 머리말 참고. */
    class TurnRelayNetSimulationGame final : public INetSimulationGame
    {
    public:
        static constexpr const utf8* kName         = "Kit: turn relay"; ///< `NetSimulationGameRegistry` 에 등록하는 이름
        static constexpr uint32      kRoomID       = 1;                 ///< 모든 클라이언트가 들어가는 방
        static constexpr int32       kSeatCount    = 2;
        static constexpr uint32      kTurnInterval = 15; ///< 제 차례인 클라이언트가 행동을 내는 틱 간격

        unique_ptr<INetSimulationSession> createSession( NetSimulationWorld& world ) override;

        /** @brief `NetSimulationGameRegistry` 에 등록할 생성 함수입니다. */
        static unique_ptr<INetSimulationGame> create();
    };

    namespace
    {
        /** @brief 서버가 정해 둔 방 하나만 열리는 정책입니다 — 계정을 묻지 않는다(하니스의 연결은 주체가 0 이다). 차례는 기본 규칙 그대로다. */
        class TurnRelaySampleGame final : public ITurnGame
        {
        public:
            [[nodiscard]] bool canCreateRoom( uint32 roomID, uint64 /*principalID*/ ) const override { return roomID == TurnRelayNetSimulationGame::kRoomID; }
        };

        /** @brief 서버 월드의 세션입니다 — 중계 서버를 세우고 틱마다 돌린다. */
        class TurnRelayServerSession final : public INetSimulationSession
        {
        public:
            explicit TurnRelayServerSession( NetSimulationWorld& world )
                : _turnGame{}
                , _relay{}
                , _listEvent{}
                , _now{}
                , _routerSubscription{}
            {
                TurnRelayDesc settings;
                settings._seatCount = TurnRelayNetSimulationGame::kSeatCount;
                if ( _relay.initialize( &world.getPeers(), settings, &_turnGame ) )
                    _routerSubscription = world.getRouter().registerHandler( &_relay );
                if ( _routerSubscription.isActive() == false )
                    SW_LOG_ERROR_ID( "TurnRelayNetSimulation.ServerNotStarted", "턴 중계 본보기: 서버 중계기를 세우지 못했다 - 방이 열리지 않는다" );
            }

            void onTickEnd( NetSimulationWorld& /*world*/, float32 deltaTime ) override
            {
                // 하니스의 시각은 틱 수에서 나온다 — 벽시계를 읽지 않는다(방 되돌림 시한이 실행마다 같다).
                _now = _now + Duration::fromSeconds( deltaTime );
                _relay.update( _now );
                _relay.pollEvents( _listEvent ); // 이 게임은 서버 사건을 쓰지 않는다 — 꺼내 버린다
                _listEvent.clear();
            }

            bool readValue( string_view key, AutomationWatchValue& outValue ) const override
            {
                const TurnRoom* const pRoom = _relay.findRoom( TurnRelayNetSimulationGame::kRoomID );
                if ( key == "Actions" )
                    outValue.setNumber( pRoom != nullptr ? pRoom->_listAction.size() : size_t{ 0 } );
                else if ( key == "Started" )
                    outValue.setNumber( pRoom != nullptr && pRoom->_bStarted != SW_FALSE );
                else
                    return false;
                return true;
            }

        private:
            TurnRelaySampleGame    _turnGame;
            TurnRelayServer        _relay;
            vector<TurnRelayEvent> _listEvent;
            MonotonicNanoseconds   _now;                ///< 틱 간격을 더해 온 시각
            Subscription           _routerSubscription; ///< 월드 라우터에 단 중계기의 등록. 중계기보다 뒤에 두어 먼저 떨어진다
        };

        /** @brief 클라이언트 월드의 세션입니다 — 방에 들어가 제 차례마다 행동을 낸다. */
        class TurnRelayClientSession final : public INetSimulationSession
        {
        public:
            explicit TurnRelayClientSession( NetSimulationWorld& world )
                : _relay{}
                , _listEvent{}
                , _action{}
                , _currentSeat{ TurnRelayEvent::kNoSeat }
                , _bReplyPending{ SW_FALSE }
                , _bStopped{ SW_FALSE }
                , _routerSubscription{}
            {
                _relay.initialize( &world.getPeers() );
                _routerSubscription = world.getRouter().registerHandler( &_relay );
                if ( _routerSubscription.isActive() == false )
                    SW_LOG_ERROR_ID( "TurnRelayNetSimulation.ClientNotStarted", "턴 중계 본보기: 클라이언트 중계기를 라우터에 달지 못했다 - 방에 들어가지 못한다" );
                _relay.join( TurnRelayNetSimulationGame::kRoomID ); // 아직 접속 중이면 `update` 가 보낸다
            }

            void onTickBegin( NetSimulationWorld& world, float32 /*deltaTime*/ ) override
            {
                _relay.update();
                _relay.pollEvents( _listEvent );
                for ( const TurnRelayEvent& event : _listEvent )
                {
                    applyEvent( event );
                }
                _listEvent.clear();

                const bool bMyTurn  = _relay.isStarted() && _relay.getSeat() == _currentSeat;
                const bool bMaySend = _bReplyPending == SW_FALSE && _bStopped == SW_FALSE && world.getLocalTick() % TurnRelayNetSimulationGame::kTurnInterval == 0;
                if ( bMyTurn == false || bMaySend == false )
                    return;
                _action.assign( 1, static_cast<uint8>( _relay.getActions().size() ) ); // 몇 번째 행동인지 — 내용은 규칙이 보지 않는다
                _bReplyPending = _relay.submitAction( _action ) != 0 ? SW_TRUE : SW_FALSE;
            }

            bool readValue( string_view key, AutomationWatchValue& outValue ) const override
            {
                if ( key == "Actions" )
                    outValue.setNumber( _relay.getActions().size() );
                else if ( key == "Started" )
                    outValue.setNumber( _relay.isStarted() );
                else if ( key == "Seat" )
                    outValue.setNumber( _relay.getSeat() );
                else
                    return false;
                return true;
            }

        private:
            void applyEvent( const TurnRelayEvent& event )
            {
                if ( event._type == TurnRelayEvent::Type::Started )
                {
                    _currentSeat = event._seat;
                }
                else if ( event._type == TurnRelayEvent::Type::ActionApplied )
                {
                    // 기본 규칙: 행동한 자리의 다음 자리가 차례다(`ITurnGame::applyAction`).
                    _currentSeat   = MathUtil::wrapIndex( event._seat + 1, TurnRelayNetSimulationGame::kSeatCount );
                    _bReplyPending = event._seat == _relay.getSeat() ? SW_FALSE : _bReplyPending;
                }
                else if ( event._type == TurnRelayEvent::Type::ActionRejected )
                {
                    _bReplyPending = SW_FALSE;
                    _bStopped      = event._reason == TurnRejectReason::HistoryFull ? SW_TRUE : _bStopped; // 방의 기록이 찼다 — 더 내지 않는다
                }
                else if ( event._type == TurnRelayEvent::Type::RoomClosed )
                {
                    _currentSeat   = TurnRelayEvent::kNoSeat;
                    _bReplyPending = SW_FALSE;
                    _relay.join( TurnRelayNetSimulationGame::kRoomID ); // 되돌려진 방에 다시 들어가 새 판을 연다
                }
            }

        private:
            TurnRelayClient        _relay;
            vector<TurnRelayEvent> _listEvent;
            vector<uint8>          _action;             ///< 보낼 행동. 틱마다 새로 잡지 않는다
            int32                  _currentSeat;        ///< 지금 차례인 자리. 시작 전이면 `TurnRelayEvent::kNoSeat`
            uint8                  _bReplyPending;      ///< 낸 행동의 적용 · 거절을 기다린다(늦은 회선에서 같은 차례에 두 번 내지 않게)
            uint8                  _bStopped;           ///< 방의 기록이 차 더 내지 않는다
            Subscription           _routerSubscription; ///< 월드 라우터에 단 중계기의 등록. 중계기보다 뒤에 두어 먼저 떨어진다
        };

        /** @brief 게임 모듈이 로드된 동안 이 게임을 한 프로세스 재생의 게임 목록에 올립니다(만드는 함수가 이 모듈의 코드라 모듈이 내려가기 전에 빠진다). */
        const NetSimulationGameAutoRegister s_turnRelayNetSimulationAutoRegister{ TurnRelayNetSimulationGame::kName, &TurnRelayNetSimulationGame::create };
    } // namespace

    unique_ptr<INetSimulationSession> TurnRelayNetSimulationGame::createSession( NetSimulationWorld& world )
    {
        if ( world.isServer() )
            return make_unique<TurnRelayServerSession>( world );
        return make_unique<TurnRelayClientSession>( world );
    }

    unique_ptr<INetSimulationGame> TurnRelayNetSimulationGame::create()
    {
        return make_unique<TurnRelayNetSimulationGame>();
    }
} // namespace sw
