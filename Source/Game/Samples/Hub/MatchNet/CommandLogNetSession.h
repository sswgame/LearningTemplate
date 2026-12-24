/**
 * @file CommandLogNetSession.h
 * @brief 결정적 판의 서버 권위 복제입니다. 상태를 보내지 않고 서버가 받아들인 명령 기록과 걸음 수만 보냅니다(공격로 대전 · 구역 생존).
 * @details 클라이언트는 같은 씨앗 · 카탈로그의 판을 서버가 알린 걸음까지 다시 흘린다.
 *          - 클라이언트는 `Join`(받을 준비가 됐다)과 `Command` 만 보낸다. 자리 번호는 서버가 연결로 정하고 받은 값은 버린다. 봇 전환은 받지 않는다.
 *          - 원격 자리는 온 차례대로 채우고(`TTraits::findSeat`) `Seat` 로 알린다. 자리 없는 연결의 명령은 버린다. 빈 자리는 서버의 판에서 봇이 몬다.
 *          - 한 씬에는 이 복제를 쓰는 판이 하나라 모든 판이 영역 `HubNetMessageRange::kCommandLog` 와 메시지 표 하나를 함께 쓴다.
 *
 *          `TTraits` 는 `Command` · `Catalog` · `Match` 형식과 본문 읽기 · 쓰기, 자리 · 봇 · 끝 판정, 로그를 냅니다.
 *
 * shortcut: 상대에게 숨겨야 할 것(안개 · 블라인드 픽)까지 클라이언트가 계산할 수 있다(RTS 락스텝과 같은 한계), 경쟁전을 열면 상태 복제 + 시야 거르기로 바꾼다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Net/Network/NetSessionSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Samples/Hub/HubNetMessageRange.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetMessageTable.h"
#include "Foundation/Network/Message/NetMessageWriter.h"
#include "Foundation/Network/NetProtocol.h"

#include <utility>

namespace sw
{
    /** @brief 명령 기록 복제 메시지의 표입니다. 본문은 판마다 손으로 쓴 비트라 칸을 바꾸면 본문 판을 올립니다. */
    struct CommandLogNetMessage
    {
        static constexpr uint32 kBodyRevision = 3;

        using Join    = NetLimitedMessageDesc<NetMessageDesc<0, NetMessageDirection::ToServer, NetChannelKind::ReliableOrdered, kBodyRevision>, NetRequestLimit::kCommand>;
        using Command = NetLimitedMessageDesc<NetMessageDesc<1, NetMessageDirection::ToServer, NetChannelKind::ReliableOrdered, kBodyRevision>, NetRequestLimit::kCommand>;
        using Applied = NetMessageDesc<2, NetMessageDirection::ToClient, NetChannelKind::ReliableOrdered, kBodyRevision>;
        using Step    = NetMessageDesc<3, NetMessageDirection::ToClient, NetChannelKind::ReliableOrdered, kBodyRevision>;
        using Seat    = NetMessageDesc<4, NetMessageDirection::ToClient, NetChannelKind::ReliableOrdered, kBodyRevision>;
        using Table   = NetWorldMessageTable<HubNetMessageRange::kCommandLog, Join, Command, Applied, Step, Seat>;
    };

    /**
     * @class CommandLogNetSession
     * @brief 넷 세션에 처리기를 달고(`open`) 명령 · 걸음을 주고받습니다. 판은 디렉터가 흘립니다. 게임 스레드에서 씁니다.
     */
    template <typename TTraits>
    class CommandLogNetSession
        : public NetTableHandler<CommandLogNetSession<TTraits>, CommandLogNetMessage::Table, CommandLogNetMessage::Join, CommandLogNetMessage::Command,
                                 CommandLogNetMessage::Applied, CommandLogNetMessage::Step, CommandLogNetMessage::Seat>
    {
    public:
        using Command = typename TTraits::Command;
        using Catalog = typename TTraits::Catalog;
        using Match   = typename TTraits::Match;

        static constexpr uint32 kMaxStep = 20 * 60 * 60; ///< 받는 걸음 번호의 상한(20 Hz 로 한 시간)

        CommandLogNetSession()           = default;
        ~CommandLogNetSession() override = default;

        // 구독이 이 객체의 주소를 든다 — 옮기면 옛 주소를 가리킨다.
        CommandLogNetSession( const CommandLogNetSession& )            = delete;
        CommandLogNetSession& operator=( const CommandLogNetSession& ) = delete;

        /** @brief 명령 본문을 씁니다. */
        static void writeCommand( BitWriter& writer, const Catalog& catalog, const Command& command ) { TTraits::writeCommand( writer, catalog, command ); }
        /** @brief 명령 본문을 읽습니다. 모르는 종류 · 목록 밖 번호 · 유한하지 않은 좌표 · 모자란 비트면 false 입니다. */
        [[nodiscard]] static bool readCommand( BitReader& reader, const Catalog& catalog, Command& outCommand ) { return TTraits::readCommand( reader, catalog, outCommand ); }

        /** @brief 넷 세션이 열려 있으면 처리기를 답니다. 혼자 하는 판이면 아무것도 하지 않고 true 입니다. 영역을 남이 쥐었으면 false 입니다. */
        [[nodiscard]] bool open( const Catalog& catalog )
        {
            close();
            _pCatalog                              = &catalog;
            NetSessionSubsystem* const pNetSession = game::findSubsystem<NetSessionSubsystem>();
            if ( pNetSession == nullptr || pNetSession->isActive() == false )
                return true; // 혼자 하는 판이다
            _handlerSubscription = pNetSession->getRouter().registerHandler( this );
            if ( _handlerSubscription.isActive() == false )
            {
                TTraits::reportHandlerTaken();
                return false;
            }
            _pNetSession = pNetSession;
            return true;
        }
        void close()
        {
            _handlerSubscription.reset();
            _pNetSession = nullptr;
            reset();
        }

        bool isServer() const { return _pNetSession != nullptr && _pNetSession->getPeers().isServer(); }
        bool isClient() const { return _pNetSession != nullptr && _pNetSession->getPeers().isServer() == false; }
        /** @brief 서버 — 자리 @p slot 에 원격 연결이 앉아 있으면 true 입니다. */
        bool isSeated( int32 slot ) const
        {
            for ( const RemoteSeat& seat : _listSeat )
            {
                if ( seat._slot == slot )
                    return true;
            }
            return false;
        }
        /** @brief 클라이언트 — 서버가 정한 내 자리입니다. 아직 못 받았으면 `constant::invalid_index::kInt32` 입니다. */
        int32 getSeatSlot() const { return _seatSlot; }

        /**
         * @brief 클라이언트 — 명령을 서버에 보냅니다. 보내지 못하면 false 입니다.
         * @details 후보를 차례로 내고 첫 true 에서 멈추는 명령(`TTraits::isCandidateCommand`)은 @p match 의 사본이 받아들일 때만 보낸다.
         */
        [[nodiscard]] bool sendCommand( const Match& match, Command command )
        {
            if ( isClient() == false )
                return false;
            if ( TTraits::isCandidateCommand( command ) )
            {
                TTraits::setSlot( command, _seatSlot );
                // shortcut: 후보 하나마다 판을 명령 기록까지 복사한다(기록은 판이 길수록 는다), 복사가 프레임에 보이면 판에 `canApply` 를 둔다
                Match preview = match;
                if ( preview.submit( command ) == false )
                    return false;
            }
            TTraits::writeCommand( _writer.template beginMessage<CommandLogNetMessage::Table, CommandLogNetMessage::Command>(), *_pCatalog, command );
            return _writer.send( _pNetSession->getPeers(), NetSendTarget::connection( kServerAddress ) ) != 0;
        }

        /** @brief 서버 — 빈 원격 자리를 봇에 맡기고(자리 0 은 호스트다) 원격의 요청을 판에 넣습니다. */
        void applyRequests( Match& match )
        {
            for ( int32 slot = 1; slot < TTraits::countSlots( *_pCatalog ); ++slot )
            {
                const bool bBot = isSeated( slot ) == false;
                if ( TTraits::isBot( match, slot ) != bBot )
                    (void)match.submit( TTraits::makeBotCommand( slot, bBot ) ); // 끝난 판만 거절한다
            }
            for ( const Command& request : _listReceived )
            {
                (void)match.submit( request ); // 자리는 세션이 연결로 정했다. 지금 할 수 없는 요청은 판이 거절한다
            }
            _listReceived.clear();
        }
        /** @brief 서버 — 아직 안 보낸 명령 기록과 걸음 수를 원격 연결에 보냅니다. */
        void sendProgress( const vector<Command>& listLog, uint32 stepCount )
        {
            if ( isServer() == false )
                return;
            for ( RemoteSeat& seat : _listSeat )
            {
                const NetSendTarget target = NetSendTarget::connection( seat._connection );
                if ( seat._bAnnounced == SW_FALSE )
                {
                    _writer.template beginMessage<CommandLogNetMessage::Table, CommandLogNetMessage::Seat>().writeUint32( static_cast<uint32>( seat._slot ) );
                    if ( _writer.send( _pNetSession->getPeers(), target, NetSendMode::failOnFull() ) == 0 )
                        continue;
                    seat._bAnnounced = SW_TRUE;
                }
                // 명령을 모두 보낸 뒤에만 걸음을 알린다 — 걸음이 앞서면 클라이언트가 명령 없이 지나친다. 창이 차면 다음 갱신에 이어 보낸다.
                bool bSentAll = true;
                while ( bSentAll && seat._sentCount < listLog.size() )
                {
                    TTraits::writeCommand( _writer.template beginMessage<CommandLogNetMessage::Table, CommandLogNetMessage::Applied>(), *_pCatalog, listLog[seat._sentCount] );
                    bSentAll = _writer.send( _pNetSession->getPeers(), target, NetSendMode::failOnFull() ) != 0;
                    seat._sentCount += bSentAll ? 1 : 0;
                }
                if ( bSentAll == false || stepCount == seat._sentStep )
                    continue;
                _writer.template beginMessage<CommandLogNetMessage::Table, CommandLogNetMessage::Step>().writeUint32( stepCount );
                if ( _writer.send( _pNetSession->getPeers(), target, NetSendMode::failOnFull() ) != 0 )
                    seat._sentStep = stepCount;
            }
        }
        /** @brief 클라이언트 — 첫 걸음을 받을 때까지 1 초마다 `Join` 을 보내고, 받은 기록을 그 걸음에 넣으며 서버의 걸음까지 흘립니다. */
        void advanceClient( Match& match, float32 deltaSeconds )
        {
            requestJoin( deltaSeconds );
            for ( const Command& command : _listReceived )
            {
                while ( match.getStepCount() < command._step && TTraits::isEnded( match ) == false )
                {
                    match.step();
                }
                if ( match.submit( command ) == false )
                    TTraits::reportDesync( command._step );
            }
            _listReceived.clear();
            while ( match.getStepCount() < _serverStep && TTraits::isEnded( match ) == false )
            {
                match.step();
            }
        }

        NetHandleResult receive( CommandLogNetMessage::Join, const NetMessageContext& context, BitReader& body )
        {
            if ( body.readEnd() == false )
                return NetHandleResult::Malformed;
            for ( const RemoteSeat& seat : _listSeat )
            {
                if ( seat._connection == context._connectionID )
                    return NetHandleResult::Handled; // 다시 온 요청이다
            }
            for ( int32 order = 0; TTraits::findSeat( *_pCatalog, order ) != constant::invalid_index::kInt32; ++order )
            {
                const int32 slot = TTraits::findSeat( *_pCatalog, order );
                if ( isSeated( slot ) )
                    continue;
                RemoteSeat seat;
                seat._connection = context._connectionID;
                seat._slot       = slot;
                seat._sentStep   = kNoStepSent;
                _listSeat.push_back( seat );
                TTraits::reportSeated( context._connectionID, slot );
                break;
            }
            return NetHandleResult::Handled; // 자리가 다 찼으면 앉히지 않는다
        }
        NetHandleResult receive( CommandLogNetMessage::Command, const NetMessageContext& context, BitReader& body )
        {
            Command command;
            if ( TTraits::readCommand( body, *_pCatalog, command ) == false || body.readEnd() == false )
                return NetHandleResult::Malformed;
            // 자리 없는 연결의 명령과 봇 전환(클라이언트가 시킬 일이 아니다)은 버린다. 자리는 연결이 정하고 받은 값은 버린다.
            for ( const RemoteSeat& seat : _listSeat )
            {
                if ( seat._connection != context._connectionID || TTraits::isBotCommand( command ) )
                    continue;
                TTraits::setSlot( command, seat._slot );
                _listReceived.push_back( command );
            }
            return NetHandleResult::Handled;
        }
        NetHandleResult receive( CommandLogNetMessage::Applied, const NetMessageContext& /*context*/, BitReader& body )
        {
            Command    command;
            const bool bRead = TTraits::readCommand( body, *_pCatalog, command ) && body.readEnd();
            if ( bRead == false || command._step > kMaxStep )
                return NetHandleResult::Malformed;
            _listReceived.push_back( command );
            return NetHandleResult::Handled;
        }
        NetHandleResult receive( CommandLogNetMessage::Step, const NetMessageContext& /*context*/, BitReader& body )
        {
            const uint32 stepCount = body.readUint32();
            if ( body.readEnd() == false || stepCount > kMaxStep )
                return NetHandleResult::Malformed;
            _serverStep    = stepCount;
            _bStepReceived = SW_TRUE;
            return NetHandleResult::Handled;
        }
        NetHandleResult receive( CommandLogNetMessage::Seat, const NetMessageContext& /*context*/, BitReader& body )
        {
            const uint32 slot = body.readUint32();
            if ( body.readEnd() == false || slot >= static_cast<uint32>( TTraits::countSlots( *_pCatalog ) ) )
                return NetHandleResult::Malformed;
            _seatSlot = static_cast<int32>( slot );
            return NetHandleResult::Handled;
        }
        /** @brief 새 월드입니다 — 앞 월드의 값을 잊습니다. */
        void onWorldOpened( uint32 /*generation*/ ) override { reset(); }
        /** @brief 서버 — 원격 연결이 떠났으면 자리를 비웁니다. */
        void onPeerLeftWorld( int32 connectionID ) override
        {
            const auto isGone = [connectionID]( const RemoteSeat& seat )
            { return seat._connection == connectionID; };
            if ( VectorUtil::removeIf( _listSeat, isGone ) > 0 )
                TTraits::reportPeerLeft( connectionID );
        }

    private:
        static constexpr Duration kJoinInterval  = Duration::fromMilliseconds( 1000 );
        static constexpr uint32   kNoStepSent    = 0xFFFFFFFFu;
        static constexpr int32    kServerAddress = 0; ///< 클라이언트가 보는 서버의 연결 번호

        /** @brief 서버가 보는 원격 자리 하나입니다. */
        struct RemoteSeat
        {
            size_t _sentCount{ 0 };
            int32  _connection{ 0 };
            int32  _slot{ 0 };
            uint32 _sentStep{ 0 };
            uint8  _bAnnounced{ 0 };
        };

        void reset()
        {
            _listReceived.clear();
            _listSeat.clear();
            _serverStep    = 0;
            _seatSlot      = constant::invalid_index::kInt32;
            _sinceJoin     = kJoinInterval.toSecondsFloat32();
            _bStepReceived = SW_FALSE;
        }
        void requestJoin( float32 deltaSeconds )
        {
            if ( isClient() == false || _bStepReceived == SW_TRUE )
                return;
            _sinceJoin += deltaSeconds;
            if ( _sinceJoin < kJoinInterval.toSecondsFloat32() )
                return;
            (void)_writer.template beginMessage<CommandLogNetMessage::Table, CommandLogNetMessage::Join>();
            if ( _writer.send( _pNetSession->getPeers(), NetSendTarget::connection( kServerAddress ) ) != 0 )
                _sinceJoin = 0.0f;
        }

    private:
        Subscription         _handlerSubscription{};
        NetSessionSubsystem* _pNetSession{ nullptr };
        const Catalog*       _pCatalog{ nullptr };
        NetMessageWriter     _writer{};
        vector<Command>      _listReceived{}; ///< 서버는 원격의 요청, 클라이언트는 서버가 받아들인 명령
        vector<RemoteSeat>   _listSeat{};
        uint32               _serverStep{ 0 };
        int32                _seatSlot{ constant::invalid_index::kInt32 };
        float32              _sinceJoin{ kJoinInterval.toSecondsFloat32() };
        uint8                _bStepReceived{ SW_FALSE };
    };
} // namespace sw
