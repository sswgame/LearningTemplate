/**
 * @file CommandLogNetSession.h
 * @brief 결정적 판의 서버 권위 복제입니다. 상태를 보내지 않고 서버가 받아들인 명령 기록과 걸음 수만 보냅니다(공격로 대전 · 구역 생존).
 * @details 클라이언트는 같은 씨앗 · 카탈로그의 판을 서버가 알린 걸음까지 다시 흘린다.
 *          - 클라이언트는 `CommandLogNetJoinMessage`(받을 준비가 됐다)와 `CommandLogNetCommandMessage` 만 보낸다. 자리 번호는 서버가 연결로 정하고 받은 값은 버린다. 봇 전환은 받지 않는다.
 *          - 원격 자리는 온 차례대로 채우고(`TTraits::findSeat`) `CommandLogNetSeatMessage` 로 알린다. 자리 없는 연결의 명령은 버린다. 빈 자리는 서버의 판에서 봇이 몬다.
 *          - 한 씬에는 이 복제를 쓰는 판이 하나라 모든 판이 영역 `HubNetMessageRange::kCommandLog` 를 함께 쓴다. 명령 본문이 판마다 달라 와이어 버전도 판마다 다르다.
 *
 *          `TTraits` 는 `Command` · `Body`(명령의 넷 본문) · `Catalog` · `Match` 형식과 명령 ↔ 본문 바꾸기, 자리 · 봇 · 끝 판정, 로그를 냅니다.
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

#include "Engine/Network/Session/NetMessageBodyCodec.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Samples/Hub/Network/HubNetMessageRange.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetMessageTable.h"
#include "Foundation/Network/Message/NetMessageWriter.h"
#include "Foundation/Network/NetProtocol.h"
#include "Foundation/Reflection/ReflectionMacros.h"

#include <utility>

namespace sw
{
    /** @brief 클라이언트가 받을 준비가 됐다는 신호입니다. 실을 값이 없습니다. */
    REFLECT()
    struct CommandLogJoinBody
    {
        REFLECT_BODY();
    };

    /** @brief 서버가 흘린 걸음 수입니다. */
    REFLECT()
    struct CommandLogStepBody
    {
        REFLECT_BODY();
        PROPERTY()
        uint32 _stepCount{ 0 };
    };

    /** @brief 서버가 정한 받는 쪽의 자리입니다. */
    REFLECT()
    struct CommandLogSeatBody
    {
        REFLECT_BODY();
        PROPERTY()
        uint32 _slot{ 0 };
    };

    /** @brief 명령 기록 복제 메시지의 표입니다. @p TCommandBody 는 그 판의 명령 본문입니다. */
    template <typename TCommandBody>
    struct CommandLogNetMessage
    {
        using Table = NetWorldMessageTable<HubNetMessageRange::kCommandLog,
                                           NetLimitedMessageDesc<NetMessageBodyDesc<struct CommandLogNetJoinMessage, 0, NetMessageDirection::ToServer, NetChannelType::ReliableOrdered, CommandLogJoinBody>, NetRequestLimit::kCommand>,
                                           NetLimitedMessageDesc<NetMessageBodyDesc<struct CommandLogNetCommandMessage, 1, NetMessageDirection::ToServer, NetChannelType::ReliableOrdered, TCommandBody>, NetRequestLimit::kCommand>,
                                           NetMessageBodyDesc<struct CommandLogNetAppliedMessage, 2, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered, TCommandBody>,
                                           NetMessageBodyDesc<struct CommandLogNetStepMessage, 3, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered, CommandLogStepBody>,
                                           NetMessageBodyDesc<struct CommandLogNetSeatMessage, 4, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered, CommandLogSeatBody>>;
    };

    /**
     * @class CommandLogNetSession
     * @brief 넷 세션에 처리기를 달고(`open`) 명령 · 걸음을 주고받습니다. 판은 디렉터가 흘립니다. 게임 스레드에서 씁니다.
     */
    template <typename TTraits>
    class CommandLogNetSession
        : public NetTableHandler<CommandLogNetSession<TTraits>, typename CommandLogNetMessage<typename TTraits::Body>::Table, NetMessageDirection::Both>
    {
    public:
        using Command = typename TTraits::Command;
        using Body    = typename TTraits::Body;
        using Message = CommandLogNetMessage<Body>;
        using Catalog = typename TTraits::Catalog;
        using Match   = typename TTraits::Match;

        static constexpr uint32 kMaxStep = 20 * 60 * 60; ///< 받는 걸음 번호의 상한(20 Hz 로 한 시간)

        CommandLogNetSession()           = default;
        ~CommandLogNetSession() override = default;

        // 구독이 이 객체의 주소를 든다 — 옮기면 옛 주소를 가리킨다.
        CommandLogNetSession( const CommandLogNetSession& )            = delete;
        CommandLogNetSession& operator=( const CommandLogNetSession& ) = delete;

        /** @brief 넷 세션이 열려 있으면 처리기를 답니다. 혼자 하는 판이면 아무것도 하지 않고 true 입니다. 영역을 남이 쥐었으면 false 입니다. */
        [[nodiscard]] bool open( const Catalog& catalog )
        {
            close();
            _pCatalog                              = &catalog;
            NetSessionSubsystem* const pNetSession = GameInstanceSubsystem::findSubsystem<NetSessionSubsystem>();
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
            return _writer.template writeMessage<typename Message::Table, CommandLogNetCommandMessage>( TTraits::makeBody( *_pCatalog, command ) ) &&
                   _writer.send( _pNetSession->getPeers(), NetSendTarget::connection( kServerAddress ) ) != 0;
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
                    if ( trySend<CommandLogNetSeatMessage>( target, CommandLogSeatBody{ static_cast<uint32>( seat._slot ) } ) == false )
                        continue;
                    seat._bAnnounced = SW_TRUE;
                }
                // 명령을 모두 보낸 뒤에만 걸음을 알린다 — 걸음이 앞서면 클라이언트가 명령 없이 지나친다. 창이 차면 다음 갱신에 이어 보낸다.
                bool bSentAll = true;
                while ( bSentAll && seat._sentCount < listLog.size() )
                {
                    bSentAll = trySend<CommandLogNetAppliedMessage>( target, TTraits::makeBody( *_pCatalog, listLog[seat._sentCount] ) );
                    seat._sentCount += bSentAll ? 1 : 0;
                }
                if ( bSentAll == false || stepCount == seat._sentStep )
                    continue;
                if ( trySend<CommandLogNetStepMessage>( target, CommandLogStepBody{ stepCount } ) )
                    seat._sentStep = stepCount;
            }
        }
        /** @brief 클라이언트 — 첫 걸음을 받을 때까지 1 초마다 `CommandLogNetJoinMessage` 를 보내고, 받은 기록을 그 걸음에 넣으며 서버의 걸음까지 흘립니다. */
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

        NetHandleResult receive( NetMessageKey<CommandLogNetJoinMessage>, const NetMessageContext& context, const CommandLogJoinBody& /*body*/ )
        {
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
        NetHandleResult receive( NetMessageKey<CommandLogNetCommandMessage>, const NetMessageContext& context, const Body& body )
        {
            Command command;
            if ( TTraits::tryFromBody( *_pCatalog, body, command ) == false )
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
        NetHandleResult receive( NetMessageKey<CommandLogNetAppliedMessage>, const NetMessageContext& /*context*/, const Body& body )
        {
            Command command;
            if ( TTraits::tryFromBody( *_pCatalog, body, command ) == false || command._step > kMaxStep )
                return NetHandleResult::Malformed;
            _listReceived.push_back( command );
            return NetHandleResult::Handled;
        }
        NetHandleResult receive( NetMessageKey<CommandLogNetStepMessage>, const NetMessageContext& /*context*/, const CommandLogStepBody& body )
        {
            if ( body._stepCount > kMaxStep )
                return NetHandleResult::Malformed;
            _serverStep    = body._stepCount;
            _bStepReceived = SW_TRUE;
            return NetHandleResult::Handled;
        }
        NetHandleResult receive( NetMessageKey<CommandLogNetSeatMessage>, const NetMessageContext& /*context*/, const CommandLogSeatBody& body )
        {
            if ( body._slot >= static_cast<uint32>( TTraits::countSlots( *_pCatalog ) ) )
                return NetHandleResult::Malformed;
            _seatSlot = static_cast<int32>( body._slot );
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

        /** @brief 서버 — 메시지 하나를 보냅니다. 신뢰 창이 차거나 쓸 수 없는 값이면 false 이고 다음 갱신에 다시 보냅니다. */
        template <typename TKey>
        [[nodiscard]] bool trySend( const NetSendTarget& target, const typename Message::Table::template MessageOf<TKey>::Body& body )
        {
            return _writer.template writeMessage<typename Message::Table, TKey>( body ) && _writer.send( _pNetSession->getPeers(), target, NetSendMode::failOnFull() ) != 0;
        }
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
            const bool bWritten = _writer.template writeMessage<typename Message::Table, CommandLogNetJoinMessage>( CommandLogJoinBody{} );
            if ( bWritten && _writer.send( _pNetSession->getPeers(), NetSendTarget::connection( kServerAddress ) ) != 0 )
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
