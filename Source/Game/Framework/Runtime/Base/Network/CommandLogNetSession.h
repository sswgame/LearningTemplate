/**
 * @file CommandLogNetSession.h
 * @brief 결정적 판의 서버 권위 복제입니다. 상태를 보내지 않고 서버가 받아들인 명령 기록과 걸음 수만 보냅니다(공격로 대전 · 구역 생존).
 * @details 클라이언트는 같은 씨앗 · 카탈로그의 판을 서버가 알린 걸음까지 다시 흘린다.
 *          - 클라이언트는 `MatchJoinMessage`(받을 준비가 됐다)와 명령만 보낸다. 자리 번호는 서버가 연결로 정하고 받은 값은 버린다. 봇 전환은 받지 않는다.
 *          - 원격 자리는 온 차례대로 채우고(`TTraits::findSeat`) `MatchSeatMessage` 로 알린다. 자리 없는 연결의 명령은 버린다. 빈 자리는 서버의 판에서 봇이 몬다.
 *          - 요청(`MatchCommandMessage`)과 받아들인 기록(`MatchAppliedCommandMessage`)은 다른 줄이고, 본문은 둘 다 판의 명령 형식(`TTraits::Body`)의 바이트다.
 *
 *          `TTraits` 는 `Command` · `Body`(명령의 넷 본문) · `Catalog` · `Match` 형식과 명령 ↔ 본문 바꾸기, 자리 · 봇 · 끝 판정을 냅니다.
 *
 * shortcut: 상대에게 숨겨야 할 것(안개 · 블라인드 픽)까지 클라이언트가 계산할 수 있다(RTS 락스텝과 같은 한계), 경쟁전을 열면 상태 복제 + 시야 거르기로 바꾼다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Time/Duration.h"

#include "Game/Framework/Runtime/Base/Network/MatchNetMessage.h"
#include "Game/Framework/Runtime/Base/Network/NetMatchLink.h"
#include "Game/Framework/Runtime/Base/Network/RemoteSeatTable.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetMessageTable.h"
#include "Foundation/Network/Message/NetMessageWriter.h"

#include <utility>

namespace sw
{
    /**
     * @class CommandLogNetSession
     * @brief 넷 세션에 처리기를 달고(`open`) 명령 · 걸음을 주고받습니다. 판은 디렉터가 흘립니다. 게임 스레드에서 씁니다.
     */
    template <typename TTraits>
    class CommandLogNetSession
        : public NetTableHandler<CommandLogNetSession<TTraits>, MatchNetMessage::Table, NetMessageDirection::Both>
    {
    public:
        using Command = typename TTraits::Command;
        using Body    = typename TTraits::Body;
        using Catalog = typename TTraits::Catalog;
        using Match   = typename TTraits::Match;

        static constexpr uint32 kMaxStep = 20 * 60 * 60; ///< 받는 걸음 번호의 상한(20 Hz 로 한 시간)

        CommandLogNetSession()           = default;
        ~CommandLogNetSession() override = default;

        // 구독이 이 객체의 주소를 든다 — 옮기면 옛 주소를 가리킨다.
        CommandLogNetSession( const CommandLogNetSession& )            = delete;
        CommandLogNetSession& operator=( const CommandLogNetSession& ) = delete;

        /**
         * @brief 넷 세션이 열려 있으면 방금 연 판 @p match 에 처리기를 답니다. 혼자 하는 판이면 아무것도 하지 않고 true 입니다. 영역을 남이 쥐었으면 false 입니다.
         * @details 클라이언트의 판은 서버의 기록만 받는다 — 디렉터가 시작하며 넣은 자동 플레이 명령을 버리게 판을 다시 연다.
         */
        [[nodiscard]] bool open( Match& match )
        {
            const Catalog& catalog = *match.getCatalog();
            close();
            _pCatalog = &catalog;
            vector<int32> listSeatOrder;
            for ( int32 slot = TTraits::findSeat( catalog, 0 ); slot != RemoteSeat::kNoSeat; slot = TTraits::findSeat( catalog, static_cast<int32>( listSeatOrder.size() ) ) )
            {
                listSeatOrder.push_back( slot );
            }
            _seatTable.initialize( std::move( listSeatOrder ) );
            if ( _link.attach( *this ) == false )
                return false;
            return isClient() == false || match.restart();
        }
        void close()
        {
            _link.close();
            reset();
        }

        bool isClient() const { return _link.isClient(); }
        /** @brief 클라이언트 — 화면이 볼 자리입니다. 자리를 받기 전에는 첫 원격 자리입니다(명령은 `sendCommand` 가 막는다). */
        int32 getLocalSlot() const { return isSeatKnown() ? _seatSlot : TTraits::findSeat( *_pCatalog, 0 ); }
        /** @brief 원격 플레이어의 명령이 판에 들어간 수입니다(서버 · 클라이언트 같다). 자리 0 은 호스트이고 봇은 명령을 내지 않으므로 나머지가 원격의 것이다. */
        static int32 countRemoteCommands( const Match& match )
        {
            int32 count = 0;
            for ( const Command& command : match.getCommandLog() )
            {
                count += TTraits::getSlot( command ) != 0 && TTraits::isBotCommand( command ) == false ? 1 : 0;
            }
            return count;
        }

        /**
         * @brief 클라이언트 — 명령을 서버에 보냅니다. 아직 자리가 없거나 보내지 못하면 false 입니다.
         * @details 후보를 차례로 내고 첫 true 에서 멈추는 명령(`TTraits::isCandidateCommand`)은 @p match 의 사본이 받아들일 때만 보낸다.
         */
        [[nodiscard]] bool sendCommand( const Match& match, Command command )
        {
            if ( isClient() == false || isSeatKnown() == false )
                return false;
            if ( TTraits::isCandidateCommand( command ) )
            {
                TTraits::setSlot( command, _seatSlot );
                // shortcut: 후보 하나마다 판을 명령 기록까지 복사한다(기록은 판이 길수록 는다), 복사가 프레임에 보이면 판에 `canApply` 를 둔다
                Match preview = match;
                if ( preview.submit( command ) == false )
                    return false;
            }
            return MatchNetMessage::write<MatchCommandMessage>( _writer, TTraits::makeBody( *_pCatalog, command ) ) &&
                   _writer.send( _link.getPeers(), NetSendTarget::connection( kServerAddress ) ) != 0;
        }

        /** @brief 서버 — 빈 원격 자리를 봇에 맡기고(자리 0 은 호스트다) 원격의 요청을 판에 넣습니다. 혼자 하는 판이면 아무것도 하지 않습니다. */
        void applyRequests( Match& match )
        {
            if ( _link.isServer() == false )
                return;
            for ( int32 slot = 1; slot < TTraits::countSlots( *_pCatalog ); ++slot )
            {
                const bool bBot = _seatTable.isSeated( slot ) == false;
                if ( TTraits::isBot( match, slot ) != bBot )
                    (void)match.submit( TTraits::makeBotCommand( slot, bBot ) ); // 끝난 판만 거절한다
            }
            for ( const Command& request : _listReceived )
            {
                (void)match.submit( request ); // 자리는 세션이 연결로 정했다. 지금 할 수 없는 요청은 판이 거절한다
            }
            _listReceived.clear();
        }
        /** @brief 서버 — 아직 안 보낸 명령 기록과 걸음 수를 앉은 원격 연결에 보냅니다. 혼자 하는 판이면 아무것도 하지 않습니다. */
        void sendProgress( const Match& match )
        {
            if ( _link.isServer() == false )
                return;
            const vector<Command>& listLog   = match.getCommandLog();
            const uint32           stepCount = match.getStepCount();
            for ( ProgressSeat& seat : _seatTable.getMutableAll() )
            {
                if ( seat._seat == RemoteSeat::kNoSeat )
                    continue;
                const NetSendTarget target = NetSendTarget::connection( seat._connection );
                if ( seat._bAnnounced == SW_FALSE )
                {
                    if ( _writer.template writeMessage<MatchNetMessage::Table, MatchSeatMessage>( MatchSeatBody{ static_cast<uint32>( seat._seat ) } ) == false || trySend( target ) == false )
                        continue;
                    seat._bAnnounced = SW_TRUE;
                }
                // 명령을 모두 보낸 뒤에만 걸음을 알린다 — 걸음이 앞서면 클라이언트가 명령 없이 지나친다. 창이 차면 다음 갱신에 이어 보낸다.
                bool bSentAll = true;
                while ( bSentAll && seat._sentCount < listLog.size() )
                {
                    bSentAll = MatchNetMessage::write<MatchAppliedCommandMessage>( _writer, TTraits::makeBody( *_pCatalog, listLog[seat._sentCount] ) ) && trySend( target );
                    seat._sentCount += bSentAll ? 1 : 0;
                }
                if ( bSentAll == false || stepCount == seat._sentStep )
                    continue;
                if ( _writer.template writeMessage<MatchNetMessage::Table, MatchStepMessage>( MatchStepBody{ stepCount } ) && trySend( target ) )
                    seat._sentStep = stepCount;
            }
        }
        /**
         * @brief 클라이언트 — 첫 걸음을 받을 때까지 1 초마다 `MatchJoinMessage` 를 보내고, 받은 기록을 그 걸음에 넣으며 서버의 걸음까지 흘립니다.
         * @return 클라이언트가 아니면 아무것도 하지 않고 false 입니다(판은 디렉터가 흘린다).
         */
        [[nodiscard]] bool advanceClient( Match& match, float32 deltaSeconds )
        {
            if ( isClient() == false )
                return false;
            requestJoin( deltaSeconds );
            for ( const Command& command : _listReceived )
            {
                while ( match.getStepCount() < command._step && TTraits::isEnded( match ) == false )
                {
                    match.step();
                }
                if ( match.submit( command ) == false )
                    SW_LOG_ERROR_ID( "MatchNet.Desync", "[MatchNet] 걸음 %# 에 서버가 받아들인 명령이 여기서는 들어가지 않습니다 - 두 판이 갈라졌습니다", command._step );
            }
            _listReceived.clear();
            while ( match.getStepCount() < _serverStep && TTraits::isEnded( match ) == false )
            {
                match.step();
            }
            return true;
        }

        /** @brief 서버 — 연결을 앉힙니다. 다시 온 요청은 같은 자리이고, 다 찼으면 앉히지 않습니다. */
        NetHandleResult receive( NetMessageKey<MatchJoinMessage>, const NetMessageContext& context, const MatchJoinBody& /*body*/ )
        {
            (void)_seatTable.assign( context._connectionID );
            return NetHandleResult::Handled;
        }
        /** @brief 서버 — 원격의 요청입니다. 자리 없는 연결의 명령과 봇 전환(클라이언트가 시킬 일이 아니다)은 버립니다. 자리는 연결이 정하고 받은 값은 버립니다. */
        NetHandleResult receive( NetMessageKey<MatchCommandMessage>, const NetMessageContext& context, const MatchInputBody& body )
        {
            Command command;
            if ( tryReadCommand( body, command ) == false )
                return NetHandleResult::Malformed;
            const ProgressSeat* const pSeat   = _seatTable.find( context._connectionID );
            const bool                bSeated = pSeat != nullptr && pSeat->_seat != RemoteSeat::kNoSeat;
            if ( bSeated == false || TTraits::isBotCommand( command ) )
                return NetHandleResult::Handled;
            TTraits::setSlot( command, pSeat->_seat );
            _listReceived.push_back( command );
            return NetHandleResult::Handled;
        }
        /** @brief 클라이언트 — 서버가 받아들인 명령입니다. */
        NetHandleResult receive( NetMessageKey<MatchAppliedCommandMessage>, const NetMessageContext& /*context*/, const MatchInputBody& body )
        {
            Command command;
            if ( tryReadCommand( body, command ) == false || command._step > kMaxStep )
                return NetHandleResult::Malformed;
            _listReceived.push_back( command );
            return NetHandleResult::Handled;
        }
        NetHandleResult receive( NetMessageKey<MatchStepMessage>, const NetMessageContext& /*context*/, const MatchStepBody& body )
        {
            if ( body._stepCount > kMaxStep )
                return NetHandleResult::Malformed;
            _serverStep    = body._stepCount;
            _bStepReceived = SW_TRUE;
            return NetHandleResult::Handled;
        }
        NetHandleResult receive( NetMessageKey<MatchSeatMessage>, const NetMessageContext& /*context*/, const MatchSeatBody& body )
        {
            if ( body._slot >= static_cast<uint32>( TTraits::countSlots( *_pCatalog ) ) )
                return NetHandleResult::Malformed;
            _seatSlot = static_cast<int32>( body._slot );
            return NetHandleResult::Handled;
        }
        /** @brief 상태를 보내는 판의 줄입니다. 같은 월드의 상대는 같은 판을 돌리므로 올 일이 없다. */
        template <typename TKey, typename TBody>
        NetHandleResult receive( NetMessageKey<TKey>, const NetMessageContext& /*context*/, const TBody& /*body*/ )
        {
            return NetHandleResult::Malformed;
        }
        /** @brief 새 월드입니다 — 앞 월드의 값을 잊습니다. */
        void onWorldOpened( uint32 /*generation*/ ) override { reset(); }
        /** @brief 서버 — 원격 연결이 떠났으면 자리를 비웁니다. */
        void onPeerLeftWorld( int32 connectionID ) override
        {
            SW_LOG_INFO_ID( "MatchNet.PeerLeft", "[MatchNet] 연결 %# 가 판의 월드를 떠났습니다", connectionID ); // 두 프로세스 시나리오가 호스트를 끝내는 신호다
            _seatTable.release( connectionID );
        }

    private:
        static constexpr Duration kJoinInterval  = Duration::fromMilliseconds( 1000 );
        static constexpr uint32   kNoStepSent    = 0xFFFFFFFFu;
        static constexpr int32    kServerAddress = 0; ///< 클라이언트가 보는 서버의 연결 번호

        /** @brief 원격 연결의 자리와 어디까지 보냈는지입니다. */
        struct ProgressSeat : RemoteSeat
        {
            size_t _sentCount{ 0 };
            uint32 _sentStep{ kNoStepSent };
            uint8  _bAnnounced{ SW_FALSE };
        };

        /** @brief 클라이언트 — 서버가 정한 내 자리를 받았으면 true 입니다. */
        bool isSeatKnown() const { return _seatSlot != RemoteSeat::kNoSeat; }
        /** @brief 받은 바이트를 명령으로 읽습니다. 형식이 다르거나 판에 없는 값이 실렸으면 false 입니다. */
        [[nodiscard]] bool tryReadCommand( const MatchInputBody& body, Command& outCommand ) const
        {
            Body received;
            return MatchNetMessage::read( body._bytes, received ) && TTraits::tryFromBody( *_pCatalog, received, outCommand );
        }
        /** @brief 서버 — 쓴 메시지를 보냅니다. 신뢰 창이 차면 false 이고 다음 갱신에 다시 보냅니다. */
        [[nodiscard]] bool trySend( const NetSendTarget& target ) { return _writer.send( _link.getPeers(), target, NetSendMode::failOnFull() ) != 0; }
        void               reset()
        {
            _listReceived.clear();
            _seatTable.clear();
            _serverStep    = 0;
            _seatSlot      = RemoteSeat::kNoSeat;
            _sinceJoin     = kJoinInterval.toSecondsFloat32();
            _bStepReceived = SW_FALSE;
        }
        void requestJoin( float32 deltaSeconds )
        {
            if ( _bStepReceived == SW_TRUE )
                return;
            _sinceJoin += deltaSeconds;
            if ( _sinceJoin < kJoinInterval.toSecondsFloat32() )
                return;
            const bool bWritten = _writer.template writeMessage<MatchNetMessage::Table, MatchJoinMessage>( MatchJoinBody{} );
            if ( bWritten && _writer.send( _link.getPeers(), NetSendTarget::connection( kServerAddress ) ) != 0 )
                _sinceJoin = 0.0f;
        }

    private:
        NetMatchLink                  _link{};
        const Catalog*                _pCatalog{ nullptr };
        NetMessageWriter              _writer{};
        vector<Command>               _listReceived{}; ///< 서버는 원격의 요청, 클라이언트는 서버가 받아들인 명령
        RemoteSeatTable<ProgressSeat> _seatTable{};
        uint32                        _serverStep{ 0 };
        int32                         _seatSlot{ RemoteSeat::kNoSeat }; ///< 클라이언트 — 서버가 정한 내 자리
        float32                       _sinceJoin{ kJoinInterval.toSecondsFloat32() };
        uint8                         _bStepReceived{ SW_FALSE };
    };
} // namespace sw
