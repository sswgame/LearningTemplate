#include "pch.h"

#include "Engine/World/Scene/Streaming/StreamingCellGrid.h"

#include "Game/Framework/Kits/Feature/Network/NetMMO/MMOReplicator.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"
#include "Unit/Foundation/Network/FakeNetPeers.h"
#include "Unit/Foundation/Network/LoopbackCluster.h"
#include "Unit/Foundation/Network/NetInboundReader.h"
#include "Unit/Foundation/Network/NetTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Kits/Feature/Network/NetMMO/MMOTestTypeTable.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestMMOReplicatorAlwaysRelevant )

// 항상 보임 후보(`MMONetObject::_bAlwaysRelevant`)는 등록 · 해제 때 모은 집합에서만 정책에 묻는가 — 반경 밖 후보가 보이고,
// 관찰자별 정책이 거르고, 표시를 내리거나 지우면 사라지며, 정책 호출 수가 월드 복제 객체 수가 아니라 관찰자 × 후보 수에 묶이는지 본다.

using namespace sw;

namespace
{
    struct MMOReplicatorAlwaysRelevantTestInternal
    {
        static constexpr int32  kClientCount = 2;
        static constexpr uint32 kGlobalID    = 9000;  ///< 모든 관찰자에게 보이는 후보
        static constexpr uint32 kPartyID     = 9001;  ///< 연결 0 에게만 보이는 후보(파티원)
        static constexpr uint32 kFillerCount = 5000;  ///< 반경 밖의 일반 복제 객체. 옛 구현은 관찰자마다 이것까지 정책에 물었다
        static constexpr uint32 kFillerBase  = 10000; ///< 일반 복제 객체 id 시작 — 관찰자(1000 · 1001) · 후보 id 와 겹치면 setNetObject 가 관찰자를 일반 복제 객체 자리로 옮긴다

        /** @brief 파티원은 연결 0 에게만 보이게 하고 호출 수를 셉니다. 작업 스레드를 주지 않으므로 한 스레드에서만 불린다. */
        class CountingPartyPolicy : public MMOReplicator::IInterestPolicy
        {
        public:
            mutable uint64 _callCount{ 0 };

            bool isAlwaysRelevant( int32 connectionID, const MMONetObject& netObject ) const override
            {
                ++_callCount;
                return netObject._netObjectID != kPartyID || connectionID == 0;
            }
        };

        static MMONetObject makeNetObject( uint32 netObjectID, const float3& position, bool bAlwaysRelevant )
        {
            MMONetObject netObject{ test::kMMOAvatarType };
            netObject._position        = AbsolutePosition{ position };
            netObject._netObjectID     = netObjectID;
            netObject._bAlwaysRelevant = bAlwaysRelevant ? SW_TRUE : SW_FALSE;
            return netObject;
        }

        /** @brief 복제기를 @p tickCount 틱 돌리고 클라이언트가 받은 메시지를 비웁니다. */
        static void runTicks( MMOReplicator& server, test::LoopbackCluster& cluster, int32 tickCount )
        {
            SecretBuffer   buffer;
            int32          connectionID = -1;
            NetChannelType channel      = NetChannelType::Unreliable;
            for ( int32 tick = 0; tick < tickCount; ++tick )
            {
                server.update( 1.0f / 20.0f );
                cluster.step( 1.0 / 20.0 );
                for ( int32 index = 0; index < kClientCount; ++index )
                {
                    test::NetInboundReader clientReader{ cluster.getClient( index ) };
                    while ( clientReader.tryReadMessage( connectionID, channel, buffer ) )
                    {
                    }
                }
            }
        }
    };

    MMOEnterBody makeMMOEnterForTest( uint32 netObjectID, uint32 wireTypeID = test::kMMOAvatarType.getValue() )
    {
        MMONetObjectEnterEntry entry;
        entry._update._placement._netObjectID = netObjectID;
        entry._typeID                         = wireTypeID; // 정적 id 0 — 동적 복제 객체
        MMOEnterBody body;
        body._tick = 7;
        body._listNetObject.push_back( entry );
        return body;
    }

    /** @brief 새로 보임 메시지 하나(복제 객체 하나)를 종류 바이트부터 씁니다. */
    void writeMMOEnterForTest( BitWriter& writer, uint32 netObjectID, uint32 wireTypeID = test::kMMOAvatarType.getValue() )
    {
        writer.writeBits( NetMMOMessage::Table::getTypeOf<NetMMOEnterMessage>(), 8 );
        writer.writeBits( 0, 8 ); // 월드 세대
        SW_EXPECT_TRUE( NetMMOMessage::Table::MessageOf<NetMMOEnterMessage>::writeBody( makeMMOEnterForTest( netObjectID, wireTypeID ), writer ) );
    }
} // namespace

SW_TEST_CASE( MMOReplicatorAlwaysRelevantTest, AlwaysRelevantCandidatesAreAskedWithoutScanningTheWorld )
{
    using Internal = MMOReplicatorAlwaysRelevantTestInternal;

    NetEndpointDesc settings;
    settings._sendInterval   = Duration::fromMilliseconds( 50 );
    settings._saltSeed       = 7;
    settings._maxConnections = Internal::kClientCount + 2;
    test::LoopbackCluster cluster( 5u );
    SW_REQUIRE_TRUE( cluster.addEndpoint( 4100, settings ).has_value() );
    for ( int32 index = 0; index < Internal::kClientCount; ++index )
    {
        SW_REQUIRE_TRUE( cluster.addEndpoint( static_cast<uint16>( 5100 + index ), settings ).has_value() );
    }
    SW_REQUIRE_TRUE( cluster.connectClients( 30 ) );
    cluster.enterWorld();

    MMOReplicatorDesc mmoSettings;
    mmoSettings._enterRadius = 50.0f;
    mmoSettings._leaveRadius = 60.0f;
    StreamingCellGridDef cellGridDef;
    cellGridDef._cellSize      = 32.0f;
    cellGridDef._loadingRadius = 100.0f;
    StreamingCellGrid cellGrid;
    SW_REQUIRE_TRUE( StreamingCellGrid::tryCreate( cellGridDef, cellGrid ) );
    Internal::CountingPartyPolicy policy;
    MMOReplicator                 server;
    SW_REQUIRE_TRUE( server.initialize( &cluster.getServer(), mmoSettings, cellGrid, &policy ) );

    // 관찰자 둘은 서로 멀고, 후보 둘과 일반 복제 객체 5000 은 두 관찰자의 반경 밖에 있다.
    server.setNetObject( Internal::makeNetObject( 1000, float3{ 0.0f, 0.0f, 0.0f }, false ) );
    server.setNetObject( Internal::makeNetObject( 1001, float3{ 3000.0f, 0.0f, 0.0f }, false ) );
    server.setNetObject( Internal::makeNetObject( Internal::kGlobalID, float3{ 9000.0f, 0.0f, 9000.0f }, true ) );
    server.setNetObject( Internal::makeNetObject( Internal::kPartyID, float3{ -9000.0f, 0.0f, 0.0f }, true ) );
    for ( uint32 index = 0; index < Internal::kFillerCount; ++index )
    {
        const uint32 gridRow = index / 100;
        server.setNetObject( Internal::makeNetObject( Internal::kFillerBase + index, float3{ 20000.0f + static_cast<float32>( index % 100 ) * 10.0f, 0.0f, static_cast<float32>( gridRow ) * 10.0f }, false ) );
    }
    server.setObserver( 0, 1000 );
    server.setObserver( 1, 1001 );

    constexpr int32 kTickCount = 10;
    Internal::runTicks( server, cluster, kTickCount );
    SW_EXPECT_EQUAL( 3, server.getVisibleCount( 0 ) ); // 자기 자신 + 전역 후보 + 파티원
    SW_EXPECT_EQUAL( 2, server.getVisibleCount( 1 ) ); // 자기 자신 + 전역 후보(파티원은 정책이 거른다)
    // 틱마다 관찰자 × 후보(새로 보임) + 관찰자 × 보이는 후보(보이지 않게 됨)만 묻는다. 월드를 훑으면 틱당 5000 을 넘는다.
    SW_EXPECT_TRUE( policy._callCount <= static_cast<uint64>( kTickCount * Internal::kClientCount * 2 * 2 ) );

    // 표시를 내리면 집합에서 빠지고 반경 밖이라 보이지 않게 된다. 지운 후보도 집합에서 빠진다.
    server.setNetObject( Internal::makeNetObject( Internal::kGlobalID, float3{ 9000.0f, 0.0f, 9000.0f }, false ) );
    server.removeNetObject( Internal::kPartyID );
    Internal::runTicks( server, cluster, kTickCount );
    SW_EXPECT_EQUAL( 1, server.getVisibleCount( 0 ) );
    SW_EXPECT_EQUAL( 1, server.getVisibleCount( 1 ) );

    // 후보가 없으면 정책을 부르지 않는다.
    policy._callCount = 0;
    Internal::runTicks( server, cluster, kTickCount );
    SW_EXPECT_EQUAL( static_cast<uint64>( 0 ), policy._callCount );
}

/**
 * @brief [MMOReplicatorAlwaysRelevantTest] 다시 시작(`initialize`)하면 앞 판의 항상 보임 후보도 지운다 — 복제 객체 표만 비우면 남은 id 를 다음 틱이 없는 복제 객체로 찾는다
 * @details 변이: `initialize` 에서 후보 집합 비우기를 빼면 sendEnters 의 getNetObject 단언이 지고(배포 빌드는 끝 반복자를 읽는다), 보이는 수가 1 이 아니다.
 */
SW_TEST_CASE( MMOReplicatorAlwaysRelevantTest, ReinitializeForgetsOldCandidates )
{
    using Internal = MMOReplicatorAlwaysRelevantTestInternal;

    NetEndpointDesc settings;
    settings._sendInterval   = Duration::fromMilliseconds( 50 );
    settings._saltSeed       = 7;
    settings._maxConnections = Internal::kClientCount + 2;
    test::LoopbackCluster cluster( 5u );
    SW_REQUIRE_TRUE( cluster.addEndpoint( 4100, settings ).has_value() );
    for ( int32 index = 0; index < Internal::kClientCount; ++index )
    {
        SW_REQUIRE_TRUE( cluster.addEndpoint( static_cast<uint16>( 5100 + index ), settings ).has_value() );
    }
    SW_REQUIRE_TRUE( cluster.connectClients( 30 ) );
    cluster.enterWorld();

    MMOReplicatorDesc mmoSettings;
    mmoSettings._enterRadius = 50.0f;
    mmoSettings._leaveRadius = 60.0f;
    StreamingCellGridDef cellGridDef;
    cellGridDef._cellSize      = 32.0f;
    cellGridDef._loadingRadius = 100.0f;
    StreamingCellGrid cellGrid;
    SW_REQUIRE_TRUE( StreamingCellGrid::tryCreate( cellGridDef, cellGrid ) );
    MMOReplicator server;
    SW_REQUIRE_TRUE( server.initialize( &cluster.getServer(), mmoSettings, cellGrid, nullptr ) );
    server.setNetObject( Internal::makeNetObject( Internal::kGlobalID, float3{ 9000.0f, 0.0f, 9000.0f }, true ) );

    // 새 판: 앞 판의 후보는 다시 등록하지 않았다
    SW_REQUIRE_TRUE( server.initialize( &cluster.getServer(), mmoSettings, cellGrid, nullptr ) );
    server.setNetObject( Internal::makeNetObject( 1000, float3{ 0.0f, 0.0f, 0.0f }, false ) );
    server.setObserver( 0, 1000 );
    Internal::runTicks( server, cluster, 3 );
    SW_EXPECT_EQUAL( 1, server.getVisibleCount( 0 ) ); // 자기 자신뿐이다
}

/** @brief [MMOReplicatorTest] 새로 보임은 장벽이고 갱신은 그 장벽 뒤에 전달 통지와 함께 나간다 — 갱신이 등장보다 먼저 닿아 버려지는데 전달로 치는 어긋남을 막는다 */
SW_TEST_CASE( MMOReplicatorTest, EnterIsABarrierAndUpdatesFollowIt )
{
    using Internal = MMOReplicatorAlwaysRelevantTestInternal;

    test::FakeNetPeers peers( NetPeerRole::Server );
    peers.connectInWorld( 0 );
    MMOReplicatorDesc mmoSettings;
    mmoSettings._enterRadius = 50.0f;
    mmoSettings._leaveRadius = 60.0f;
    StreamingCellGridDef cellGridDef;
    cellGridDef._cellSize      = 32.0f;
    cellGridDef._loadingRadius = 100.0f;
    StreamingCellGrid cellGrid;
    SW_REQUIRE_TRUE( StreamingCellGrid::tryCreate( cellGridDef, cellGrid ) );
    MMOReplicator server;
    SW_REQUIRE_TRUE( server.initialize( &peers, mmoSettings, cellGrid, nullptr ) );
    server.setNetObject( Internal::makeNetObject( 1000, float3{ 0.0f, 0.0f, 0.0f }, false ) );
    server.setObserver( 0, 1000 );
    server.update( 1.0f / 20.0f );

    int32 enterCount  = 0;
    int32 updateCount = 0;
    for ( const test::FakeNetPeers::Sent& sent : peers.takeSent() )
    {
        SW_REQUIRE_TRUE( sent._bytes.empty() == false );
        if ( sent._bytes[0] == NetMMOMessage::Table::getTypeOf<NetMMOEnterMessage>() )
        {
            ++enterCount;
            SW_EXPECT_TRUE( sent._mode._order == NetReliableOrder::Barrier );
        }
        else if ( sent._bytes[0] == NetMMOMessage::Table::getTypeOf<NetMMOUpdateMessage>() )
        {
            ++updateCount;
            SW_EXPECT_TRUE( sent._mode._order == NetReliableOrder::AfterReliable );
            SW_EXPECT_TRUE( sent._mode._mode == NetSendMode::Mode::Notified );
        }
    }
    SW_EXPECT_EQUAL( 1, enterCount );
    SW_EXPECT_EQUAL( 1, updateCount );
}

/** @brief [MMOReplicatorTest] 세 본문이 그대로 돌아오고, 잘린 바이트 · 남는 바이트 · 상한 넘는 목록 · 범위 밖 자리를 거절한다 */
SW_TEST_CASE( MMOReplicatorTest, BodiesAreStrict )
{
    using Util = test::NetBodyTestUtil;

    MMOEnterBody enter                                     = makeMMOEnterForTest( 70000 );
    enter._listNetObject[0]._staticID                      = 0x0123456789ABCDEFull;
    enter._listNetObject[0]._update._placement._position   = float3{ -1234.5f, 8.25f, 99999.0f };
    enter._listNetObject[0]._update._listState             = vector<uint8>( 600, uint8{ 0xAB } ); // `expectStrict` 는 바이트마다 잘라 다시 읽으므로 상한까지 채우지 않는다
    MMOUpdateBody update;
    update._tick = 9;
    update._listNetObject.push_back( enter._listNetObject[0]._update );
    update._listNetObject.push_back( MMONetObjectUpdateEntry{} );
    update._listPosition.push_back( MMONetObjectPositionEntry{ 70001, float3{ 1.0f, 2.0f, 3.0f } } );
    MMOLeaveBody leave;
    leave._listNetObjectID = vector<uint32>( MMOLeaveBody::kMaxLeaveCount, 0xFFFFFFFFu );
    Util::expectStrict<NetMMOMessage::Table::MessageOf<NetMMOEnterMessage>>( enter );
    Util::expectStrict<NetMMOMessage::Table::MessageOf<NetMMOUpdateMessage>>( update );
    Util::expectStrict<NetMMOMessage::Table::MessageOf<NetMMOUpdateMessage>>( MMOUpdateBody{} );
    leave._listNetObjectID.resize( 3 );
    Util::expectStrict<NetMMOMessage::Table::MessageOf<NetMMOLeaveMessage>>( leave );

    SW_EXPECT_LOG( "Net.MessageBodyOutOfRange" );
    leave._listNetObjectID.resize( MMOLeaveBody::kMaxLeaveCount + 1 );
    Util::expectWriteRefused<NetMMOMessage::Table::MessageOf<NetMMOLeaveMessage>>( leave );
    MMOUpdateBody longState = update;
    longState._listNetObject[0]._listState.resize( static_cast<size_t>( NetStateDelta::kMaxWireStateBytes ) + 1 );
    Util::expectWriteRefused<NetMMOMessage::Table::MessageOf<NetMMOUpdateMessage>>( longState );
    MMOUpdateBody crowded;
    crowded._listNetObject.resize( MMOUpdateBody::kMaxUpdateCount + 1 );
    Util::expectWriteRefused<NetMMOMessage::Table::MessageOf<NetMMOUpdateMessage>>( crowded );
    MMOUpdateBody far;
    far._listNetObject.resize( 1 );
    far._listNetObject[0]._placement._position._x = 2000000.0f; // 선언 범위(±1,000,000 m) 밖
    Util::expectWriteRefused<NetMMOMessage::Table::MessageOf<NetMMOUpdateMessage>>( far );
}

/** @brief [MMOReplicatorTest] 갱신 자리에 NaN 비트를 실은 바이트는 읽기가 거절하고, 서버는 유한하지 않은 자리의 복제 객체를 받지 않는다 */
SW_TEST_CASE( MMOReplicatorTest, NonFinitePositionIsRejectedOnBothSides )
{
    BitWriter corrupt;
    corrupt.writeVarUint( 1u ); // 틱
    corrupt.writeBits( 1, BitMath::computeBitsRequired( 0, MMOUpdateBody::kMaxUpdateCount ) );
    corrupt.writeVarUint( 5u ); // 복제 객체 id
    corrupt.writeFloat( std::numeric_limits<float32>::quiet_NaN() );
    corrupt.writeFloat( 0.0f );
    corrupt.writeFloat( 0.0f );
    corrupt.writeBits( 0, BitMath::computeBitsRequired( 0, NetStateDelta::kMaxWireStateBytes ) );
    corrupt.writeBits( 0, BitMath::computeBitsRequired( 0, MMOUpdateBody::kMaxUpdateCount ) ); // 자리만 싣는 목록
    test::NetBodyTestUtil::expectReadRefused<NetMMOMessage::Table::MessageOf<NetMMOUpdateMessage>>( corrupt );

    MMOReplicator replicator;
    MMONetObject  netObject{ test::kMMOAvatarType };
    netObject._netObjectID        = 9;
    netObject._position._value._z = std::numeric_limits<float32>::infinity();
    SW_EXPECT_LOG( "MMOReplicator.NetObjectHeaderOutOfRange" );
    replicator.setNetObject( netObject );
    SW_EXPECT_EQUAL( uint64{ 1 }, test::ReflectedFieldRead::read<uint64>( replicator, "_outOfRangeNetObjectCount" ) );
}

/**
 * @brief [MMOReplicatorTest] 남는 바이트가 붙은 새로 보임은 깨진 메시지이고 앞부분도 보이는 목록에 들지 않는다. 상한 넘는 사라짐 개수도 깨진 메시지다
 */
SW_TEST_CASE( MMOReplicatorTest, ClientViewRejectsTrailingBytesAndHugeCounts )
{
    MMOClientView view{ test::kMMOTestTypes };
    BitWriter     writer;
    writeMMOEnterForTest( writer, 42 );
    vector<uint8> listTrailing = writer.getBytes();
    listTrailing.push_back( 0xFF );
    SW_EXPECT_TRUE( NetHandleResult::Malformed == test::NetTestUtil::dispatchTo( view, 0, listTrailing ) );
    SW_EXPECT_EQUAL( 0, view.getNetObjectCount() );
    SW_EXPECT_TRUE( NetHandleResult::Handled == test::NetTestUtil::dispatchTo( view, 0, writer.getBytes() ) );
    SW_EXPECT_EQUAL( 1, view.getNetObjectCount() );

    writer.clear();
    writer.writeBits( NetMMOMessage::Table::getTypeOf<NetMMOLeaveMessage>(), 8 );
    writer.writeBits( 0, 8 );                                                                                              // 월드 세대
    writer.writeBits( MMOLeaveBody::kMaxLeaveCount + 1, BitMath::computeBitsRequired( 0, MMOLeaveBody::kMaxLeaveCount ) ); // 조각 하나에 들 수 없는 수
    SW_EXPECT_TRUE( NetHandleResult::Malformed == test::NetTestUtil::dispatchTo( view, 0, writer.getBytes() ) );
    const uint8 arrTruncatedEnter[] = { NetMMOMessage::Table::getTypeOf<NetMMOEnterMessage>(), 0, 7, 0x80 };
    SW_EXPECT_TRUE( NetHandleResult::Malformed == test::NetTestUtil::dispatchTo( view, 0, arrTruncatedEnter ) );
    SW_EXPECT_EQUAL( 1, view.getNetObjectCount() );
}

/**
 * @brief [MMOReplicatorTest] 새로 보임의 타입 번호는 보기가 받는 모음에 든 것만 받는다 — 표에 있어도 받지 않는 번호 · 표 밖 번호는 오류 로그와 함께 깨진 메시지이고,
 *        받은 번호는 서버가 쓴 그대로 돌아온다
 */
SW_TEST_CASE( MMOReplicatorTest, ClientViewRefusesUnknownNetObjectType )
{
    MMOClientView view{ test::kMMOTestTypes };
    BitWriter     writer;
    SW_EXPECT_LOG( "MMOClientView.UnknownNetObjectType" );
    writeMMOEnterForTest( writer, 42, test::kMMOAbsentType.getValue() );
    SW_EXPECT_TRUE( NetHandleResult::Malformed == test::NetTestUtil::dispatchTo( view, 0, writer.getBytes() ) );
    writer.clear();
    writeMMOEnterForTest( writer, 43, 0u );
    SW_EXPECT_TRUE( NetHandleResult::Malformed == test::NetTestUtil::dispatchTo( view, 0, writer.getBytes() ) );
    SW_EXPECT_EQUAL( 0, view.getNetObjectCount() );

    writer.clear();
    writeMMOEnterForTest( writer, 44, test::kMMOCrateType.getValue() );
    SW_EXPECT_TRUE( NetHandleResult::Handled == test::NetTestUtil::dispatchTo( view, 0, writer.getBytes() ) );
    const MMONetObject* pNetObject = view.findNetObject( 44 );
    SW_REQUIRE_TRUE( pNetObject != nullptr );
    SW_EXPECT_TRUE( pNetObject->_typeID == test::kMMOCrateType );
}

SW_TEST_FILE_END()
