#include "pch.h"

#include "Core/Delegate/Subscription.h"
#include "Core/Serialization/BitWriter.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetMessageRouter.h"
#include "Foundation/Network/Message/NetMessageTable.h"
#include "Foundation/Network/Message/NetMessageWriter.h"
#include "Foundation/Network/Message/NetStatsReport.h"
#include "Foundation/Network/Transport/INetTransport.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/FakeNetPeers.h"
#include "Unit/Foundation/Network/LoopbackCluster.h"
#include "Unit/Foundation/Network/Message/NetMessageWriterTestAccess.h"
#include "Unit/Foundation/Network/Message/NetNumberBody.h"
#include "Unit/Foundation/Network/NetTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestNetMessageRouter )

// 메시지 라우터 — 영역 · 종류로 나눠 주기, 겹치는 처리기 거절, 라우터가 먼저 사라짐, 깨진 메시지 세기, 사건이 메시지보다 먼저, 상대 모두에게 보내기 · 중계.

using namespace sw;
using test::NetNumberBody;
using test::NetNumberMessageDesc;
using test::NetTestUtil;

/** @brief 안을 보는 테스트 창구입니다(`PROPERTY( Transient )` 칸을 읽는다). */
struct NetMessageRouterTestAccess
{
    static constexpr const utf8* kHeldField           = "_listHeldByConnection";
    static constexpr const utf8* kMalformedField      = "_malformedCount";
    static constexpr const utf8* kOtherWorldField     = "_otherWorldCount";
    static constexpr const utf8* kOverLimitField      = "_overLimitCount";
    static constexpr const utf8* kDeliveryFailedField = "_deliveryFailedCount";

    /** @brief 보류 중인 메시지 수입니다. */
    static int32 getHeldMessageCount( const NetMessageRouter& router )
    {
        size_t count = 0;
        for ( const vector<NetMessageRouter::HeldMessage>& listHeld : test::ReflectedFieldRead::readReference<vector<vector<NetMessageRouter::HeldMessage>>>( router, kHeldField ) )
        {
            count += listHeld.size();
        }
        return static_cast<int32>( count );
    }
    /** @brief 처리기가 Malformed 를 반환해 세고 버린 메시지 수입니다. */
    static const DevCounter& getMalformedCount( const NetMessageRouter& router ) { return test::ReflectedFieldRead::readReference<DevCounter>( router, kMalformedField ); }
    /** @brief 다른 월드의 메시지라 처리기에 넘기지 않은 수입니다. */
    static const DevCounter& getOtherWorldCount( const NetMessageRouter& router ) { return test::ReflectedFieldRead::readReference<DevCounter>( router, kOtherWorldField ); }
    /** @brief 서버 수신 상한을 넘어 버린 비신뢰 메시지 수입니다. */
    static const DevCounter& getOverLimitCount( const NetMessageRouter& router ) { return test::ReflectedFieldRead::readReference<DevCounter>( router, kOverLimitField ); }
    /** @brief 보류했다가 시한 · 상한 · 월드 바뀜으로 전하지 못한 메시지 수입니다. */
    static const DevCounter& getDeliveryFailedCount( const NetMessageRouter& router ) { return test::ReflectedFieldRead::readReference<DevCounter>( router, kDeliveryFailedField ); }
};
using RouterAccess = NetMessageRouterTestAccess;

namespace
{
    struct NetMessageRouterTestInternal
    {
        /** @brief 게임 영역의 종류들입니다(영역 + n) — 게임 영역의 첫 값이 옮겨도 테스트가 따라간다. */
        static constexpr uint8 kGameType0 = NetMessageRange::kGame;
        static constexpr uint8 kGameType1 = NetMessageRange::kGame + 1;
        static constexpr uint8 kGameType2 = NetMessageRange::kGame + 2;
        static constexpr uint8 kGameType3 = NetMessageRange::kGame + 3;

        /** @brief 테스트용 처리기 — 맡은 영역에서 @p acceptedType 만 맡고(가변 정수 하나가 몸) 받은 수를 셉니다. 방향은 @p direction 이다. */
        class CountingHandler : public INetMessageHandler
        {
        public:
            static constexpr uint32 kDefaultMaxPerPoll = 1024;

            CountingHandler( uint8 rangeBase, uint8 acceptedType, uint32 wireVersion = kNoMessageTable, NetMessageDirection direction = NetMessageDirection::Both )
                : _wireVersion{ wireVersion }
                , _direction{ direction }
                , _maxPerPoll{ kDefaultMaxPerPoll }
                , _rangeBase{ rangeBase }
                , _acceptedType{ acceptedType }
                , _handledCount{ 0 }
                , _lastConnectionID{ -1 }
            {
            }

            uint8                   getMessageRangeBase() const override { return _rangeBase; }
            uint16                  getMessageTypeMask() const override { return static_cast<uint16>( 1u << ( _acceptedType - _rangeBase ) ); }
            NetMessageDirectionMask getMessageDirectionMask() const override
            {
                NetMessageDirectionMask mask{};
                mask._toServerMask = _direction != NetMessageDirection::ToClient ? getMessageTypeMask() : uint16{ 0 };
                mask._toClientMask = _direction != NetMessageDirection::ToServer ? getMessageTypeMask() : uint16{ 0 };
                return mask;
            }
            uint32 getMaxPerPoll( uint8 type ) const override { return type == _acceptedType ? _maxPerPoll : 0u; }
            uint32 getWireVersion() const override { return _wireVersion; }
            void   setMaxPerPoll( uint32 maxPerPoll ) { _maxPerPoll = maxPerPoll; }

            int32 getHandledCount() const { return _handledCount; }
            int32 getLastConnectionID() const { return _lastConnectionID; }

        protected:
            NetHandleResult handleNetMessage( const NetMessageContext& context, BitReader& body ) override
            {
                (void)body.readVarUint(); // 값은 쓰지 않는다 — 넘침은 바로 아래에서 본다
                if ( body.hasFailed() )
                    return NetHandleResult::Malformed;
                ++_handledCount;
                _lastConnectionID = context._connectionID;
                return NetHandleResult::Handled;
            }

        private:
            uint32              _wireVersion;
            NetMessageDirection _direction;
            uint32              _maxPerPoll;
            uint8               _rangeBase;
            uint8               _acceptedType;
            int32               _handledCount;
            int32               _lastConnectionID;
        };
        /** @brief `onPollFinished` 를 세는 처리기입니다. 알림을 받으면 @p _pRelease 가 가리키는 구독을 풉니다. */
        class PollFinishedHandler : public CountingHandler
        {
        public:
            sw::Subscription* _pRelease{ nullptr };
            int32             _pollFinishedCount{ 0 };

            using CountingHandler::CountingHandler;

            void onPollFinished() override
            {
                ++_pollFinishedCount;
                if ( _pRelease != nullptr )
                    _pRelease->reset();
            }
        };
        /** @brief 판 맞춤 한 번의 결과입니다. */
        struct RouterVersionRunResult
        {
            int32              _serverHandledCount{ 0 };
            NetConnectionState _clientState{ NetConnectionState::Disconnected };
        };

        /** @brief 서버 · 클라이언트에 같은 영역의 처리기를 판 @p serverVersion · @p clientVersion 으로 달고 양쪽 라우터를 돌립니다. */
        static void connectWithTableVersions( uint32 serverVersion, uint32 clientVersion, RouterVersionRunResult& outResult )
        {
            test::LoopbackCluster pair( 78u );
            NetTestUtil::addServerAndClient( pair, NetEndpointDesc{} );
            SW_REQUIRE_TRUE( pair.getServer().listen() );
            SW_REQUIRE_TRUE( pair.getClient( 0 ).connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
            pair.run( 0.3 );
            SW_REQUIRE_TRUE( pair.getClient( 0 ).getConnectionState( 0 ) == NetConnectionState::Connected );

            constexpr uint8        kRange = NetMessageRange::kFramework;
            CountingHandler        serverHandler{ kRange, static_cast<uint8>( kRange + 1 ), serverVersion };
            CountingHandler        clientHandler{ kRange, static_cast<uint8>( kRange + 2 ), clientVersion };
            NetMessageRouter       serverRouter;
            NetMessageRouter       clientRouter;
            const sw::Subscription serverSubscription = serverRouter.registerHandler( &serverHandler );
            const sw::Subscription clientSubscription = clientRouter.registerHandler( &clientHandler );
            for ( int32 round = 0; round < 10; ++round )
            {
                pair.run( 0.05 );
                (void)serverRouter.poll( pair.getServer() );
                (void)clientRouter.poll( pair.getClient( 0 ) );
            }
            // 판 맞춤이 끝난 뒤 클라이언트가 그 영역 메시지를 보낸다 — 판이 같으면 서버 처리기가 받는다.
            NetMessageWriter messageWriter;
            messageWriter.begin( static_cast<uint8>( kRange + 1 ) ).writeVarUint( 5u );
            (void)messageWriter.sendRaw( pair.getClient( 0 ), NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered ); // 끊겼으면 보내지 못한다 — 아래 상태가 본다
            for ( int32 round = 0; round < 6; ++round )
            {
                pair.run( 0.05 );
                (void)serverRouter.poll( pair.getServer() );
                (void)clientRouter.poll( pair.getClient( 0 ) );
            }
            outResult._serverHandledCount = serverHandler.getHandledCount();
            outResult._clientState        = pair.getClient( 0 ).getConnectionState( 0 );
        }
    };

    /** @brief 메시지 하나를 받고 받은 수를 셉니다. */
    struct BodyCountingHandler
    {
        using Message = NetNumberMessageDesc<struct BodyCountingMessage, 0, NetMessageDirection::Both, NetChannelType::ReliableOrdered>;

        int32 _receivedCount{ 0 };

        NetHandleResult receive( NetMessageKey<BodyCountingMessage>, const NetMessageContext& /*context*/, const NetNumberBody& /*body*/ )
        {
            ++_receivedCount;
            return NetHandleResult::Handled;
        }
    };

    using HeldTestTable = NetMessageTable<NetMessageRange::kGame, NetHeldMessageDesc<NetLimitedMessageDesc<NetNumberMessageDesc<struct HeldTestMessage, 0, NetMessageDirection::Both, NetChannelType::ReliableOrdered>, 1024>, 1000>>;

    /** @brief 열쇠가 준비됐을 때만 처리하는 보류 처리기입니다. 처리한 (열쇠, 값)을 순서대로 적습니다. */
    class HoldingHandler final : public NetTableHandler<HoldingHandler, HeldTestTable, NetMessageDirection::Both>
    {
    public:
        struct Entry
        {
            uint64 _key{ 0 };
            uint64 _number{ 0 };
        };

        vector<uint64> _listReadyKey{};
        vector<Entry>  _listHandled{};
        vector<uint64> _listFailedKey{};

        uint64 getHoldKey( NetMessageKey<HeldTestMessage>, const NetNumberBody& body ) const { return body._key; }

        NetHandleResult receive( NetMessageKey<HeldTestMessage>, const NetMessageContext& /*context*/, const NetNumberBody& body )
        {
            for ( const uint64 ready : _listReadyKey )
            {
                if ( ready != body._key )
                    continue;
                _listHandled.push_back( Entry{ body._key, body._number } );
                return NetHandleResult::Handled;
            }
            return NetHandleResult::NotReady;
        }

        void onMessageDeliveryFailed( int32 connectionID, uint8 type, uint64 key, NetDeliveryFailure reason ) override
        {
            (void)connectionID;
            (void)type;
            (void)reason;
            _listFailedKey.push_back( key );
        }
    };

    /** @brief 테스트가 정하는 시계입니다 — 보류 시한이 실행 속도와 무관하다. */
    struct HoldTestClock
    {
        static MonotonicNanoseconds& getNow()
        {
            static MonotonicNanoseconds s_now{}; // NOLINT(sw-mutable-static): 시계 함수 포인터가 읽는 테스트 값이다
            return s_now;
        }
        static MonotonicNanoseconds readNow() { return getNow(); }
    };

    /** @brief 서버 · 클라이언트 라우터 짝입니다. */
    struct HoldTestFixture
    {
        test::LoopbackCluster _pair{ 83u };
        NetMessageRouter      _serverRouter{};
        NetMessageRouter      _clientRouter{};

        HoldTestFixture()
        {
            HoldTestClock::getNow() = MonotonicNanoseconds{};
            NetTestUtil::addServerAndClient( _pair, NetEndpointDesc{} );
            SW_REQUIRE_TRUE( _pair.getServer().listen() );
            SW_REQUIRE_TRUE( _pair.getClient( 0 ).connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
            _serverRouter.setClock( &HoldTestClock::readNow );
            _clientRouter.setClock( &HoldTestClock::readNow );
            pollAll();
        }

        void pollAll()
        {
            for ( int32 round = 0; round < 12; ++round )
            {
                _pair.run( 0.05 );
                (void)_serverRouter.poll( _pair.getServer() );
                (void)_clientRouter.poll( _pair.getClient( 0 ) );
            }
        }

        void send( uint64 key, uint64 number )
        {
            NetMessageWriter writer;
            SW_REQUIRE_TRUE( ( writer.writeMessage<HeldTestTable, HeldTestMessage>( NetNumberBody{ number, key } ) ) );
            SW_REQUIRE_TRUE( writer.send( _pair.getServer(), NetSendTarget::connection( 0 ) ) );
        }
    };

    /** @brief 준비된 뒤 받는 첫 메시지에서 세션을 닫는 보류 처리기입니다(메시지를 받다가 방을 떠나는 게임 코드의 모양). */
    class SessionClosingHandler final : public NetTableHandler<SessionClosingHandler, HeldTestTable, NetMessageDirection::Both>
    {
    public:
        NetMessageRouter* _pRouter{ nullptr };
        int32             _receivedCount{ 0 };
        bool              _bReady{ false };

        uint64 getHoldKey( NetMessageKey<HeldTestMessage>, const NetNumberBody& body ) const { return body._key; }

        NetHandleResult receive( NetMessageKey<HeldTestMessage>, const NetMessageContext& /*context*/, const NetNumberBody& /*body*/ )
        {
            if ( _bReady == false )
                return NetHandleResult::NotReady;
            ++_receivedCount;
            _pRouter->closeSession();
            return NetHandleResult::Handled;
        }
    };

    /** @brief 월드 범위 표를 받는 처리기입니다 — 받은 값을 순서대로 적습니다. */
    struct WorldTestMessage
    {
        using Table = NetWorldMessageTable<NetMessageRange::kGame,
                                           NetLimitedMessageDesc<NetNumberMessageDesc<struct WorldTestOrderMessage, 0, NetMessageDirection::Both, NetChannelType::ReliableOrdered>, 1024>,
                                           NetLimitedMessageDesc<NetNumberMessageDesc<struct WorldTestPoseMessage, 1, NetMessageDirection::Both, NetChannelType::Unreliable>, 1024>>;
    };

    class WorldTestHandler final : public NetTableHandler<WorldTestHandler, WorldTestMessage::Table, NetMessageDirection::Both>
    {
    public:
        vector<uint64> _listNumber{};
        vector<int32>  _listEntered{};
        vector<int32>  _listLeft{};
        uint32         _openedCount{ 0 };

        void            onPeerEnteredWorld( int32 connectionID ) override { _listEntered.push_back( connectionID ); }
        void            onPeerLeftWorld( int32 connectionID ) override { _listLeft.push_back( connectionID ); }
        void            onWorldOpened( uint32 ) override { ++_openedCount; }
        NetHandleResult receive( NetMessageKey<WorldTestOrderMessage>, const NetMessageContext& /*context*/, const NetNumberBody& body )
        {
            _listNumber.push_back( body._number );
            return NetHandleResult::Handled;
        }
        NetHandleResult receive( NetMessageKey<WorldTestPoseMessage>, const NetMessageContext& context, const NetNumberBody& body )
        {
            return receive( NetMessageKey<WorldTestOrderMessage>{}, context, body );
        }
    };

    struct WorldTestUtil
    {
        static constexpr uint64 kFirstScene  = 11;
        static constexpr uint64 kSecondScene = 22;

        /** @brief 같은 월드의 상대 모두에게 보내고 보낸 수를 돌려줍니다. */
        template <typename TKey>
        static int32 send( INetPeers& peers, uint64 number )
        {
            NetMessageWriter writer;
            return writer.writeMessage<WorldTestMessage::Table, TKey>( NetNumberBody{ number } ) ? writer.send( peers, NetSendTarget::peers() ) : 0;
        }
    };
} // namespace

SW_TEST_CASE( NetMessageRouterTest, MessageRouterDispatchesByRangeAndKeepsUnhandled )
{
    test::LoopbackCluster pair( 77u );
    NetTestUtil::addServerAndClient( pair, NetEndpointDesc{} );
    SW_REQUIRE_TRUE( pair.getServer().listen() );
    SW_REQUIRE_TRUE( pair.getClient( 0 ).connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
    pair.run( 0.3 );
    SW_REQUIRE_TRUE( pair.getClient( 0 ).getConnectionState( 0 ) == NetConnectionState::Connected );

    // 한 영역에 처리기 둘 — 등록 순서대로 묻고 처음 받아들인 쪽에서 멈춘다.
    NetMessageRouterTestInternal::CountingHandler lockstep( NetMessageRange::kFramework + NetMessageRange::kSize, 0x21 );
    NetMessageRouterTestInternal::CountingHandler gameFirst( NetMessageRange::kGame, NetMessageRouterTestInternal::kGameType1 );
    NetMessageRouterTestInternal::CountingHandler gameSecond( NetMessageRange::kGame, NetMessageRouterTestInternal::kGameType2 );
    NetMessageRouter                              router;
    const sw::Subscription                        lockstepSubscription   = router.registerHandler( &lockstep );
    sw::Subscription                              gameFirstSubscription  = router.registerHandler( &gameFirst );
    const sw::Subscription                        gameSecondSubscription = router.registerHandler( &gameSecond );
    SW_REQUIRE_TRUE( lockstepSubscription.isActive() );
    SW_REQUIRE_TRUE( gameFirstSubscription.isActive() );
    SW_REQUIRE_TRUE( gameSecondSubscription.isActive() );

    NetMessageWriter messageWriter;
    const uint8      arrType[] = { 0x21, NetMessageRouterTestInternal::kGameType1, NetMessageRouterTestInternal::kGameType2, NetMessageRouterTestInternal::kGameType2, NetMessageRouterTestInternal::kGameType3, 0x51, 0x22 };
    for ( const uint8 type : arrType )
    {
        messageWriter.begin( type ).writeVarUint( type );
        SW_REQUIRE_TRUE( messageWriter.sendRaw( pair.getClient( 0 ), NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered ) );
    }
    pair.run( 0.2 );
    vector<NetReceivedMessage> listUnhandled;
    SW_EXPECT_EQUAL( 7, router.poll( pair.getServer(), &listUnhandled ) );
    SW_EXPECT_EQUAL( 1, lockstep.getHandledCount() );
    SW_EXPECT_EQUAL( 1, gameFirst.getHandledCount() );
    SW_EXPECT_EQUAL( 2, gameSecond.getHandledCount() );
    SW_EXPECT_EQUAL( 0, gameSecond.getLastConnectionID() );
    // 거절(게임 영역 + 3 · 0x22)과 처리기 없는 영역(0x51)은 받은 순서대로 남는다.
    SW_REQUIRE_EQUAL( 3, static_cast<int32>( listUnhandled.size() ) );
    SW_EXPECT_EQUAL( static_cast<int32>( NetMessageRouterTestInternal::kGameType3 ), static_cast<int32>( listUnhandled[0]._buffer.data()[0] ) );
    SW_EXPECT_EQUAL( 0x51, static_cast<int32>( listUnhandled[1]._buffer.data()[0] ) );
    SW_EXPECT_EQUAL( 0x22, static_cast<int32>( listUnhandled[2]._buffer.data()[0] ) );
    SW_EXPECT_EQUAL( 0, listUnhandled[0]._connectionID );

    // 종류별 셈은 처리기가 없는 메시지까지 센다(`net.stats` 의 비중). 게임 영역 + 2 는 두 번(종류 1 바이트 + varint 2 바이트씩)이라 바이트가 가장 크다.
    SW_EXPECT_EQUAL( router.getTypeStats().get( NetMessageRouterTestInternal::kGameType2 )._messageCount, uint64{ 2 } );
    SW_EXPECT_EQUAL( router.getTypeStats().get( NetMessageRouterTestInternal::kGameType2 )._byteCount, uint64{ 6 } );
    SW_EXPECT_EQUAL( router.getTypeStats().get( 0x51 )._messageCount, uint64{ 1 } );
    SW_EXPECT_EQUAL( router.getTypeStats().get( NetMessageRouterTestInternal::kGameType0 )._messageCount, uint64{ 0 } );
    // 보낸 쪽(클라이언트 호스트)은 큐에 넣은 메시지를 같은 표로 센다 — 받은 쪽 셈과 같아야 한다(신뢰 채널, 잃은 것 없음).
    NetMessageTypeStatsTable sentStats;
    pair.getClient( 0 ).addSentTypeStats( sentStats );
    SW_EXPECT_EQUAL( sentStats.get( NetMessageRouterTestInternal::kGameType2 )._messageCount, uint64{ 2 } );
    SW_EXPECT_EQUAL( sentStats.get( NetMessageRouterTestInternal::kGameType2 )._byteCount, uint64{ 6 } );
    NetStatsReport report;
    report.populateTypes( router.getTypeStats(), sentStats );
    SW_REQUIRE_EQUAL( 6, static_cast<int32>( report._listTypeEntry.size() ) );
    SW_EXPECT_EQUAL( static_cast<int32>( NetMessageRouterTestInternal::kGameType2 ), static_cast<int32>( report._listTypeEntry[0]._type ) );
    SW_EXPECT_EQUAL( report._listTypeEntry[0]._messageCount, uint64{ 2 } );
    SW_REQUIRE_EQUAL( 6, static_cast<int32>( report._listSentTypeEntry.size() ) );
    SW_EXPECT_EQUAL( static_cast<int32>( NetMessageRouterTestInternal::kGameType2 ), static_cast<int32>( report._listSentTypeEntry[0]._type ) );
    // 보고 줄은 두 방향을 다 실어 되읽힌다.
    NetStatsReport parsed;
    SW_REQUIRE_TRUE( NetStatsReport::tryParseLine( report.makeLine(), parsed ) );
    SW_EXPECT_EQUAL( 6, static_cast<int32>( parsed._listSentTypeEntry.size() ) );
    SW_EXPECT_EQUAL( parsed._listSentTypeEntry[0]._byteCount, uint64{ 6 } );

    // 뺀 처리기는 더 묻지 않는다. 빈 메시지는 누구에게도 가지 않는다.
    gameFirstSubscription.reset();
    messageWriter.begin( NetMessageRouterTestInternal::kGameType1 ).writeVarUint( 1u );
    SW_EXPECT_TRUE( NetHandleResult::NotMine == router.dispatch( NetPeerRole::Server, NetMessageContext{}, NetMessageWriterTestAccess::getBytes( messageWriter ).data(), messageWriter.getByteCount() ) );
    SW_EXPECT_TRUE( NetHandleResult::NotMine == router.dispatch( NetPeerRole::Server, NetMessageContext{}, nullptr, 0 ) );
    SW_EXPECT_EQUAL( 1, gameFirst.getHandledCount() );
}

/**
 * @brief [NetMessageRouterTest] 이미 맡은 종류를 맡으려는 처리기는 통째로 받지 않는다 — 메시지는 먼저 단 처리기가 받고, 겹치지 않는 처리기는 그대로 단다
 */
SW_TEST_CASE( NetMessageRouterTest, MessageRouterRefusesAHandlerThatOverlapsAClaimedType )
{
    NetMessageRouterTestInternal::CountingHandler first{ NetMessageRange::kGame, NetMessageRouterTestInternal::kGameType1 };
    NetMessageRouterTestInternal::CountingHandler overlapping( NetMessageRange::kGame, NetMessageRouterTestInternal::kGameType1 );
    NetMessageRouterTestInternal::CountingHandler disjoint( NetMessageRange::kGame, NetMessageRouterTestInternal::kGameType2 );
    NetMessageRouter                              router;
    SW_EXPECT_LOG( "Net.RouterTypeClaimed" ); // 겹치는 처리기 · 같은 처리기를 다시 단 것은 오류와 함께 거절한다
    SW_EXPECT_LOG( "Net.RouterNullHandler" ); // 빈 처리기도
    sw::Subscription firstSubscription = router.registerHandler( &first );
    SW_EXPECT_TRUE( firstSubscription.isActive() );
    SW_EXPECT_FALSE( router.registerHandler( &overlapping ).isActive() );
    const sw::Subscription disjointSubscription = router.registerHandler( &disjoint );
    SW_EXPECT_TRUE( disjointSubscription.isActive() );
    // 같은 처리기를 다시 달면 받지 않는다 — 두 구독이 한 등록을 나눠 가지면 먼저 풀린 쪽이 다른 쪽의 처리기를 뺀다
    SW_EXPECT_FALSE( router.registerHandler( &first ).isActive() );
    SW_EXPECT_FALSE( router.registerHandler( nullptr ).isActive() );

    const uint8 arrMessage[] = { NetMessageRouterTestInternal::kGameType1, 0x01 };
    SW_EXPECT_TRUE( NetHandleResult::Handled == router.dispatch( NetPeerRole::Server, NetMessageContext{ nullptr, 0, 1 }, arrMessage, static_cast<int32>( sizeof( arrMessage ) ) ) );
    SW_EXPECT_EQUAL( 1, first.getHandledCount() );
    SW_EXPECT_EQUAL( 0, overlapping.getHandledCount() );

    // 거절된 처리기는 목록에 없다 — 먼저 단 처리기의 구독을 풀면 비로소 단다
    firstSubscription.reset();
    const sw::Subscription overlappingSubscription = router.registerHandler( &overlapping );
    SW_EXPECT_TRUE( overlappingSubscription.isActive() );
}

/**
 * @brief [NetMessageRouterTest] 라우터가 먼저 사라지면 처리기 구독은 무효가 되고, 구독의 소멸은 사라진 라우터를 부르지 않는다
 */
SW_TEST_CASE( NetMessageRouterTest, MessageRouterDestroyedFirstInvalidatesTheSubscription )
{
    NetMessageRouterTestInternal::CountingHandler handler( NetMessageRange::kGame, NetMessageRouterTestInternal::kGameType1 );
    sw::Subscription                              subscription;
    {
        NetMessageRouter router;
        subscription = router.registerHandler( &handler );
        SW_EXPECT_TRUE( subscription.isActive() );
    }
    SW_EXPECT_FALSE( subscription.isActive() );
    subscription.reset();
}

/**
 * @brief [NetMessageRouterTest] 세션이 닫히면 구독이 무효가 되고 번호가 오른다 — 다음 세션의 처리기가 같은 종류를 맡을 수 있고, 닫힌 세션의 구독을 놓아도 새 등록은 남는다
 */
SW_TEST_CASE( NetMessageRouterTest, ClosingTheSessionInvalidatesSubscriptions )
{
    NetMessageRouter                              router;
    NetMessageRouterTestInternal::CountingHandler first( NetMessageRange::kGame, NetMessageRouterTestInternal::kGameType1 );
    NetMessageRouterTestInternal::CountingHandler second( NetMessageRange::kGame, NetMessageRouterTestInternal::kGameType1 );
    SW_EXPECT_LOG( "Net.RouterTypeClaimed" );
    sw::Subscription firstSubscription = router.registerHandler( &first );
    SW_REQUIRE_TRUE( firstSubscription.isActive() );
    const uint32 serial = router.getSessionSerial();

    router.closeSession();
    SW_EXPECT_FALSE( firstSubscription.isActive() );
    SW_EXPECT_NOT_EQUAL( serial, router.getSessionSerial() );

    const sw::Subscription secondSubscription = router.registerHandler( &second );
    SW_EXPECT_TRUE( secondSubscription.isActive() );
    firstSubscription.reset();
    SW_EXPECT_TRUE( secondSubscription.isActive() );
    SW_EXPECT_FALSE( router.registerHandler( &first ).isActive() ); // 새 세션의 등록이 남아 있다 — 같은 종류는 거절된다
}

/**
 * @brief [NetMessageRouterTest] 맡은 종류인데 몸이 깨진 메시지는 라우터가 세고 버린다 — 다른 처리기 · "처리기 없음" 목록으로 가지 않는다
 * @details `bool` 하나가 "내 것 아님" 과 "깨짐" 을 함께 뜻하던 때는 깨진 메시지가 다음 처리기로 넘어가 결국 처리기 없는 메시지 목록에 섞였다.
 */
SW_TEST_CASE( NetMessageRouterTest, MalformedMessageIsCountedNotForwarded )
{
    test::LoopbackCluster pair( 77u );
    NetTestUtil::addServerAndClient( pair, NetEndpointDesc{} );
    SW_REQUIRE_TRUE( pair.getServer().listen() );
    SW_REQUIRE_TRUE( pair.getClient( 0 ).connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
    pair.run( 0.3 );
    NetMessageRouterTestInternal::CountingHandler handler( NetMessageRange::kGame, NetMessageRouterTestInternal::kGameType1 );
    NetMessageRouter                              router;
    const sw::Subscription                        subscription = router.registerHandler( &handler );
    NetMessageWriter                              messageWriter;
    (void)messageWriter.begin( NetMessageRouterTestInternal::kGameType1 ); // 몸(가변 정수)이 없다
    SW_REQUIRE_TRUE( messageWriter.sendRaw( pair.getClient( 0 ), NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered ) );
    messageWriter.begin( NetMessageRouterTestInternal::kGameType1 ).writeVarUint( 5u );
    SW_REQUIRE_TRUE( messageWriter.sendRaw( pair.getClient( 0 ), NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered ) );
    pair.run( 0.2 );
    vector<NetReceivedMessage> listUnhandled;
    SW_EXPECT_EQUAL( 2, router.poll( pair.getServer(), &listUnhandled ) );
    SW_EXPECT_EQUAL( 1, handler.getHandledCount() );
    SW_EXPECT_EQUAL( uint64{ 1 }, RouterAccess::getMalformedCount( router ).get() );
    SW_EXPECT_TRUE( listUnhandled.empty() );
}

/**
 * @brief [NetMessageRouterTest] 라우터는 연결 사건을 메시지보다 먼저 모든 처리기에 알린다 — 연결 · 끊김이 한 번의 꺼내기 안에서 메시지와 순서를 지킨다
 */
SW_TEST_CASE( NetMessageRouterTest, RouterTellsHandlersAboutConnectionsBeforeTheirMessages )
{
    class ConnectionTracker final : public INetMessageHandler
    {
    public:
        uint8                   getMessageRangeBase() const override { return NetMessageRange::kGame; }
        uint32                  getWireVersion() const override { return kNoMessageTable; }
        NetMessageDirectionMask getMessageDirectionMask() const override { return NetMessageDirectionMask{ 0xFFFFu, 0xFFFFu }; } // 맡는 종류(기본 0xFFFF) 모두 양쪽
        uint32                  getMaxPerPoll( uint8 ) const override { return 64u; }
        void                    onConnectionOpened( int32 connectionID ) override
        {
            (void)connectionID;
            _bOpen = true;
            _log.push_back( 'O' );
        }
        void onConnectionClosed( int32 connectionID, NetDisconnectReason reason ) override
        {
            (void)reason;
            (void)connectionID;
            _bOpen = false;
            _log.push_back( 'C' );
        }

        string _log;
        bool   _bOpen{ false }; ///< NOLINT(sw-bool-flag): 생성자 없는 테스트 처리기의 칸이다(비트필드는 기본값을 둘 수 없다)

    protected:
        NetHandleResult handleNetMessage( const NetMessageContext& context, BitReader& body ) override
        {
            (void)context;
            (void)body;
            _log.push_back( _bOpen ? 'M' : 'x' );
            return NetHandleResult::Handled;
        }
    };

    test::LoopbackCluster pair( 77u );
    NetTestUtil::addServerAndClient( pair, NetEndpointDesc{} );
    SW_REQUIRE_TRUE( pair.getServer().listen() );
    SW_REQUIRE_TRUE( pair.getClient( 0 ).connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
    ConnectionTracker      tracker;
    NetMessageRouter       router;
    const sw::Subscription subscription = router.registerHandler( &tracker );
    pair.run( 0.3 );
    NetMessageWriter messageWriter;
    messageWriter.begin( NetMessageRouterTestInternal::kGameType0 ).writeVarUint( 1u );
    SW_REQUIRE_TRUE( messageWriter.sendRaw( pair.getClient( 0 ), NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered ) );
    pair.run( 0.2 );
    (void)router.poll( pair.getServer() );
    pair.getClient( 0 ).disconnect( 0, NetLinger::none() );
    pair.run( 0.2 );
    (void)router.poll( pair.getServer() );
    SW_EXPECT_TRUE( tracker._log == "OMC" );
}

/**
 * @brief [NetMessageRouterTest] 상대 모두에게 보내기 — 클라이언트는 서버에게만, 서버는 모두에게. 서버가 받은 것을 중계하면 보낸 쪽 말고 모두가 받는다(받은 채널 그대로)
 */
SW_TEST_CASE( NetMessageRouterTest, SendToPeersAndRelayReachEveryOtherPeer )
{
    LoopbackNetwork network;
    NetEndpoint     server;
    NetEndpoint     arrClient[2];
    SW_REQUIRE_TRUE( server.initialize( network.createEndpoint( 4000 ), NetEndpointDesc{} ) );
    SW_REQUIRE_TRUE( server.listen() );
    for ( int32 index = 0; index < 2; ++index )
    {
        SW_REQUIRE_TRUE( arrClient[index].initialize( network.createEndpoint( static_cast<uint16>( 6000 + index ) ), NetEndpointDesc{} ) );
        SW_REQUIRE_TRUE( arrClient[index].connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
    }
    MonotonicNanoseconds time   = MonotonicNanoseconds{};
    const auto           runAll = [&]( float64 seconds )
    {
        for ( int32 frameIndex = 0; static_cast<float64>( frameIndex ) / 60.0 < seconds; ++frameIndex )
        {
            time += Duration::fromSeconds( 1 ) / 60;
            server.update( time );
            for ( NetEndpoint& client : arrClient )
            {
                client.update( time );
            }
        }
    };
    runAll( 0.5 );
    SW_REQUIRE_EQUAL( 2, server.getConnectedCount() );

    // 클라이언트 0 → 서버만.
    NetMessageWriter writer;
    writer.begin( NetMessageRange::kGame ).writeVarUint( 7u );
    SW_EXPECT_EQUAL( 1, writer.sendRaw( arrClient[0], NetSendTarget::peers(), NetChannelType::Unreliable ) );
    runAll( 0.2 );
    int32          connectionID = -1;
    NetChannelType channel      = NetChannelType::ReliableOrdered;
    SecretBuffer   buffer;
    SW_REQUIRE_TRUE( server.receiveMessage( connectionID, channel, buffer ) );
    SW_EXPECT_TRUE( channel == NetChannelType::Unreliable );

    // 서버의 중계 — 보낸 클라이언트 0 말고 1 만, 같은 채널로.
    NetMessageContext context;
    context._pMessage     = buffer.data();
    context._messageSize  = static_cast<int32>( buffer.size() );
    context._connectionID = connectionID;
    context._channel      = channel;
    context._type         = buffer.data()[0];
    SW_EXPECT_EQUAL( 1, NetMessageRouter::relayToOtherPeers( server, context ) );
    SW_EXPECT_EQUAL( 0, NetMessageRouter::relayToOtherPeers( arrClient[0], context ) ); // 클라이언트는 중계하지 않는다
    runAll( 0.2 );
    SW_EXPECT_FALSE( arrClient[0].receiveMessage( connectionID, channel, buffer ) );
    SW_REQUIRE_TRUE( arrClient[1].receiveMessage( connectionID, channel, buffer ) );
    SW_EXPECT_TRUE( channel == NetChannelType::Unreliable );

    // 서버 → 모두.
    writer.begin( NetMessageRange::kGame ).writeVarUint( 9u );
    SW_EXPECT_EQUAL( 2, writer.sendRaw( server, NetSendTarget::peers(), NetChannelType::ReliableOrdered ) );
    runAll( 0.2 );
    for ( NetEndpoint& client : arrClient )
    {
        SW_EXPECT_TRUE( client.receiveMessage( connectionID, channel, buffer ) );
    }
}

/**
 * @brief [NetMessageRouterTest] 같은 영역의 메시지 표 판이 다른 두 빌드는 처리기를 단 뒤 라우터가 연결을 끊는다 — 게임이 판을 손으로 섞지 않아도 빠지지 않는다. 판이 같으면 붙어 있고 메시지가 간다
 */
SW_TEST_CASE( NetMessageRouterTest, DifferentMessageTableVersionsDisconnect )
{
    NetMessageRouterTestInternal::RouterVersionRunResult same;
    NetMessageRouterTestInternal::connectWithTableVersions( 101u, 101u, same );
    SW_EXPECT_TRUE( same._clientState == NetConnectionState::Connected );
    SW_EXPECT_EQUAL( 1, same._serverHandledCount );

    SW_EXPECT_LOG( "Net.MessageTableVersionMismatch" );
    NetMessageRouterTestInternal::RouterVersionRunResult different;
    NetMessageRouterTestInternal::connectWithTableVersions( 101u, 202u, different );
    SW_EXPECT_TRUE( different._clientState != NetConnectionState::Connected );
    SW_EXPECT_EQUAL( 0, different._serverHandledCount );
}

/**
 * @brief [NetMessageRouterTest] 한 영역은 표 하나다 — 판이 다른 처리기 둘을 한 영역에 달 수 없고, 라우터의 판 알림 종류는 처리기가 맡지 못한다
 */
SW_TEST_CASE( NetMessageRouterTest, OneRangeHasOneTableVersionAndTheRouterTypeIsReserved )
{
    NetMessageRouter                              router;
    NetMessageRouterTestInternal::CountingHandler first{ NetMessageRange::kGame, NetMessageRouterTestInternal::kGameType1, 7u };
    NetMessageRouterTestInternal::CountingHandler sameTable{ NetMessageRange::kGame, NetMessageRouterTestInternal::kGameType2, 7u };
    NetMessageRouterTestInternal::CountingHandler otherTable{ NetMessageRange::kGame, NetMessageRouterTestInternal::kGameType3, 8u };
    NetMessageRouterTestInternal::CountingHandler routerType{ NetMessageRange::kEngine, NetMessageRange::kRouterWireVersionType, 9u };
    const sw::Subscription                        firstSubscription = router.registerHandler( &first );
    const sw::Subscription                        sameSubscription  = router.registerHandler( &sameTable );
    SW_EXPECT_TRUE( firstSubscription.isActive() && sameSubscription.isActive() );
    SW_EXPECT_LOG( "Net.RouterTableVersionConflict" );
    SW_EXPECT_FALSE( router.registerHandler( &otherTable ).isActive() );
    SW_EXPECT_LOG( "Net.RouterTypeReserved" );
    SW_EXPECT_FALSE( router.registerHandler( &routerType ).isActive() );
    NetMessageRouterTestInternal::CountingHandler worldType{ NetMessageRange::kEngine, NetMessageRange::kRouterWorldType, 9u };
    SW_EXPECT_LOG( "Net.RouterTypeReserved" );
    SW_EXPECT_FALSE( router.registerHandler( &worldType ).isActive() );
}

/**
 * @brief [NetMessageRouterTest] 서버의 월드 세대가 연결된 클라이언트와 뒤에 붙은 클라이언트에 닿고, 세션이 닫히면 0 이 된다
 */
SW_TEST_CASE( NetMessageRouterTest, WorldGenerationReachesEveryClient )
{
    test::LoopbackCluster pair( 81u );
    NetTestUtil::addServerAndClient( pair, NetEndpointDesc{} );
    NetMessageRouter serverRouter;
    NetMessageRouter clientRouter;
    SW_REQUIRE_TRUE( pair.getServer().listen() );
    serverRouter.openWorld( pair.getServer(), 0 ); // 아직 아무도 없다 — 붙을 때 받는다
    clientRouter.setLocalScene( pair.getClient( 0 ), 0 );
    SW_REQUIRE_TRUE( pair.getClient( 0 ).connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
    const auto pollAll = [&]()
    {
        for ( int32 round = 0; round < 10; ++round )
        {
            pair.run( 0.05 );
            (void)serverRouter.poll( pair.getServer() );
            (void)clientRouter.poll( pair.getClient( 0 ) );
        }
    };
    pollAll();
    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( serverRouter.getWorldGeneration() ) );
    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( clientRouter.getWorldGeneration() ) );
    serverRouter.openWorld( pair.getServer(), 0 );
    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( clientRouter.getWorldGeneration() ) ); // 닿기 전이다
    pollAll();
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( clientRouter.getWorldGeneration() ) );

    // 세대는 서버가 정한다 — 클라이언트가 보내면 끊는다.
    NetMessageWriter messageWriter;
    messageWriter.begin( NetMessageRange::kRouterWorldType ).writeBits( 77u, 8 );
    SW_REQUIRE_TRUE( messageWriter.sendRaw( pair.getClient( 0 ), NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered ) );
    SW_EXPECT_LOG( "Net.RouterWrongDirection" );
    pollAll();
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( serverRouter.getWorldGeneration() ) );
    SW_EXPECT_TRUE( pair.getClient( 0 ).getConnectionState( 0 ) != NetConnectionState::Connected );
    clientRouter.closeSession();
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( clientRouter.getWorldGeneration() ) );
}

/**
 * @brief [NetMessageRouterTest] 표가 줄에서 처리기의 받는 마스크와 방향 마스크를 낸다 — 서버 쪽은 `ToServer` · `Both`, 클라이언트 쪽은 `ToClient` · `Both`, 처리기를 적은 줄은 그 처리기만
 */
SW_TEST_CASE( NetMessageRouterTest, TableBuildsMasksFromMessageRows )
{
    struct FirstHandler;
    struct SecondHandler;
    using Table = NetMessageTable<NetMessageRange::kGame,
                                  NetLimitedMessageDesc<NetNumberMessageDesc<struct UpMessage, 0, NetMessageDirection::ToServer, NetChannelType::ReliableOrdered>, 8>,
                                  NetNumberMessageDesc<struct DownMessage, 1, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered>,
                                  NetLimitedMessageDesc<NetNumberMessageDesc<struct BothMessage, 2, NetMessageDirection::Both, NetChannelType::ReliableOrdered>, 8>,
                                  NetHandledMessageDesc<NetNumberMessageDesc<struct SecondDownMessage, 3, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered>, SecondHandler>,
                                  NetHandledMessageDesc<NetNumberMessageDesc<struct UnhandledMessage, 4, NetMessageDirection::Both, NetChannelType::ReliableOrdered>, void>>;
    static_assert( Table::makeReceivedMask<FirstHandler>( NetMessageDirection::ToServer ) == 0x5u, "the server receives ToServer and Both" );
    static_assert( Table::makeReceivedMask<FirstHandler>( NetMessageDirection::ToClient ) == 0x6u, "the client receives ToClient and Both" );
    static_assert( Table::makeReceivedMask<FirstHandler>( NetMessageDirection::Both ) == 0x7u, "a row with a handler is not received by another handler" );
    static_assert( Table::makeReceivedMask<SecondHandler>( NetMessageDirection::Both ) == 0xFu, "a row with a handler is received by that handler" );
    static_assert( Table::getTypeOf<SecondDownMessage>() == NetMessageRange::kGame + 3 && Table::makeMask<UpMessage, BothMessage>() == 0x5u, "a key names its row" );
    constexpr NetMessageDirectionMask kMask = Table::makeDirectionMask( 0x7u );
    static_assert( kMask._toServerMask == 0x5u, "ToServer and Both travel to the server" );
    static_assert( kMask._toClientMask == 0x6u, "ToClient and Both travel to the client" );
    static_assert( Table::makeDirectionMask( 0x2u ).getDeclaredMask() == 0x2u, "a subset declares only its own types" );
    SW_EXPECT_EQUAL( 0x5, static_cast<int32>( kMask._toServerMask ) );
}

/**
 * @brief [NetMessageRouterTest] 방향을 적지 않은 종류를 맡으려는 처리기는 등록을 받지 않는다(폴백 없음)
 */
SW_TEST_CASE( NetMessageRouterTest, HandlerWithoutDirectionIsRefused )
{
    class MissingDirectionHandler final : public INetMessageHandler
    {
    public:
        uint8                   getMessageRangeBase() const override { return NetMessageRange::kGame; }
        uint16                  getMessageTypeMask() const override { return 0x3u; }
        NetMessageDirectionMask getMessageDirectionMask() const override { return NetMessageDirectionMask{ 0x1u, 0x0u }; } // 종류 + 1 의 방향이 없다
        uint32                  getWireVersion() const override { return kNoMessageTable; }

    protected:
        NetHandleResult handleNetMessage( const NetMessageContext& context, BitReader& body ) override
        {
            (void)context;
            (void)body;
            return NetHandleResult::Handled;
        }
    };

    MissingDirectionHandler handler;
    NetMessageRouter        router;
    SW_EXPECT_LOG( "Net.RouterTypeWithoutDirection" );
    SW_EXPECT_FALSE( router.registerHandler( &handler ).isActive() );
}

/**
 * @brief [NetMessageRouterTest] 서버로 갈 수 있는 종류에 수신 상한이 없는 처리기는 등록을 받지 않고, 연결 번호가 없는 메시지는 처리기에 닿지 않는다
 */
SW_TEST_CASE( NetMessageRouterTest, ServerTypeWithoutLimitIsRefused )
{
    NetMessageRouterTestInternal::CountingHandler up{ NetMessageRange::kGame, NetMessageRouterTestInternal::kGameType1, INetMessageHandler::kNoMessageTable, NetMessageDirection::ToServer };
    NetMessageRouterTestInternal::CountingHandler down{ NetMessageRange::kGame, NetMessageRouterTestInternal::kGameType2, INetMessageHandler::kNoMessageTable, NetMessageDirection::ToClient };
    up.setMaxPerPoll( 0 );
    down.setMaxPerPoll( 0 );
    NetMessageRouter router;
    SW_EXPECT_LOG( "Net.RouterTypeWithoutLimit" );
    SW_EXPECT_FALSE( router.registerHandler( &up ).isActive() );
    const Subscription downSubscription = router.registerHandler( &down ); // 서버로 가지 않는 종류는 상한이 없다
    SW_EXPECT_TRUE( downSubscription.isActive() );
    const uint8 arrDown[] = { NetMessageRouterTestInternal::kGameType2, 0x01 };
    SW_EXPECT_TRUE( NetHandleResult::Malformed == router.dispatch( NetPeerRole::Client, NetMessageContext{}, arrDown, static_cast<int32>( sizeof( arrDown ) ) ) );
    SW_EXPECT_TRUE( NetHandleResult::Malformed == down.handleMessage( -1, arrDown, static_cast<int32>( sizeof( arrDown ) ) ) );
    SW_EXPECT_EQUAL( 0, down.getHandledCount() );
}

/**
 * @brief [NetMessageRouterTest] 한 연결이 `poll` 한 번에 상한보다 많이 보내면 비신뢰는 남는 것을 버리고 세며, 신뢰는 연결을 끊는다. 다음 `poll` 은 처음부터 센다
 */
SW_TEST_CASE( NetMessageRouterTest, RequestsOverTheLimitAreDroppedOrDisconnect )
{
    constexpr uint32      kLimit = 3;
    test::LoopbackCluster pair( 83u );
    NetTestUtil::addServerAndClient( pair, NetEndpointDesc{} );
    SW_REQUIRE_TRUE( pair.getServer().listen() );
    SW_REQUIRE_TRUE( pair.getClient( 0 ).connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
    pair.run( 0.3 );
    SW_REQUIRE_TRUE( pair.getClient( 0 ).getConnectionState( 0 ) == NetConnectionState::Connected );
    NetMessageRouterTestInternal::CountingHandler up{ NetMessageRange::kGame, NetMessageRouterTestInternal::kGameType1, INetMessageHandler::kNoMessageTable, NetMessageDirection::ToServer };
    up.setMaxPerPoll( kLimit );
    NetMessageRouter   serverRouter;
    const Subscription subscription = serverRouter.registerHandler( &up );
    SW_REQUIRE_TRUE( subscription.isActive() );
    NetMessageWriter writer;
    const auto       sendMany = [&]( NetChannelType channel )
    {
        for ( uint32 index = 0; index < kLimit + 2; ++index )
        {
            writer.begin( NetMessageRouterTestInternal::kGameType1 ).writeVarUint( index );
            SW_EXPECT_TRUE( writer.sendRaw( pair.getClient( 0 ), NetSendTarget::connection( 0 ), channel ) );
        }
        pair.run( 0.2 );
        (void)serverRouter.poll( pair.getServer() );
    };
    sendMany( NetChannelType::Unreliable );
    SW_EXPECT_EQUAL( static_cast<int32>( kLimit ), up.getHandledCount() );
    SW_EXPECT_EQUAL( uint64{ 2 }, RouterAccess::getOverLimitCount( serverRouter ).get() );
    sendMany( NetChannelType::Unreliable );
    SW_EXPECT_EQUAL( static_cast<int32>( kLimit ) * 2, up.getHandledCount() ); // 다음 `poll` 은 처음부터
    SW_EXPECT_TRUE( pair.getClient( 0 ).getConnectionState( 0 ) == NetConnectionState::Connected );

    SW_EXPECT_LOG( "Net.RouterRequestLimit" );
    sendMany( NetChannelType::ReliableOrdered );
    SW_EXPECT_EQUAL( static_cast<int32>( kLimit ) * 3, up.getHandledCount() );
    pair.run( 0.3 );
    SW_EXPECT_TRUE( pair.getClient( 0 ).getConnectionState( 0 ) != NetConnectionState::Connected );
}

/**
 * @brief [NetMessageRouterTest] 받는 쪽 역할의 반대 방향 종류는 처리기에 가지 않고 Malformed 로 세며, `poll` 은 보낸 연결을 끊는다
 * @details 클라이언트가 서버 → 클라이언트 종류(`ToClient`)를 서버에 보내면 서버 처리기가 그 본문을 믿고 읽던 틈이다(XMachinaServer 의 방향 표 자리).
 */
SW_TEST_CASE( NetMessageRouterTest, WrongDirectionMessageIsMalformedAndDisconnects )
{
    // 직접 전달 — 서버 역할은 ToClient 종류를, 클라이언트 역할은 ToServer 종류를 받지 않는다.
    {
        NetMessageRouterTestInternal::CountingHandler down{ NetMessageRange::kGame, NetMessageRouterTestInternal::kGameType1, INetMessageHandler::kNoMessageTable, NetMessageDirection::ToClient };
        NetMessageRouterTestInternal::CountingHandler up{ NetMessageRange::kGame, NetMessageRouterTestInternal::kGameType2, INetMessageHandler::kNoMessageTable, NetMessageDirection::ToServer };
        NetMessageRouter                              router;
        const sw::Subscription                        downSubscription = router.registerHandler( &down );
        const sw::Subscription                        upSubscription   = router.registerHandler( &up );
        SW_REQUIRE_TRUE( downSubscription.isActive() && upSubscription.isActive() );
        const uint8 arrDown[] = { NetMessageRouterTestInternal::kGameType1, 0x01 };
        const uint8 arrUp[]   = { NetMessageRouterTestInternal::kGameType2, 0x01 };
        SW_EXPECT_TRUE( NetHandleResult::Malformed == router.dispatch( NetPeerRole::Server, NetMessageContext{ nullptr, 0, 1 }, arrDown, static_cast<int32>( sizeof( arrDown ) ) ) );
        SW_EXPECT_TRUE( NetHandleResult::Malformed == router.dispatch( NetPeerRole::Client, NetMessageContext{ nullptr, 0, 1 }, arrUp, static_cast<int32>( sizeof( arrUp ) ) ) );
        SW_EXPECT_TRUE( NetHandleResult::Handled == router.dispatch( NetPeerRole::Client, NetMessageContext{ nullptr, 0, 1 }, arrDown, static_cast<int32>( sizeof( arrDown ) ) ) );
        SW_EXPECT_TRUE( NetHandleResult::Handled == router.dispatch( NetPeerRole::Server, NetMessageContext{ nullptr, 0, 1 }, arrUp, static_cast<int32>( sizeof( arrUp ) ) ) );
        SW_EXPECT_EQUAL( 1, down.getHandledCount() );
        SW_EXPECT_EQUAL( 1, up.getHandledCount() );
        SW_EXPECT_EQUAL( uint64{ 2 }, RouterAccess::getMalformedCount( router ).get() );
    }

    // 실제 연결 — 클라이언트가 ToClient 종류를 보내면 서버 라우터가 끊고, 같은 꺼내기의 뒤 메시지도 넘기지 않는다.
    test::LoopbackCluster pair( 79u );
    NetTestUtil::addServerAndClient( pair, NetEndpointDesc{} );
    SW_REQUIRE_TRUE( pair.getServer().listen() );
    SW_REQUIRE_TRUE( pair.getClient( 0 ).connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
    pair.run( 0.3 );
    SW_REQUIRE_TRUE( pair.getClient( 0 ).getConnectionState( 0 ) == NetConnectionState::Connected );
    NetMessageRouterTestInternal::CountingHandler down{ NetMessageRange::kGame, NetMessageRouterTestInternal::kGameType1, INetMessageHandler::kNoMessageTable, NetMessageDirection::ToClient };
    NetMessageRouterTestInternal::CountingHandler up{ NetMessageRange::kGame, NetMessageRouterTestInternal::kGameType2, INetMessageHandler::kNoMessageTable, NetMessageDirection::ToServer };
    NetMessageRouter                              serverRouter;
    const sw::Subscription                        downSubscription = serverRouter.registerHandler( &down );
    const sw::Subscription                        upSubscription   = serverRouter.registerHandler( &up );
    NetMessageWriter                              messageWriter;
    messageWriter.begin( NetMessageRouterTestInternal::kGameType1 ).writeVarUint( 1u );
    SW_REQUIRE_TRUE( messageWriter.sendRaw( pair.getClient( 0 ), NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered ) );
    messageWriter.begin( NetMessageRouterTestInternal::kGameType2 ).writeVarUint( 2u );
    SW_REQUIRE_TRUE( messageWriter.sendRaw( pair.getClient( 0 ), NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered ) );
    pair.run( 0.2 );
    SW_EXPECT_LOG( "Net.RouterWrongDirection" );
    (void)serverRouter.poll( pair.getServer() );
    pair.run( 0.3 );
    SW_EXPECT_EQUAL( 0, down.getHandledCount() );
    SW_EXPECT_EQUAL( 0, up.getHandledCount() ); // 끊은 연결의 뒤 메시지다
    SW_EXPECT_EQUAL( uint64{ 1 }, RouterAccess::getMalformedCount( serverRouter ).get() );
    SW_EXPECT_TRUE( pair.getClient( 0 ).getConnectionState( 0 ) != NetConnectionState::Connected );
}

/**
 * @brief [NetMessageRouterTest] 잘린 본문 · 남는 바이트가 있는 본문은 처리기를 부르지 않고 깨진 메시지가 된다
 */
SW_TEST_CASE( NetMessageRouterTest, MalformedBodiesNeverReachTheTableHandler )
{
    BodyCountingHandler     handler;
    const uint8             arrBody[] = { 0x05, 0x06, 0x00 };
    BitReader               truncated( arrBody, 1 );
    BitReader               whole( arrBody, 2 );
    BitReader               trailing( arrBody, 3 );
    const NetMessageContext context{};
    SW_EXPECT_TRUE( NetHandleResult::Malformed == NetMessageDelivery::deliver<BodyCountingHandler::Message>( handler, context, truncated ) );
    SW_EXPECT_TRUE( NetHandleResult::Malformed == NetMessageDelivery::deliver<BodyCountingHandler::Message>( handler, context, trailing ) );
    SW_EXPECT_EQUAL( 0, handler._receivedCount );
    SW_EXPECT_TRUE( NetHandleResult::Handled == NetMessageDelivery::deliver<BodyCountingHandler::Message>( handler, context, whole ) );
    SW_EXPECT_EQUAL( 1, handler._receivedCount );
}

/**
 * @brief [NetMessageRouterTest] 표 밖 종류를 서술자 채널 함수로, 서술자가 있는 메시지를 호출부 채널 함수로 보내려 하면 오류와 함께 보내지 않는다
 * @details 서술자가 있는 메시지의 채널은 서술자 하나에서만 나온다 — 스냅샷 확인이 서술자(비신뢰)와 다른 채널(순서 있는 비신뢰)로 나가던 자리.
 */
SW_TEST_CASE( NetMessageRouterTest, WriterSendsTypedMessagesOnlyOnTheirDescriptorChannel )
{
    test::LoopbackCluster pair( 80u );
    NetTestUtil::addServerAndClient( pair, NetEndpointDesc{} );
    SW_REQUIRE_TRUE( pair.getServer().listen() );
    SW_REQUIRE_TRUE( pair.getClient( 0 ).connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
    pair.run( 0.3 );
    SW_REQUIRE_TRUE( pair.getClient( 0 ).getConnectionState( 0 ) == NetConnectionState::Connected );

    NetMessageWriter writer;
    writer.begin( NetMessageRouterTestInternal::kGameType0 ).writeVarUint( 1u );
    SW_EXPECT_FALSE( writer.getMessageChannel().has_value() );
    SW_EXPECT_LOG( "Net.MessageNotTyped" );
    SW_EXPECT_FALSE( writer.send( pair.getClient( 0 ), NetSendTarget::connection( 0 ) ) );
    SW_EXPECT_TRUE( writer.sendRaw( pair.getClient( 0 ), NetSendTarget::connection( 0 ), NetChannelType::Unreliable ) ); // 표 밖 종류는 호출부가 고른다
    pair.run( 0.2 );
    int32          connectionID = -1;
    NetChannelType channel      = NetChannelType::ReliableOrdered;
    SecretBuffer   buffer;
    SW_REQUIRE_TRUE( pair.getServer().receiveMessage( connectionID, channel, buffer ) );
    SW_EXPECT_TRUE( channel == NetChannelType::Unreliable );
}

/**
 * @brief [NetMessageRouterTest] 표 메시지는 서술자 채널로 나간다 — 보내는 쪽이 고르는 서술자만 쓸 때 채널을 고르고, 호출부 채널 함수는 거절한다
 */
SW_TEST_CASE( NetMessageRouterTest, TableMessagesTakeTheirChannelFromTheDescriptor )
{
    using Table = NetMessageTable<NetMessageRange::kGame,
                                  NetNumberMessageDesc<struct FixedMessage, 0, NetMessageDirection::Both, NetChannelType::ReliableOrdered>,
                                  NetNumberMessageDesc<struct SenderChannelMessage, 1, NetMessageDirection::Both, NetChannelType::Unreliable, NetChannelPolicy::SenderChooses>>;

    test::LoopbackCluster pair( 81u );
    NetTestUtil::addServerAndClient( pair, NetEndpointDesc{} );
    SW_REQUIRE_TRUE( pair.getServer().listen() );
    SW_REQUIRE_TRUE( pair.getClient( 0 ).connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
    pair.run( 0.3 );
    SW_REQUIRE_TRUE( pair.getClient( 0 ).getConnectionState( 0 ) == NetConnectionState::Connected );

    NetMessageWriter writer;
    SW_REQUIRE_TRUE( ( writer.writeMessage<Table, FixedMessage>( NetNumberBody{ 1u } ) ) );
    SW_EXPECT_LOG( "Net.MessageChannelChosenByCaller" );
    SW_EXPECT_FALSE( writer.sendRaw( pair.getClient( 0 ), NetSendTarget::connection( 0 ), NetChannelType::Unreliable ) ); // 서술자와 다른 채널을 고를 수 없다
    SW_EXPECT_TRUE( writer.send( pair.getClient( 0 ), NetSendTarget::connection( 0 ) ) );
    SW_REQUIRE_TRUE( ( writer.writeMessage<Table, SenderChannelMessage>( NetNumberBody{ 2u }, NetChannelType::ReliableUnordered ) ) );
    SW_EXPECT_TRUE( writer.send( pair.getClient( 0 ), NetSendTarget::connection( 0 ) ) );
    pair.run( 0.2 );

    int32          connectionID = -1;
    NetChannelType channel      = NetChannelType::Unreliable;
    SecretBuffer   buffer;
    int32          receivedCount = 0;
    while ( pair.getServer().receiveMessage( connectionID, channel, buffer ) )
    {
        ++receivedCount;
        if ( buffer.data()[0] == Table::getTypeOf<FixedMessage>() )
            SW_EXPECT_TRUE( channel == NetChannelType::ReliableOrdered );
        else
            SW_EXPECT_TRUE( channel == NetChannelType::ReliableUnordered );
    }
    SW_EXPECT_EQUAL( 2, receivedCount );
}

/** @brief [NetMessageRouterTest] 대상보다 먼저 온 메시지는 보류됐다가 대상이 서면 순서대로 실행되고, 다른 대상의 메시지는 기다리지 않는다 */
SW_TEST_CASE( NetMessageRouterTest, HeldMessagesRunInOrderWhenTheirTargetIsReady )
{
    HoldTestFixture            fixture;
    HoldingHandler         server;
    HoldingHandler         client;
    const sw::Subscription serverSubscription = fixture._serverRouter.registerHandler( &server );
    const sw::Subscription clientSubscription = fixture._clientRouter.registerHandler( &client );
    client._listReadyKey.push_back( 2 );
    fixture.send( 1, 10 );
    fixture.send( 2, 20 );
    fixture.send( 1, 11 );
    fixture.pollAll();
    SW_REQUIRE_EQUAL( size_t{ 1 }, client._listHandled.size() ); // 대상 2 는 막히지 않는다
    SW_EXPECT_EQUAL( uint64{ 20 }, client._listHandled[0]._number );
    SW_EXPECT_EQUAL( 2, RouterAccess::getHeldMessageCount( fixture._clientRouter ) );
    client._listReadyKey.push_back( 1 );
    fixture.send( 1, 12 ); // 대상이 선 뒤에 온 것도 앞의 것을 앞지르지 않는다
    fixture.pollAll();
    SW_REQUIRE_EQUAL( size_t{ 4 }, client._listHandled.size() );
    SW_EXPECT_EQUAL( uint64{ 10 }, client._listHandled[1]._number );
    SW_EXPECT_EQUAL( uint64{ 11 }, client._listHandled[2]._number );
    SW_EXPECT_EQUAL( uint64{ 12 }, client._listHandled[3]._number );
    SW_EXPECT_EQUAL( 0, RouterAccess::getHeldMessageCount( fixture._clientRouter ) );
    SW_EXPECT_TRUE( server._listFailedKey.empty() );
}

/** @brief [NetMessageRouterTest] 선언한 시간을 넘긴 보류는 조용히 버리지 않고 보낸 쪽에 알린다. 줄은 상한에서 멈춘다 */
SW_TEST_CASE( NetMessageRouterTest, FailedHeldMessagesAreReportedToTheSender )
{
    HoldTestFixture            fixture;
    HoldingHandler         server;
    HoldingHandler         client;
    const sw::Subscription serverSubscription = fixture._serverRouter.registerHandler( &server );
    const sw::Subscription clientSubscription = fixture._clientRouter.registerHandler( &client );
    fixture.send( 7, 1 );
    fixture.pollAll();
    SW_EXPECT_EQUAL( 1, RouterAccess::getHeldMessageCount( fixture._clientRouter ) );
    HoldTestClock::getNow() = MonotonicNanoseconds{} + Duration::fromMilliseconds( 1001 );
    SW_EXPECT_LOG( "Net.RouterDeliveryFailed" );
    fixture.pollAll();
    SW_EXPECT_EQUAL( 0, RouterAccess::getHeldMessageCount( fixture._clientRouter ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, server._listFailedKey.size() );
    SW_EXPECT_EQUAL( uint64{ 7 }, server._listFailedKey[0] );

    for ( int32 index = 0; index < NetMessageRouter::kMaxHeldMessages; ++index )
    {
        fixture.send( 9, static_cast<uint64>( index ) );
    }
    fixture.pollAll();
    SW_EXPECT_EQUAL( NetMessageRouter::kMaxHeldMessages, RouterAccess::getHeldMessageCount( fixture._clientRouter ) );
    // 상대가 일으키는 경고라 한 번만 남긴다(`SW_LOG_WARNING_ONCE_ID`) — 둘째 실패는 로그 없이 알림 · 셈으로만 본다.
    fixture.send( 9, 99 );
    fixture.pollAll();
    SW_EXPECT_EQUAL( NetMessageRouter::kMaxHeldMessages, RouterAccess::getHeldMessageCount( fixture._clientRouter ) );
    SW_EXPECT_EQUAL( size_t{ 2 }, server._listFailedKey.size() );
    SW_EXPECT_EQUAL( uint64{ 2 }, RouterAccess::getDeliveryFailedCount( fixture._clientRouter ).get() );
}

/** @brief [NetMessageRouterTest] 처리기를 달기 전(씬을 읽는 동안)에 온 신뢰 메시지는 처리기가 서면 온 순서대로 전해진다 */
SW_TEST_CASE( NetMessageRouterTest, ReliableMessagesWaitForTheirHandler )
{
    HoldTestFixture fixture;
    fixture.send( 1, 10 );
    fixture.send( 1, 11 );
    fixture.pollAll();
    SW_EXPECT_EQUAL( 2, RouterAccess::getHeldMessageCount( fixture._clientRouter ) );
    HoldingHandler client;
    client._listReadyKey.push_back( 1 );
    const sw::Subscription clientSubscription = fixture._clientRouter.registerHandler( &client );
    fixture.send( 1, 12 );
    fixture.pollAll();
    SW_REQUIRE_EQUAL( size_t{ 3 }, client._listHandled.size() );
    SW_EXPECT_EQUAL( uint64{ 10 }, client._listHandled[0]._number );
    SW_EXPECT_EQUAL( uint64{ 12 }, client._listHandled[2]._number );
    SW_EXPECT_EQUAL( uint64{ 0 }, RouterAccess::getDeliveryFailedCount( fixture._clientRouter ).get() );
}

/**
 * @brief [NetMessageRouterTest] 처리기가 보류 메시지를 받다가 세션을 닫으면 남은 보류는 버려진다 — 다시 세워져 다음 세션의 처리기에 닿지 않는다(감사 M)
 * @details 떼어 둔 보류 줄을 도는 중에 세션이 닫히면 남은 메시지는 처리기가 없어 "아직" 으로 다시 세워졌고, 다음 세션의 처리기가 서면 그 메시지를 받았다.
 */
SW_TEST_CASE( NetMessageRouterTest, HeldMessagesOfAClosedSessionDoNotReachTheNextSession )
{
    HoldTestFixture           fixture;
    SessionClosingHandler closing;
    closing._pRouter                           = &fixture._clientRouter;
    const sw::Subscription closingSubscription = fixture._clientRouter.registerHandler( &closing );
    fixture.send( 1, 10 );
    fixture.send( 2, 20 ); // 열쇠가 달라 앞 메시지에 막히지 않는다 — 둘 다 보류된다
    fixture.pollAll();
    SW_REQUIRE_EQUAL( 2, RouterAccess::getHeldMessageCount( fixture._clientRouter ) );

    closing._bReady = true;
    fixture.pollAll(); // 첫 보류를 받으며 세션을 닫는다
    SW_EXPECT_EQUAL( 1, closing._receivedCount );
    SW_EXPECT_EQUAL( 0, RouterAccess::getHeldMessageCount( fixture._clientRouter ) );

    HoldingHandler next; // 다음 세션의 처리기
    next._listReadyKey.push_back( 1 );
    next._listReadyKey.push_back( 2 );
    const sw::Subscription nextSubscription = fixture._clientRouter.registerHandler( &next );
    fixture.pollAll();
    SW_EXPECT_TRUE( next._listHandled.empty() );
}

/**
 * @brief [NetMessageRouterTest] 월드 범위 메시지는 같은 씬을 세운 클라이언트에만 나간다 — 서버가 새 씬을 먼저 열면 클라이언트가 들어올 때까지 보내지 않고, 들어오면 처리기가 한 번 안다
 */
SW_TEST_CASE( NetMessageRouterTest, WorldMessagesReachOnlyTheirOwnScene )
{
    HoldTestFixture            fixture;
    WorldTestHandler       serverHandler;
    const sw::Subscription serverSubscription = fixture._serverRouter.registerHandler( &serverHandler );
    fixture._clientRouter.setLocalScene( fixture._pair.getClient( 0 ), WorldTestUtil::kFirstScene );
    SW_EXPECT_EQUAL( 0, WorldTestUtil::send<WorldTestOrderMessage>( fixture._pair.getClient( 0 ), 80 ) ); // 아직 서버의 월드를 모른다
    fixture._serverRouter.openWorld( fixture._pair.getServer(), WorldTestUtil::kFirstScene );
    SW_EXPECT_EQUAL( 0, WorldTestUtil::send<WorldTestOrderMessage>( fixture._pair.getServer(), 70 ) ); // 아직 아무도 들어오지 않았다
    WorldTestHandler firstScene;
    sw::Subscription firstSubscription = fixture._clientRouter.registerHandler( &firstScene );
    fixture.pollAll();
    SW_EXPECT_EQUAL( size_t{ 1 }, serverHandler._listEntered.size() );
    SW_EXPECT_EQUAL( 1u, firstScene._openedCount );
    SW_EXPECT_EQUAL( 1, WorldTestUtil::send<WorldTestOrderMessage>( fixture._pair.getServer(), 1 ) );
    fixture.pollAll();
    SW_REQUIRE_EQUAL( size_t{ 1 }, firstScene._listNumber.size() );

    // 서버가 다음 씬을 연다 — 클라이언트는 아직 앞 씬이라 받지 않고, 앞 씬에서 이미 보낸 것은 새 씬에 닿지 않는다.
    SW_EXPECT_EQUAL( 1, WorldTestUtil::send<WorldTestOrderMessage>( fixture._pair.getClient( 0 ), 90 ) );
    fixture._serverRouter.openWorld( fixture._pair.getServer(), WorldTestUtil::kSecondScene );
    SW_EXPECT_EQUAL( size_t{ 1 }, serverHandler._listLeft.size() );
    SW_EXPECT_EQUAL( 0, WorldTestUtil::send<WorldTestOrderMessage>( fixture._pair.getServer(), 2 ) );
    fixture.pollAll();
    SW_EXPECT_EQUAL( size_t{ 1 }, firstScene._listNumber.size() );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( fixture._clientRouter.getWorldGeneration() ) );
    SW_EXPECT_TRUE( serverHandler._listNumber.empty() );
    SW_EXPECT_TRUE( RouterAccess::getOtherWorldCount( fixture._serverRouter ).get() >= 1u );

    // 새 씬이 서면 들어온다.
    firstSubscription.reset();
    WorldTestHandler       secondScene;
    const sw::Subscription secondSubscription = fixture._clientRouter.registerHandler( &secondScene );
    fixture._clientRouter.setLocalScene( fixture._pair.getClient( 0 ), WorldTestUtil::kSecondScene );
    SW_EXPECT_EQUAL( 1, WorldTestUtil::send<WorldTestOrderMessage>( fixture._pair.getClient( 0 ), 91 ) );
    fixture.pollAll();
    SW_EXPECT_EQUAL( size_t{ 2 }, serverHandler._listEntered.size() );
    SW_EXPECT_EQUAL( 1, WorldTestUtil::send<WorldTestOrderMessage>( fixture._pair.getServer(), 4 ) );
    fixture.pollAll();
    SW_REQUIRE_EQUAL( size_t{ 1 }, secondScene._listNumber.size() );
    SW_EXPECT_EQUAL( uint64{ 4 }, secondScene._listNumber[0] );
    SW_REQUIRE_EQUAL( size_t{ 1 }, serverHandler._listNumber.size() );
    SW_EXPECT_EQUAL( uint64{ 91 }, serverHandler._listNumber[0] );
}

/**
 * @brief [NetMessageRouterTest] 월드를 나간 연결이 지금 세대로 보낸 월드 범위 메시지는 서버 처리기에 닿지 않고, 다시 들어오면 닿는다
 *        결함: 세대 바이트만 봐서, 나간 뒤 보낸 조작이 `onPeerLeftWorld` 로 지워지지 않는 상태를 남겼다(항해의 선원 자리)
 */
SW_TEST_CASE( NetMessageRouterTest, WorldMessagesFromAPeerThatLeftAreDropped )
{
    HoldTestFixture            fixture;
    WorldTestHandler       serverHandler;
    WorldTestHandler       clientHandler;
    const sw::Subscription serverSubscription = fixture._serverRouter.registerHandler( &serverHandler );
    const sw::Subscription clientSubscription = fixture._clientRouter.registerHandler( &clientHandler );
    fixture._serverRouter.openWorld( fixture._pair.getServer(), WorldTestUtil::kFirstScene );
    fixture._clientRouter.setLocalScene( fixture._pair.getClient( 0 ), WorldTestUtil::kFirstScene );
    fixture.pollAll();
    SW_REQUIRE_EQUAL( size_t{ 1 }, serverHandler._listEntered.size() );

    NetMessageWriter writer;
    writer.begin( NetMessageRange::kRouterPresenceType ).writeBits( 0, 8 ); // 나갔다고만 알리고 이쪽 세대는 그대로 둔 클라이언트
    SW_REQUIRE_TRUE( writer.sendRaw( fixture._pair.getClient( 0 ), NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered ) );
    SW_EXPECT_EQUAL( 1, WorldTestUtil::send<WorldTestOrderMessage>( fixture._pair.getClient( 0 ), 50 ) );
    fixture.pollAll();
    SW_EXPECT_EQUAL( size_t{ 1 }, serverHandler._listLeft.size() );
    SW_EXPECT_TRUE( serverHandler._listNumber.empty() );
    SW_EXPECT_EQUAL( uint64{ 1 }, RouterAccess::getOtherWorldCount( fixture._serverRouter ).get() );

    fixture._clientRouter.setLocalScene( fixture._pair.getClient( 0 ), WorldTestUtil::kFirstScene );
    SW_EXPECT_EQUAL( 1, WorldTestUtil::send<WorldTestOrderMessage>( fixture._pair.getClient( 0 ), 51 ) );
    fixture.pollAll();
    SW_REQUIRE_EQUAL( size_t{ 1 }, serverHandler._listNumber.size() );
    SW_EXPECT_EQUAL( uint64{ 51 }, serverHandler._listNumber[0] );
}

/** @brief [NetMessageRouterTest] 늦게 단 서버 처리기도 이미 들어와 있는 연결을 한 번 알고, 같은 씬을 다시 세우거나(클라이언트) 다시 열면(서버) 다시 들어온 것이다 */
SW_TEST_CASE( NetMessageRouterTest, EnteredPeersReachLateHandlersAndReenterSameScene )
{
    HoldTestFixture fixture;
    fixture._serverRouter.openWorld( fixture._pair.getServer(), WorldTestUtil::kFirstScene );
    fixture._clientRouter.setLocalScene( fixture._pair.getClient( 0 ), WorldTestUtil::kFirstScene );
    fixture.pollAll();
    WorldTestHandler       lateHandler; // 서버 씬의 처리기는 씬이 시작할 때 달린다 — 그 앞에 들어온 클라이언트가 있다
    const sw::Subscription lateSubscription = fixture._serverRouter.registerHandler( &lateHandler );
    WorldTestHandler       clientHandler;
    const sw::Subscription clientSubscription = fixture._clientRouter.registerHandler( &clientHandler );
    fixture.pollAll();
    SW_EXPECT_EQUAL( size_t{ 1 }, lateHandler._listEntered.size() );

    fixture._clientRouter.setLocalScene( fixture._pair.getClient( 0 ), WorldTestUtil::kFirstScene ); // 이쪽만 같은 씬을 다시 세웠다
    fixture.pollAll();
    SW_EXPECT_EQUAL( size_t{ 1 }, lateHandler._listLeft.size() );
    SW_EXPECT_EQUAL( size_t{ 2 }, lateHandler._listEntered.size() );

    fixture._serverRouter.openWorld( fixture._pair.getServer(), WorldTestUtil::kFirstScene ); // 서버가 같은 씬을 다시 열었다(재대결)
    fixture.pollAll();
    SW_EXPECT_EQUAL( size_t{ 3 }, lateHandler._listEntered.size() );
    SW_EXPECT_EQUAL( 1u, clientHandler._openedCount ); // 앞 월드의 상태를 버리는 자리다

    fixture._clientRouter.setLocalScene( fixture._pair.getClient( 0 ), WorldTestUtil::kSecondScene ); // 다른 씬으로 나갔다
    fixture.pollAll();
    SW_EXPECT_EQUAL( size_t{ 3 }, lateHandler._listLeft.size() );
    SW_EXPECT_EQUAL( 0, fixture._pair.getServer().getInWorldCount() );
}

/** @brief [NetMessageRouterTest] 들고 남을 되풀이해 월드 상태를 거듭 받아 가는 연결은 끊고, 서버가 보낸 들고 남은 거절한다 */
SW_TEST_CASE( NetMessageRouterTest, PresenceSpamAndWrongDirectionDisconnect )
{
    {
        HoldTestFixture fixture;
        fixture._serverRouter.openWorld( fixture._pair.getServer(), WorldTestUtil::kFirstScene );
        fixture.pollAll();
        SW_EXPECT_LOG( "Net.RouterMessageMalformed" );
        NetMessageWriter writer;
        writer.begin( NetMessageRange::kRouterPresenceType ).writeBits( 1, 8 );
        for ( int32 index = 0; index <= NetMessageRouter::kMaxPresencePerSpan; ++index )
        {
            SW_REQUIRE_TRUE( writer.sendRaw( fixture._pair.getClient( 0 ), NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered ) );
        }
        fixture.pollAll();
        SW_EXPECT_EQUAL( 0, fixture._pair.getServer().getConnectedCount() );
        SW_EXPECT_EQUAL( 0, fixture._pair.getServer().getInWorldCount() );
    }
    {
        HoldTestFixture fixture;
        SW_EXPECT_LOG( "Net.RouterWrongDirection" );
        NetMessageWriter writer;
        writer.begin( NetMessageRange::kRouterPresenceType ).writeBits( 1, 8 );
        SW_REQUIRE_TRUE( writer.sendRaw( fixture._pair.getServer(), NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered ) );
        fixture.pollAll();
        SW_EXPECT_TRUE( fixture._pair.getClient( 0 ).getConnectionState( 0 ) != NetConnectionState::Connected );
    }
}

/** @brief [NetMessageRouterTest] 월드의 서버 시계는 같은 씬의 클라이언트에만 닿고, 새 월드에서는 처음부터다 — 앞 월드의 시각을 이어 보지 않는다 */
SW_TEST_CASE( NetMessageRouterTest, WorldClockReachesOnlyItsOwnScene )
{
    constexpr float64 kTolerance = static_cast<float64>( NetMessageRouter::kClockSendTicks );
    HoldTestFixture       fixture;
    fixture._serverRouter.openWorld( fixture._pair.getServer(), WorldTestUtil::kFirstScene );
    fixture._clientRouter.setLocalScene( fixture._pair.getClient( 0 ), WorldTestUtil::kFirstScene );
    fixture.pollAll();
    SW_EXPECT_FALSE( fixture._clientRouter.getWorldClock().hasServerTick() );
    for ( int32 frame = 0; frame < 30; ++frame )
    {
        fixture._serverRouter.advanceWorldClock( fixture._pair.getServer(), GameSeconds{ NetClock::kTickStep } );
    }
    fixture.pollAll();
    SW_EXPECT_EQUAL( 30u, fixture._serverRouter.getWorldClock().getWholeTick() );
    SW_EXPECT_NEAR( 30.0, fixture._clientRouter.getWorldClock().getServerTick(), kTolerance );

    fixture._serverRouter.openWorld( fixture._pair.getServer(), WorldTestUtil::kSecondScene );
    SW_EXPECT_EQUAL( 0u, fixture._serverRouter.getWorldClock().getWholeTick() );
    for ( int32 frame = 0; frame < 12; ++frame )
    {
        fixture._serverRouter.advanceWorldClock( fixture._pair.getServer(), GameSeconds{ NetClock::kTickStep } );
    }
    fixture.pollAll();
    SW_EXPECT_FALSE( fixture._clientRouter.getWorldClock().hasServerTick() ); // 아직 앞 씬이다

    fixture._clientRouter.setLocalScene( fixture._pair.getClient( 0 ), WorldTestUtil::kSecondScene );
    for ( int32 frame = 0; frame < 6; ++frame )
    {
        fixture._serverRouter.advanceWorldClock( fixture._pair.getServer(), GameSeconds{ NetClock::kTickStep } );
    }
    fixture.pollAll();
    SW_EXPECT_NEAR( 18.0, fixture._clientRouter.getWorldClock().getServerTick(), kTolerance );
}

/** @brief [NetMessageRouterTest] 결함: 씬을 아직 세우지 않은 클라이언트가 서버의 문서 없는 월드(씬 번호 0)에 들어온 것으로 셌다 — 세운 뒤에만 들어온다 */
SW_TEST_CASE( NetMessageRouterTest, ClientWithoutASceneStaysOutOfTheUndocumentedWorld )
{
    HoldTestFixture            fixture;
    WorldTestHandler       serverHandler;
    const sw::Subscription serverSubscription = fixture._serverRouter.registerHandler( &serverHandler );
    fixture._serverRouter.openWorld( fixture._pair.getServer(), 0 );
    fixture.pollAll();
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( fixture._clientRouter.getWorldGeneration() ) );
    SW_EXPECT_TRUE( serverHandler._listEntered.empty() );
    fixture._clientRouter.setLocalScene( fixture._pair.getClient( 0 ), 0 );
    fixture.pollAll();
    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( fixture._clientRouter.getWorldGeneration() ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, serverHandler._listEntered.size() );
}

/** @brief [NetMessageRouterTest] 세대는 255 에서 1 로 돌아도 앞뒤를 안다 */
SW_TEST_CASE( NetMessageRouterTest, WorldGenerationWrapsAround )
{
    HoldTestFixture fixture;
    for ( int32 index = 0; index < 255; ++index )
    {
        fixture._serverRouter.openWorld( fixture._pair.getServer(), 0 );
        if ( index % 32 == 31 )
            fixture.pollAll(); // 알림은 신뢰 메시지다 — 상대가 확인할 틈이 없으면 신뢰 창이 차 연결이 닫힌다
    }
    SW_EXPECT_EQUAL( 255u, static_cast<uint32>( fixture._serverRouter.getWorldGeneration() ) );
    SW_EXPECT_TRUE( fixture._serverRouter.isLaterWorld( 1 ) );
    SW_EXPECT_FALSE( fixture._serverRouter.isLaterWorld( 254 ) );
    fixture._serverRouter.openWorld( fixture._pair.getServer(), 0 );
    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( fixture._serverRouter.getWorldGeneration() ) );
}

/** @brief [NetMessageRouterTest] 서버는 처리기가 없는 종류의 신뢰 메시지도 요청 상한으로 센다. 넘긴 연결만 끊고, 비신뢰는 세지 않는다 */
SW_TEST_CASE( NetMessageRouterTest, MissingHandlerReliableMessagesHaveARequestLimit )
{
    test::FakeNetPeers peers( NetPeerRole::Server );
    peers.connect( 0 );
    peers.connect( 1 );
    NetMessageRouter router;
    const uint8      arrMessage[] = { NetMessageRange::kGame, 5 };
    for ( uint32 index = 0; index < NetMessageRouter::kMissingHandlerMaxPerPoll + 1; ++index )
    {
        peers.receive( 0, NetChannelType::ReliableOrdered, arrMessage, 2 );
        peers.receive( 1, NetChannelType::Unreliable, arrMessage, 2 );
    }
    peers.receive( 1, NetChannelType::ReliableOrdered, arrMessage, 2 );
    vector<NetReceivedMessage> listUnhandled;
    SW_EXPECT_LOG( "Net.RouterRequestLimit" );
    (void)router.poll( peers, &listUnhandled );
    SW_REQUIRE_EQUAL( size_t{ 1 }, peers._listDisconnected.size() );
    SW_EXPECT_EQUAL( 0, peers._listDisconnected[0] );
    SW_EXPECT_EQUAL( uint64{ 1 }, RouterAccess::getOverLimitCount( router ).get() );
    // 연결 0 은 상한까지, 연결 1 은 모두(비신뢰 + 신뢰 하나) 남는다.
    SW_EXPECT_EQUAL( static_cast<size_t>( NetMessageRouter::kMissingHandlerMaxPerPoll ) * 2 + 2, listUnhandled.size() );
}

/**
 * @brief [NetMessageRouterTest] 라우터가 스스로 읽는 알림(전달 실패)도 poll 당 상한으로 센다 — 신뢰로 넘기면 끊고, 비신뢰로 넘기면 버린다
 * @details 고치기 전에는 라우터 종류를 처리기 종류의 상한보다 먼저 읽어 셈이 없었다. 몇 개를 보내든 끊기지도 버려지지도 않아 `_listDisconnected` 가 빈다.
 */
SW_TEST_CASE( NetMessageRouterTest, RouterNoticesHaveAPerPollLimit )
{
    test::FakeNetPeers peers( NetPeerRole::Server );
    peers.connect( 0 );
    peers.connect( 1 );
    NetMessageRouter router;
    NetMessageWriter writer;
    BitWriter&       body = writer.begin( NetMessageRange::kRouterDeliveryFailedType );
    body.writeBits( NetMessageRange::kGame, 8 ); // 전하지 못한 종류
    body.writeBits( 0, 2 );                      // 까닭
    body.writeVarUint( 1u );                     // 보류 열쇠
    const int32 size = static_cast<int32>( writer.getByteCount() );
    for ( uint32 index = 0; index < NetMessageRouter::kMissingHandlerMaxPerPoll + 1; ++index )
    {
        peers.receive( 0, NetChannelType::Unreliable, NetMessageWriterTestAccess::getBytes( writer ).data(), size );
        peers.receive( 1, NetChannelType::ReliableOrdered, NetMessageWriterTestAccess::getBytes( writer ).data(), size );
    }
    SW_EXPECT_LOG( "Net.RouterRequestLimit" );
    (void)router.poll( peers );
    SW_REQUIRE_EQUAL( size_t{ 1 }, peers._listDisconnected.size() );
    SW_EXPECT_EQUAL( 1, peers._listDisconnected[0] );
    SW_EXPECT_EQUAL( uint64{ 2 }, RouterAccess::getOverLimitCount( router ).get() ); // 연결 0 의 넘친 비신뢰 하나 + 연결 1 의 넘친 신뢰 하나
}

/**
 * @brief [NetMessageRouterTest] 알림 안에서 구독을 풀어도 남은 처리기는 한 번씩 받고, 풀린 처리기는 받지 않는다(`MulticastDelegate::broadcast` 와 같은 규칙)
 * @details 인덱스로 돌던 때는 앞 처리기가 자기 구독을 풀면 한 칸씩 당겨져 바로 뒤 처리기를 건너뛰고, 그 뒤 처리기가 푼 처리기를 불렀다.
 */
SW_TEST_CASE( NetMessageRouterTest, HandlersReleasedDuringANoticeAreSkippedAndOthersAreNotified )
{
    test::FakeNetPeers                                peers( NetPeerRole::Server );
    NetMessageRouter                                  router;
    NetMessageRouterTestInternal::PollFinishedHandler first( NetMessageRange::kGame, NetMessageRouterTestInternal::kGameType0 );
    NetMessageRouterTestInternal::PollFinishedHandler second( NetMessageRange::kGame, NetMessageRouterTestInternal::kGameType1 );
    NetMessageRouterTestInternal::PollFinishedHandler third( NetMessageRange::kGame, NetMessageRouterTestInternal::kGameType2 );
    sw::Subscription                                  firstSubscription  = router.registerHandler( &first );
    const sw::Subscription                            secondSubscription = router.registerHandler( &second );
    sw::Subscription                                  thirdSubscription  = router.registerHandler( &third );
    SW_REQUIRE_TRUE( thirdSubscription.isActive() );
    first._pRelease  = &firstSubscription; // 자기 구독을 푼다
    second._pRelease = &thirdSubscription; // 뒤 처리기의 구독을 푼다
    (void)router.poll( peers );
    SW_EXPECT_EQUAL( 1, first._pollFinishedCount );
    SW_EXPECT_EQUAL( 1, second._pollFinishedCount );
    SW_EXPECT_EQUAL( 0, third._pollFinishedCount );

    // 순회가 끝나면 풀린 칸이 정리된다 — 다음 차례는 남은 처리기만 받고, 풀린 처리기가 맡던 종류는 다시 맡을 수 있다.
    second._pRelease = nullptr;
    (void)router.poll( peers );
    SW_EXPECT_EQUAL( 1, first._pollFinishedCount );
    SW_EXPECT_EQUAL( 2, second._pollFinishedCount );
    NetMessageRouterTestInternal::CountingHandler replacement( NetMessageRange::kGame, NetMessageRouterTestInternal::kGameType0 );
    const sw::Subscription                        replacementSubscription = router.registerHandler( &replacement );
    SW_EXPECT_TRUE( replacementSubscription.isActive() );
}

/** @brief [NetMessageRouterTest] 처리기를 기다리는 보류는 연결마다 따로 서고, 처리기가 서면 연결마다 온 순서대로 전해진다 */
SW_TEST_CASE( NetMessageRouterTest, MessagesHeldForAHandlerAreKeptPerConnection )
{
    test::FakeNetPeers peers( NetPeerRole::Server );
    peers.connect( 0 );
    peers.connect( 1 );
    NetMessageRouter router;
    for ( int32 index = 0; index < NetMessageRouter::kMaxHeldMessages; ++index )
    {
        const uint8 arrMessage[] = { NetMessageRange::kGame, static_cast<uint8>( index ) };
        peers.receive( 0, NetChannelType::ReliableOrdered, arrMessage, 2 );
    }
    const uint8 arrLast[] = { NetMessageRange::kGame, 99 };
    peers.receive( 1, NetChannelType::ReliableOrdered, arrLast, 2 );
    (void)router.poll( peers );
    // 연결 0 의 줄이 상한에 닿아도 연결 1 은 제 줄에 선다.
    SW_EXPECT_EQUAL( NetMessageRouter::kMaxHeldMessages + 1, RouterAccess::getHeldMessageCount( router ) );
    SW_EXPECT_EQUAL( uint64{ 0 }, RouterAccess::getDeliveryFailedCount( router ).get() );

    NetMessageRouterTestInternal::CountingHandler handler( NetMessageRange::kGame, NetMessageRouterTestInternal::kGameType0 );
    const sw::Subscription                        subscription = router.registerHandler( &handler );
    SW_REQUIRE_TRUE( subscription.isActive() );
    (void)router.poll( peers );
    SW_EXPECT_EQUAL( NetMessageRouter::kMaxHeldMessages + 1, handler.getHandledCount() );
    SW_EXPECT_EQUAL( 1, handler.getLastConnectionID() ); // 연결 번호 차례로 다시 준다
    SW_EXPECT_EQUAL( 0, RouterAccess::getHeldMessageCount( router ) );
}

SW_TEST_FILE_END()
