/**
 * @file MatchNetSession.h
 * @brief 호스트 권위 판의 상태를 같은 세션의 클라이언트에 알리고 참가자의 조작을 받는 처리기입니다(배틀로얄 · 메카 아레나 · 비대칭 호러 · 항해 · 레이드).
 * @details 서버(리슨 호스트)의 판이 상태를 주기로 보내고, 붙은 클라이언트는 마지막 값을 들고 있다. 클라이언트가 올리는 것은 조작뿐이고 요청 상한(`NetRequestLimit`)과 대기 상한을 건다.
 *          - 판의 디렉터가 `MatchNetSession<상태, 조작>` 을 들고, 보내기 · 받기 · 들고 있기는 이 템플릿 하나가 한다. 두 형식은 `REFLECT` 구조체이고 표(`MatchNetMessage`)에 적지 않는다.
 *          - 상태에 연결마다 다른 칸(조작을 어디까지 치렀는지 · 맡은 자리)이 있으면 디렉터가 연결마다 채워 보낸다(`sendTo`). 맡은 자리는 `RemoteSeatTable` 이 센다.
 *          - 판마다 한 처리기만 단다. 혼자 하는 판(넷 세션 없음)이면 아무것도 하지 않는다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Network/Session/NetStatePiece.h"

#include "Game/Framework/Runtime/Base/Network/MatchNetMessage.h"
#include "Game/Framework/Runtime/Base/Network/NetMatchLink.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetMessageTable.h"
#include "Foundation/Network/Message/NetMessageWriter.h"

#include <type_traits>
#include <utility>

namespace sw
{
    /** @brief 클라이언트가 조작을 올리지 않는 판의 자리입니다(`MatchNetSession` 의 둘째 인자). */
    struct MatchNoInput
    {
    };

    /** @brief 서버가 받은 조작 하나이거나, 그 연결이 떠났다는 알림입니다. */
    template <typename TInput>
    struct MatchReceivedInput
    {
        SW_NO_UNIQUE_ADDRESS TInput _input{};
        int32                       _connection{ 0 };
        uint8                       _bLeft{ SW_FALSE }; ///< 떠났다 — `_input` 은 비어 있다
    };

    /**
     * @class MatchInputPacer
     * @brief 클라이언트가 호스트에 조작을 올릴 때를 정합니다. 바뀐 조작은 `kInterval` 을 띄워 올리고, 바뀌지 않아도 `kRefresh` 마다 올립니다.
     */
    class MatchInputPacer
    {
    public:
        static constexpr Duration kInterval = Duration::fromMilliseconds( 50 );
        static constexpr Duration kRefresh  = Duration::fromSeconds( 1 ); ///< 호스트가 판을 다시 열거나 조작을 버려도 이 안에 잡은 축과 맡은 자리를 다시 안다

        MatchInputPacer()
            : _sinceSent{ 0.0f }
            , _bSent{ SW_FALSE }
        {
        }

        void reset() { *this = MatchInputPacer{}; }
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
     * @class MatchNetSession
     * @brief 넷 세션에 처리기를 달고(`open`), 서버면 상태를 보내고 클라이언트면 받은 마지막 값을 듭니다. 게임 스레드에서 씁니다.
     * @tparam TState 서버가 보내는 판 상태
     * @tparam TInput 클라이언트가 올리는 조작. 올리지 않는 판은 비운다
     */
    template <typename TState, typename TInput = MatchNoInput>
    class MatchNetSession
        : public NetTableHandler<MatchNetSession<TState, TInput>, MatchNetMessage::Table, NetMessageDirection::Both>
    {
    public:
        using ReceivedInput = MatchReceivedInput<TInput>;

        static constexpr int32 kMaxPendingInput = 64; ///< 판이 꺼내지 않은 조작의 상한. 연결마다 센다 — 자리 없는 연결이 남의 조작을 밀어내지 않는다

        MatchNetSession()           = default;
        ~MatchNetSession() override = default;

        // 구독이 이 객체의 주소를 든다 — 옮기면 옛 주소를 가리킨다.
        MatchNetSession( const MatchNetSession& )            = delete;
        MatchNetSession& operator=( const MatchNetSession& ) = delete;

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

        /** @brief 서버: 판 상태를 월드에 든 연결 모두에 보냅니다. 크기 상한은 없다 — 신뢰 창에 들지 않는 몫은 다음 프레임이 잇는다. */
        void send( const TState& state )
        {
            vector<int32> listConnection;
            collectInWorld( listConnection );
            queueState( listConnection, state );
        }
        /** @brief 서버: 받는 연결마다 다른 칸이 있는 상태를 연결 하나에 보냅니다. 받을 연결은 `collectInWorld` 가 준다. */
        void sendTo( int32 connectionID, const TState& state ) { queueState( vector<int32>{ connectionID }, state ); }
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
            return isClient() && MatchNetMessage::write<MatchInputMessage>( _writer, input ) &&
                   _writer.send( _link.getPeers(), NetSendTarget::connection( 0 ), NetSendMode::failOnFull() ) > 0;
        }
        /** @brief 서버: 지난 번 뒤에 받은 조작과 떠났다는 알림을 온 차례대로 @p outListInput 에 옮깁니다. */
        void takeInputs( vector<ReceivedInput>& outListInput )
        {
            outListInput.clear();
            outListInput.swap( _listInput );
        }

        /** @brief 클라이언트: 상태의 조각을 모으고, 다 모이면 마지막 값으로 듭니다. 형식이 다르거나 깨졌으면 앞 값이 그대로입니다. */
        NetHandleResult receive( NetMessageKey<MatchStateMessage>, const NetMessageContext& /*context*/, const NetStatePiece& body )
        {
            if ( _assembly.tryAppend( body ) == false )
                return NetHandleResult::Malformed;
            vector<uint8> bytes;
            if ( _assembly.tryTake( bytes ) == false )
                return NetHandleResult::Handled; // 나머지 조각이 온다
            TState state;
            if ( MatchNetMessage::read( bytes, state ) == false )
                return NetHandleResult::Malformed;
            _remote = std::move( state );
            return NetHandleResult::Handled;
        }
        /** @brief 서버: 받은 조작을 줄에 세웁니다. */
        NetHandleResult receive( NetMessageKey<MatchInputMessage>, [[maybe_unused]] const NetMessageContext& context, [[maybe_unused]] const MatchInputBody& body )
        {
            if constexpr ( std::is_same_v<TInput, MatchNoInput> )
            {
                return NetHandleResult::Malformed;
            }
            else
            {
                ReceivedInput received;
                received._connection = context._connectionID;
                if ( MatchNetMessage::read( body._bytes, received._input ) == false )
                    return NetHandleResult::Malformed;
                // 판이 꺼내지 않는 동안 쌓이지 않게 상한을 넘는 것은 버린다(다음 조작이 지금 값을 다시 싣는다)
                if ( VectorUtil::countBy<&ReceivedInput::_connection>( _listInput, context._connectionID ) < kMaxPendingInput )
                    _listInput.push_back( std::move( received ) );
                return NetHandleResult::Handled;
            }
        }
        /** @brief 명령 기록을 보내는 판의 줄입니다. 같은 월드의 상대는 같은 판을 돌리므로 올 일이 없다. */
        template <typename TKey, typename TBody>
        NetHandleResult receive( NetMessageKey<TKey>, const NetMessageContext& /*context*/, const TBody& /*body*/ )
        {
            return NetHandleResult::Malformed;
        }
        /** @brief 새 월드입니다 — 앞 월드의 값을 잊습니다. */
        void onWorldOpened( uint32 /*generation*/ ) override { reset(); }
        /** @brief 서버: 클라이언트가 이 월드를 떠났습니다. 아직 꺼내지 않은 그 연결의 조작은 떠났다는 알림으로 바뀝니다. */
        void onPeerLeftWorld( int32 connectionID ) override
        {
            SW_LOG_INFO_ID( "MatchNet.PeerLeft", "[MatchNet] 연결 %# 가 판의 월드를 떠났습니다", connectionID ); // 두 프로세스 시나리오가 호스트를 끝내는 신호다
            _sendQueue.remove( connectionID );
            if constexpr ( std::is_same_v<TInput, MatchNoInput> == false )
            {
                // 이 알림은 상한과 무관하게 싣는다 — 버리면 판이 떠난 사람의 조작으로 계속 돈다
                (void)VectorUtil::removeIf( _listInput, [connectionID]( const ReceivedInput& received )
                { return received._connection == connectionID; } );
                _listInput.push_back( ReceivedInput{ TInput{}, connectionID, SW_TRUE } );
            }
        }
        /** @brief 서버: 신뢰 창이 비는 대로 남은 조각을 잇습니다. 판이 끝나 디렉터가 더 보내지 않아도 마지막 상태가 끝까지 간다. */
        void onPollFinished() override { flushStates(); }

    private:
        /** @brief 서버이고 월드에 들어온 클라이언트가 있으면 true 입니다(받을 쪽이 없는 메시지는 보내지 않는다). */
        bool canSend() const { return _link.isServer() && _link.getPeers().getInWorldCount() > 0; }
        /** @brief 상태 하나를 연결 @p listConnection 의 줄에 넣고 보낼 수 있는 만큼 보냅니다. 뒤처진 클라이언트는 아직 나가지 않은 옛 상태를 건너뛰고 새것을 받는다. */
        void queueState( const vector<int32>& listConnection, const TState& state )
        {
            if ( canSend() == false )
                return;
            optional<vector<uint8>> bytes = MatchNetMessage::pack( state );
            if ( bytes.has_value() == false )
                return; // 범위 밖 값이다(오류는 `pack` 이 남긴다)
            const shared_ptr<const vector<uint8>> pBytes = sw::make_shared<vector<uint8>>( std::move( *bytes ) );
            for ( const int32 connectionID : listConnection )
            {
                (void)_sendQueue.tryPush( connectionID, 0, pBytes ); // 넘는 것은 줄이 알렸다
            }
            flushStates();
        }
        void flushStates()
        {
            if ( canSend() == false )
                return;
            _sendQueue.flush( [this]( int32 connectionID, uint64 /*key*/, NetStatePiece&& piece )
            {
                return _writer.writeMessage<MatchNetMessage::Table, MatchStateMessage>( piece ) &&
                       _writer.send( _link.getPeers(), NetSendTarget::connection( connectionID ), NetSendMode::failOnFull() ) > 0;
            } );
        }
        void reset()
        {
            _remote.reset();
            _listInput.clear();
            _sendQueue.clear();
            _assembly.reset();
        }

    private:
        NetMatchLink          _link{};
        NetMessageWriter      _writer{};
        optional<TState>      _remote{};
        float32               _sinceSend{ 0.0f };
        vector<ReceivedInput> _listInput{}; ///< 서버가 아직 꺼내지 않은 조작
        NetStateSendQueue     _sendQueue{}; ///< 서버가 아직 다 보내지 못한 상태
        NetStateAssembly      _assembly{};  ///< 클라이언트가 모으는 중인 상태
    };
} // namespace sw
