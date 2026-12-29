/**
 * @file HubMatchNetSession.h
 * @brief 허브 미니게임(배틀로얄 · 메카 아레나 · 비대칭 호러 · 항해 · 레이드)의 호스트 권위 상태를 같은 세션의 클라이언트에 알리는 넷 메시지 표와 처리기입니다.
 * @details 서버(리슨 호스트)의 판이 상태를 주기로 보내고, 붙은 클라이언트는 마지막 값을 들고 있다. 클라이언트가 올리는 것은 항해 선원 · 레이드 공격대원의 조작뿐이고 요청 상한(`NetRequestLimit`)과 대기 상한을 건다.
 *          - **판을 더할 때 고치는 곳은 표(`HubMatchNetMessage::Table`)의 줄 하나다.** 판의 디렉터가 `HubMatchNetSession<상태, 조작>` 을 들고, 보내기 · 받기 · 들고 있기는 이 템플릿 하나가 한다.
 *          - 표는 게임마다 나누지 않는다. 라우터는 표의 판이 다른 상대를 바로 끊으므로, 씬마다 다른 표를 달면 다음 판으로 옮기는 동안 두 쪽이 다른 표를 든 순간에 끊긴다.
 *          - 배틀로얄 자기장은 원 상태(`BattleRoyaleZoneState`)만 싣는다(설정과 시드는 양쪽이 같다).
 *          - 메카 · 호러 스냅샷은 `makeSnapshot` 결과(`REFLECT` 레이아웃)를 그대로 싣는다. 화면용으로 양자화한 값이라 판 상태로 복원하지 않는다(`MechArenaSnapshot` 설명).
 *          - 항해 상태(`SeaVoyageSnapshot`)와 레이드 판(`BossRaidSnapshot`)은 연결마다 다른 칸(조작을 어디까지 치렀는지 · 맡은 자리)이 있어 디렉터가 연결마다 채워 보낸다(`sendTo`).
 *          - 월드 범위 표(`NetWorldMessageTable`)라 서버가 씬을 바꾸면 앞 월드의 메시지는 라우터가 버린다. 영역 자리는 `HubNetMessageRange` 가 정한다.
 *          - 판마다 한 처리기만 단다. 혼자 하는 판(넷 세션 없음)이면 아무것도 하지 않는다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Network/Session/NetMessageBodyCodec.h"

#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleZone.h"
#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidSnapshot.h"
#include "Game/Framework/Kits/Genre/Action/MechArena/MechArenaSnapshot.h"
#include "Game/Framework/Kits/Genre/Action/SeaVoyage/SeaVoyageSnapshot.h"
#include "Game/Framework/Kits/Genre/Horror/AsymmetricHorror/AsymmetricHorrorSnapshot.h"
#include "Game/Framework/Runtime/Base/Network/NetMatchLink.h"
#include "Game/Samples/Hub/Network/HubNetMessageRange.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetMessageTable.h"
#include "Foundation/Network/Message/NetMessageWriter.h"
#include "Foundation/Network/NetProtocol.h"

#include <type_traits>

namespace sw
{
    /**
     * @brief 허브 판 상태 메시지의 표입니다. 본문 형식이 곧 이름표입니다. 상태는 서버 → 클라이언트, 조작은 클라이언트 → 서버입니다. 스냅샷은 신뢰 순서 채널이라(255 개 목록이 한 패킷을 넘을 수 있다) 보내는 간격을 판 디렉터가 늦춘다.
     */
    struct HubMatchNetMessage
    {
        template <typename TState, uint8 kOffset>
        using StateRow = NetMessageBodyDesc<TState, kOffset, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered, TState>;
        template <typename TInput, uint8 kOffset>
        using InputRow = NetLimitedMessageDesc<NetMessageBodyDesc<TInput, kOffset, NetMessageDirection::ToServer, NetChannelType::ReliableOrdered, TInput>, NetRequestLimit::kCommand>;

        using Table = NetWorldMessageTable<HubNetMessageRange::kMatch,
                                           StateRow<BattleRoyaleZoneState, 0>,
                                           StateRow<MechArenaSnapshot, 1>,
                                           StateRow<AsymmetricHorrorSnapshot, 2>,
                                           StateRow<SeaVoyageSnapshot, 3>,
                                           InputRow<SeaCrewInput, 4>,
                                           StateRow<BossRaidSnapshot, 5>,
                                           InputRow<BossRaidMemberInput, 6>>;

        /** @brief 클라이언트가 판의 월드를 떠났다고 로그 하나를 남깁니다. 두 프로세스 시나리오가 호스트를 끝내는 신호다. */
        static void reportPeerLeft( int32 connectionID );
    };

    /** @brief 클라이언트가 조작을 올리지 않는 판의 자리입니다(`HubMatchNetSession` 의 둘째 인자). */
    struct HubMatchNoInput
    {
    };

    /** @brief 서버가 받은 조작 하나이거나, 그 연결이 떠났다는 알림입니다. */
    template <typename TInput>
    struct HubReceivedInput
    {
        TInput _input{};
        int32  _connection{ 0 };
        uint8  _bLeft{ SW_FALSE }; ///< 떠났다 — `_input` 은 비어 있다
    };

    /**
     * @class HubRemoteSeatTable
     * @brief 서버가 원격 연결에 맡긴 자리입니다. 0 번은 호스트이고 원격은 온 차례대로 빈 번호 가운데 가장 앞을 맡습니다.
     */
    class HubRemoteSeatTable
    {
    public:
        /** @brief @p connectionID 의 자리입니다. 없으면 @p seatCount 안의 빈 번호를 맡깁니다. 자리가 다 찼으면 `constant::invalid_index::kInt32` 입니다. */
        int32 assign( int32 connectionID, int32 seatCount );
        /** @brief @p connectionID 의 자리입니다. 맡은 적이 없으면 `constant::invalid_index::kInt32` 입니다. */
        int32 getSeat( int32 connectionID ) const;
        bool  isSeated( int32 seat ) const { return VectorUtil::containsBy<&RemoteSeat::_seat>( _listSeat, seat ); }
        void  release( int32 connectionID ) { (void)VectorUtil::removeSingleBy<&RemoteSeat::_connection>( _listSeat, connectionID ); }
        void  clear() { _listSeat.clear(); }

    private:
        struct RemoteSeat
        {
            int32 _connection{ 0 };
            int32 _seat{ 0 };
        };

    private:
        vector<RemoteSeat> _listSeat{};
    };

    /**
     * @class HubInputPacer
     * @brief 클라이언트가 호스트에 조작을 올릴 때를 정합니다(항해 선원 · 레이드 공격대원). 바뀐 조작은 `kInterval` 을 띄워 올리고, 바뀌지 않아도 `kRefresh` 마다 올립니다.
     */
    class HubInputPacer
    {
    public:
        static constexpr Duration kInterval = Duration::fromMilliseconds( 50 );
        static constexpr Duration kRefresh  = Duration::fromSeconds( 1 ); ///< 호스트가 판을 다시 열거나 조작을 버려도 이 안에 잡은 축과 맡은 자리를 다시 안다

        HubInputPacer()
            : _sinceSent{ 0.0f }
            , _bSent{ SW_FALSE }
        {
        }

        void reset() { *this = HubInputPacer{}; }
        void advance( GameSeconds frameTime ) { _sinceSent += frameTime.count(); }
        /** @brief 지금 올릴 차례이면 true 입니다. 첫 조작은 바뀌지 않아도 바로 올립니다(사람인지 자동 플레이인지 알린다). @p bChanged 는 마지막으로 올린 것과 다르거나 누름이 있다는 뜻입니다. */
        bool isDue( bool bChanged ) const
        {
            const Duration wait = bChanged ? kInterval : kRefresh;
            return _bSent == SW_FALSE || _sinceSent >= wait.toSecondsFloat32();
        }
        /** @brief 올렸습니다. 넣지 못했으면 부르지 않아 다음 걸음에 다시 올립니다. */
        void markSent()
        {
            _sinceSent = 0.0f;
            _bSent     = SW_TRUE;
        }

    private:
        float32 _sinceSent;
        uint8   _bSent;
    };

    /**
     * @class HubMatchNetSession
     * @brief 넷 세션에 처리기를 달고(`open`), 서버면 상태를 보내고 클라이언트면 받은 마지막 값을 듭니다. 게임 스레드에서 씁니다.
     * @tparam TState 서버가 보내는 판 상태(표의 `StateRow`)
     * @tparam TInput 클라이언트가 올리는 조작(표의 `InputRow`). 올리지 않는 판은 비운다
     */
    template <typename TState, typename TInput = HubMatchNoInput>
    class HubMatchNetSession
        : public NetTableHandler<HubMatchNetSession<TState, TInput>, HubMatchNetMessage::Table, NetMessageDirection::Both>
    {
    public:
        using ReceivedInput = HubReceivedInput<TInput>;

        static constexpr int32 kMaxPendingInput = 64; ///< 판이 꺼내지 않은 조작의 상한. 연결마다 센다 — 자리 없는 연결이 남의 조작을 밀어내지 않는다

        HubMatchNetSession()           = default;
        ~HubMatchNetSession() override = default;

        // 구독이 이 객체의 주소를 든다 — 옮기면 옛 주소를 가리킨다.
        HubMatchNetSession( const HubMatchNetSession& )            = delete;
        HubMatchNetSession& operator=( const HubMatchNetSession& ) = delete;

        /** @brief 앞 판의 값을 잊고, 넷 세션이 열려 있으면 처리기를 답니다. 반환값은 `NetMatchLink::attach` 와 같습니다. */
        [[nodiscard]] bool open()
        {
            close();
            return _link.attach( *this );
        }
        void close()
        {
            _link.close();
            _sinceSend = 0.0f;
            reset();
        }

        /** @brief 서버가 아닌 쪽(붙은 클라이언트)이면 true 입니다. */
        bool isClient() const { return _link.isClient(); }

        /**
         * @brief 보낼 차례이면 true 이고 간격을 다시 셉니다. 보낼 수 있고(`canSend`) 마지막으로 보낸 뒤 @p interval 이 지났거나 @p bFinal(판의 마지막 상태)일 때입니다.
         * @details 상태 간격은 판 디렉터의 칸이다. 받을 쪽이 없는 동안에도 시간은 쌓으므로, 그렇게 간격이 지난 뒤 클라이언트가 붙으면 첫 걸음에 바로 보낸다.
         */
        [[nodiscard]] bool consumeSendTurn( float32 deltaSeconds, Duration interval, bool bFinal )
        {
            _sinceSend += deltaSeconds;
            if ( canSend() == false )
                return false;
            if ( _sinceSend < interval.toSecondsFloat32() && bFinal == false )
                return false;
            _sinceSend = 0.0f;
            return true;
        }

        /** @brief 서버: 판 상태를 월드에 든 연결 모두에 보냅니다. @p bFinal 은 판의 마지막 상태입니다 — 뒤이을 상태가 없으므로 신뢰 창이 차도 조용히 버리지 않는다. */
        void send( const TState& state, bool bFinal ) { sendState( NetSendTarget::all(), state, bFinal ); }
        /** @brief 서버: 받는 연결마다 다른 칸이 있는 상태를 연결 하나에 보냅니다. 받을 연결은 `collectInWorld` 가 준다. */
        void sendTo( int32 connectionID, const TState& state, bool bFinal ) { sendState( NetSendTarget::connection( connectionID ), state, bFinal ); }
        /** @brief 서버: 월드에 든 연결을 @p outListConnection 에 모읍니다. 보낼 수 없으면 비웁니다. */
        void collectInWorld( vector<int32>& outListConnection ) const
        {
            outListConnection.clear();
            if ( canSend() )
                _link.getPeers().collectInWorld( outListConnection );
        }
        /** @brief 클라이언트: 서버가 보낸 마지막 상태입니다. 받은 적이 없으면(서버이거나 혼자 하는 판 포함) nullptr 입니다. */
        const TState* findRemote() const { return _remote.findValue(); }

        /** @brief 클라이언트: 조작을 서버에 보냅니다. 신뢰 창이 차 넣지 못했거나 서버 · 세션 없음이면 false 이고, 부른 쪽이 한 번짜리 요청을 들고 있다가 다시 보냅니다. */
        [[nodiscard]] bool sendInput( const TInput& input )
        {
            return isClient() && _writer.template writeMessage<HubMatchNetMessage::Table, TInput>( input ) &&
                   _writer.send( _link.getPeers(), NetSendTarget::connection( 0 ), NetSendMode::failOnFull() ) > 0;
        }
        /** @brief 서버: 지난 번 뒤에 받은 조작과 떠났다는 알림을 온 차례대로 @p outListInput 에 옮깁니다. */
        void takeInputs( vector<ReceivedInput>& outListInput )
        {
            outListInput.clear();
            outListInput.swap( _listInput );
        }

        /** @brief 이 판의 상태는 마지막 값으로 들고 조작은 줄에 세웁니다. 표를 함께 쓰는 다른 판의 것은 버립니다. */
        template <typename TBody>
        NetHandleResult receive( NetMessageKey<TBody>, [[maybe_unused]] const NetMessageContext& context, [[maybe_unused]] const TBody& body )
        {
            if constexpr ( std::is_same_v<TBody, TState> )
            {
                _remote = body;
            }
            else if constexpr ( std::is_same_v<TBody, TInput> )
            {
                // 판이 꺼내지 않는 동안 쌓이지 않게 상한을 넘는 것은 버린다(다음 조작이 지금 값을 다시 싣는다)
                if ( VectorUtil::countBy<&ReceivedInput::_connection>( _listInput, context._connectionID ) < kMaxPendingInput )
                    _listInput.push_back( ReceivedInput{ body, context._connectionID, SW_FALSE } );
            }
            return NetHandleResult::Handled;
        }
        /** @brief 새 월드입니다 — 앞 월드의 값을 잊습니다. */
        void onWorldOpened( uint32 /*generation*/ ) override { reset(); }
        /** @brief 서버: 클라이언트가 이 월드를 떠났습니다. 아직 꺼내지 않은 그 연결의 조작은 떠났다는 알림으로 바뀝니다. */
        void onPeerLeftWorld( int32 connectionID ) override
        {
            HubMatchNetMessage::reportPeerLeft( connectionID );
            if constexpr ( std::is_same_v<TInput, HubMatchNoInput> == false )
            {
                // 이 알림은 상한과 무관하게 싣는다 — 버리면 판이 떠난 사람의 조작으로 계속 돈다
                (void)VectorUtil::removeIf( _listInput, [connectionID]( const ReceivedInput& received )
                { return received._connection == connectionID; } );
                _listInput.push_back( ReceivedInput{ TInput{}, connectionID, SW_TRUE } );
            }
        }

    private:
        /** @brief 서버이고 월드에 들어온 클라이언트가 있으면 true 입니다(받을 쪽이 없는 메시지는 보내지 않는다). */
        bool canSend() const { return _link.isServer() && _link.getPeers().getInWorldCount() > 0; }
        /**
         * @brief 상태 하나를 @p target 에 보냅니다. 도는 판은 다음 상태가 앞 것을 대신하므로 뒤처진 클라이언트의 창이 차도 연결을 닫지 않는다.
         * @details 마지막 상태(@p bFinal)는 대신할 다음 것이 없어 신뢰 창 전체를 쓴다. 그것도 차면 연결을 닫는다 — 결과를 못 받은 채 끝나지 않는 판을 보고 있게 두지 않는다.
         */
        void sendState( NetSendTarget target, const TState& state, bool bFinal )
        {
            // 범위 밖 값이면 코덱이 오류를 남기고 false 다(보내지 않는다)
            if ( canSend() && _writer.template writeMessage<HubMatchNetMessage::Table, TState>( state ) )
                (void)_writer.send( _link.getPeers(), target, bFinal ? NetSendMode{} : NetSendMode::failOnFull() );
        }
        void reset()
        {
            _remote.reset();
            _listInput.clear();
        }

    private:
        NetMatchLink          _link{};
        NetMessageWriter      _writer{};
        optional<TState>      _remote{};
        vector<ReceivedInput> _listInput{}; ///< 서버가 아직 꺼내지 않은 조작
        float32               _sinceSend{ 0.0f };
    };
} // namespace sw
