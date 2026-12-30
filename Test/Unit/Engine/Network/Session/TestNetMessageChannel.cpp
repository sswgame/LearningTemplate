// NetMessageChannelTest — 복제 타입 등록(`registerReplicatedTypes`)이 와이어 버전을 가르고, 확인한 채널 안에서만 복제 상태를 주고받는다. 번호 표(`NetTableID.h`)의 판정도 본다.
#include "pch.h"

#include "Core/Serialization/BitWriter.h"

#include "Engine/Network/Session/NetMessageChannel.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Transport/Datagram/INetTransport.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/Message/NetMessageWriterTestAccess.h"
#include "Unit/Engine/Data/Reflection/ReflectionTestSamples.h"
#include "Unit/Engine/Data/Serialization/Layout/LayoutSample.h"
#include "Unit/Engine/Network/Session/NetSessionSubsystemTestAccess.h"
#include "Unit/Foundation/Network/NetInboundReader.h"

SW_TEST_FILE_BEGIN( TestNetMessageChannel )

using namespace sw;

namespace
{
    enum class NetMessageChannelTestReceiver : uint8
    {
        Snapshot,
        OwnerState,
    };
    using NetMessageChannelTestTypes = NetObjectTypeTable<
        NetReplicatedTypeDesc<struct PawnTestNetType, 1, ReplicatedLayoutSample, NetMessageChannelTestReceiver::Snapshot>,
        NetReplicatedTypeDesc<struct EnemyTestNetType, 2, PropertyRoleSubject, NetMessageChannelTestReceiver::OwnerState>,
        NetReplicatedTypeDesc<struct GimmickTestNetType, 255, void, NetMessageChannelTestReceiver::Snapshot>>;

    constexpr NetObjectTypeID kPawnTypeForTest = NetMessageChannelTestTypes::get<PawnTestNetType>();

    /** @brief 폰 번호(1)에 상태 형식 @p TState 하나만 둔 표입니다. */
    template <typename TState>
    using PawnOnlyTypesForTest = NetObjectTypeTable<NetReplicatedTypeDesc<struct PawnTestNetType, 1, TState, NetMessageChannelTestReceiver::Snapshot>>;
    /** @brief 적 줄 하나만 둔 표입니다. */
    using EnemyOnlyTypesForTest = NetObjectTypeTable<NetReplicatedTypeDesc<struct EnemyTestNetType, 2, PropertyRoleSubject, NetMessageChannelTestReceiver::OwnerState>>;

    // 표 하나 안의 겹침 · 0 · 256 이상은 표를 쓰는 순간 static_assert 로 멈추므로 여기서는 판정 함수를 직접 본다.
    constexpr uint32 kArrDistinct[]  = { 1, 2, 255 };
    constexpr uint32 kArrDuplicate[] = { 1, 2, 1 };
    constexpr uint32 kArrZero[]      = { 0, 2 };
    constexpr uint32 kArrTooLarge[]  = { 1, 256 };
    static_assert( NetObjectTypeID::isValidTable( kArrDistinct ) );
    static_assert( NetObjectTypeID::isValidTable( kArrDuplicate ) == false );
    static_assert( NetObjectTypeID::isValidTable( kArrZero ) == false );
    static_assert( NetObjectTypeID::isValidTable( kArrTooLarge ) == false );
    static_assert( NetMessageChannelTestTypes::contains( 3u ) == false );
    static_assert( kPawnTypeForTest.getValue() == 1u && kPawnTypeForTest.getValue() != 2u );

    constexpr NetObjectIDRange kArrDisjointRange[] = {
        {  1,  10},
        { 10,  20},
        {100, 101}
    };
    constexpr NetObjectIDRange kArrOverlapRange[] = {
        {1, 10},
        {9, 20}
    };
    constexpr NetObjectIDRange kArrEmptyRange[] = {
        { 5, 5 }
    };
    static_assert( NetObjectIDRange::isDisjoint( kArrDisjointRange ) );
    static_assert( NetObjectIDRange::isDisjoint( kArrOverlapRange ) == false );
    static_assert( NetObjectIDRange::isDisjoint( kArrEmptyRange ) == false );
    static_assert( kArrDisjointRange[0].contains( 9 ) && kArrDisjointRange[0].contains( 10 ) == false && kArrDisjointRange[1].getCount() == 10 );

    // 채널 메시지 종류는 같은 표 틀(`NetIDTable`)을 정책만 바꿔 쓴다. 게임 영역(0xF0 ~ 0xFF) 밖이나 겹친 번호는 표를 쓰는 순간 멈춘다:
    //     using BadTypes = NetMessageTypeTable<NetIDDesc<struct A, 0xF0>, NetIDDesc<struct B, 0xF0>>; // static_assert: 번호가 겹치거나 정책 범위 밖이다
    //     using MMOTypes = NetMessageTypeTable<NetIDDesc<struct C, 0x40>>;                            // static_assert: 키트 영역(0x40)은 게임 영역 밖이다
    using NetMessageChannelTestMessages             = NetMessageTypeTable<NetIDDesc<struct SnapshotTestMessage, NetMessageRange::kGame>, NetIDDesc<struct ScoreTestMessage, NetMessageRange::kGame + 1>>;
    constexpr NetMessageTypeID kSnapshotTypeForTest = NetMessageChannelTestMessages::get<SnapshotTestMessage>();
    constexpr NetMessageTypeID kScoreTypeForTest    = NetMessageChannelTestMessages::get<ScoreTestMessage>();

    constexpr uint32 kArrTypeInGame[]   = { 0xF0, 0xFF };
    constexpr uint32 kArrTypeInKit[]    = { 0x40 };
    constexpr uint32 kArrTypeInMatch[]  = { 0xD0 };
    constexpr uint32 kArrTypeInKick[]   = { 0xE0 };
    constexpr uint32 kArrTypeRepeated[] = { 0xF1, 0xF1 };
    static_assert( NetMessageTypeID::isValidTable( kArrTypeInGame ) );
    static_assert( NetMessageTypeID::isValidTable( kArrTypeInKit ) == false );
    static_assert( NetMessageTypeID::isValidTable( kArrTypeInMatch ) == false && NetMessageTypeID::isValidTable( kArrTypeInKick ) == false ); // 판 복제 · 추방은 게임 영역이 아니다
    static_assert( NetMessageTypeID::isValidTable( kArrTypeRepeated ) == false );
    static_assert( kSnapshotTypeForTest.getValue() == NetMessageRange::kGame && kScoreTypeForTest != kSnapshotTypeForTest );
    // 정책이 다른 번호는 다른 형식이다 — 복제 타입 번호를 메시지 종류 자리에 넘기면 컴파일되지 않는다.
    static_assert( std::is_same_v<NetObjectTypeID, NetMessageTypeID> == false );
    static_assert( std::is_convertible_v<NetObjectTypeID, NetMessageTypeID> == false && std::is_constructible_v<NetObjectTypeID, uint32> == false );

    constexpr NetObjectTypeSet kPawnOnlySet{ kPawnTypeForTest };
    static_assert( kPawnOnlySet.contains( kPawnTypeForTest ) && kPawnOnlySet.contains( NetMessageChannelTestTypes::get<EnemyTestNetType>() ) == false );

    // 받는 모음은 줄의 받는 쪽에서 나온다. 다른 쪽의 번호(2)는 들지 않는다.
    constexpr NetObjectTypeSet kSnapshotSet = NetMessageChannelTestTypes::makeReceivedSet<NetMessageChannelTestReceiver::Snapshot>();
    static_assert( kSnapshotSet.contains( kPawnTypeForTest ) && kSnapshotSet.contains( NetMessageChannelTestTypes::get<GimmickTestNetType>() ) );
    static_assert( kSnapshotSet.contains( NetMessageChannelTestTypes::get<EnemyTestNetType>() ) == false );
} // namespace

/**
 * @brief [NetMessageChannelTest] 와이어에서 읽은 번호는 모음(`NetObjectTypeSet`)에 든 것만 번호가 되고, 표에 있어도 모음에 없거나 범위 밖인 번호는 거절된다
 */
SW_TEST_CASE( NetMessageChannelTest, WireTypeOutsideSetIsRefused )
{
    const NetObjectTypeSet          types{ kPawnTypeForTest, NetMessageChannelTestTypes::get<GimmickTestNetType>() };
    const optional<NetObjectTypeID> pawn = types.tryFromWire( 1u );
    SW_REQUIRE_TRUE( pawn.has_value() );
    SW_EXPECT_TRUE( *pawn == kPawnTypeForTest );
    SW_EXPECT_TRUE( types.tryFromWire( 255u ).has_value() );
    SW_EXPECT_FALSE( types.tryFromWire( 2u ).has_value() ); // 표에는 있지만 이 수신자가 받지 않는다
    SW_EXPECT_FALSE( types.tryFromWire( 0u ).has_value() );
    SW_EXPECT_FALSE( types.tryFromWire( 256u ).has_value() );
    SW_EXPECT_FALSE( types.tryFromWire( 0xFFFFFFFFu ).has_value() );
}

/**
 * @brief [NetMessageChannelTest] 표에서 꺼낸 메시지 종류로 등록 · 쓰기 · 읽기가 왕복하고, 첫 바이트가 그 종류다. 등록하지 않은 종류로 읽으면 SchemaMismatch 다
 */
SW_TEST_CASE( NetMessageChannelTest, MessageTypeFromTableRoundTrips )
{
    NetMessageChannel channel;
    SW_REQUIRE_TRUE( channel.registerMessage<LayoutSampleStat>( kSnapshotTypeForTest ) );
    NetEndpointDesc sealedSettings;
    SW_REQUIRE_TRUE( channel.seal( NetEndpointDesc{}, sealedSettings ) );

    LayoutSampleStat sent;
    sent._health = 321;
    NetMessageWriter writer;
    SW_REQUIRE_TRUE( channel.writeMessage( kSnapshotTypeForTest, sent, writer ) );
    const vector<uint8>& bytes = NetMessageWriterTestAccess::getBytes( writer );
    SW_REQUIRE_TRUE( bytes.empty() == false );
    SW_EXPECT_EQUAL( static_cast<uint32>( bytes[0] ), static_cast<uint32>( kSnapshotTypeForTest.getValue() ) );

    const NetMessageTypeSet          types{ kSnapshotTypeForTest, kScoreTypeForTest };
    BitReader                        reader( bytes.data(), static_cast<int32>( bytes.size() ) );
    const optional<NetMessageTypeID> type = NetMessageChannel::readType( types, reader );
    SW_REQUIRE_TRUE( type.has_value() );
    SW_EXPECT_TRUE( *type == kSnapshotTypeForTest );
    LayoutSampleStat received;
    SW_REQUIRE_TRUE( channel.readMessage( *type, reader, received ) == LayoutReadResult::Ok );
    SW_EXPECT_EQUAL( received._health, 321 );

    BitReader otherReader( bytes.data(), static_cast<int32>( bytes.size() ) );
    SW_REQUIRE_TRUE( NetMessageChannel::readType( types, otherReader ).has_value() );
    SW_EXPECT_LOG( "NetMessageChannel.MessageTypeXNot" );
    SW_EXPECT_TRUE( channel.readMessage( kScoreTypeForTest, otherReader, received ) == LayoutReadResult::SchemaMismatch );
}

/**
 * @brief [NetMessageChannelTest] 첫 바이트가 수신 모음에 없는 종류(표에는 있어도 받지 않는 종류 · 표 밖 번호)거나 비었으면 오류 로그와 함께 거절된다
 */
SW_TEST_CASE( NetMessageChannelTest, UnknownMessageTypeIsRefused )
{
    const NetMessageTypeSet snapshotOnly{ kSnapshotTypeForTest };
    const uint8             arrScore[]   = { static_cast<uint8>( kScoreTypeForTest.getValue() ) };
    const uint8             arrOutside[] = { 0x40 };
    BitReader               scoreReader( arrScore, 1 );
    BitReader               outsideReader( arrOutside, 1 );
    BitReader               emptyReader( arrScore, 0 );
    SW_EXPECT_LOG( "NetMessageChannel.UnknownMessageType" );
    SW_EXPECT_FALSE( NetMessageChannel::readType( snapshotOnly, scoreReader ).has_value() );
    SW_EXPECT_LOG( "NetMessageChannel.UnknownMessageType" );
    SW_EXPECT_FALSE( NetMessageChannel::readType( snapshotOnly, outsideReader ).has_value() );
    SW_EXPECT_LOG( "NetMessageChannel.MessageTypeTruncated" );
    SW_EXPECT_FALSE( NetMessageChannel::readType( snapshotOnly, emptyReader ).has_value() );
}

/**
 * @brief [NetMessageChannelTest] 같은 복제 객체 타입 번호에 복제 스키마가 다른 빌드는 핸드셰이크에서 VersionMismatch 로 거절되고, 같은 스키마는 붙는다
 * @details 칸 순서 · 범위가 다른 빌드가 조용히 어긋난 바이트를 읽던 자리다(Godot `SceneReplicationConfig` 처럼 해시가 없으면 그렇다). 전역 세션 길(`computeSchemaHash` →
 *          `NetSessionSubsystem::combineWireContent`)도 같은 값을 가른다.
 */
SW_TEST_CASE( NetMessageChannelTest, ReplicatedSchemaMismatchIsRefusedAtHandshake )
{
    NetMessageChannel current;
    NetMessageChannel same;
    NetMessageChannel other;
    SW_REQUIRE_TRUE( current.registerReplicatedTypes( PawnOnlyTypesForTest<ReplicatedLayoutSample>{} ) );
    SW_REQUIRE_TRUE( same.registerReplicatedTypes( PawnOnlyTypesForTest<ReplicatedLayoutSample>{} ) );
    SW_REQUIRE_TRUE( other.registerReplicatedTypes( PawnOnlyTypesForTest<PropertyRoleSubject>{} ) ); // 같은 번호, 다른 칸
    SW_EXPECT_EQUAL( current.computeSchemaHash(), same.computeSchemaHash() );
    SW_EXPECT_TRUE( current.computeSchemaHash() != other.computeSchemaHash() );
    SW_EXPECT_EQUAL( NetMessageChannel{}.computeSchemaHash(), uint64{ 0 } ); // 등록이 없으면 와이어 버전이 바뀌지 않는다

    NetSessionWireContent currentContent;
    currentContent._replicatedSchemaHash = current.computeSchemaHash();
    NetSessionWireContent otherContent;
    otherContent._replicatedSchemaHash = other.computeSchemaHash();
    SW_EXPECT_TRUE( NetSessionSubsystemTestAccess::combineWireContent( 7u, currentContent ) != NetSessionSubsystemTestAccess::combineWireContent( 7u, otherContent ) );
    SW_EXPECT_EQUAL( NetSessionSubsystemTestAccess::combineWireContent( 7u, NetSessionWireContent{} ), 7u );

    NetEndpointDesc baseSettings;
    NetEndpointDesc serverSettings;
    NetEndpointDesc sameSettings;
    NetEndpointDesc otherSettings;
    SW_REQUIRE_TRUE( current.seal( baseSettings, serverSettings ) );
    SW_REQUIRE_TRUE( same.seal( baseSettings, sameSettings ) );
    SW_REQUIRE_TRUE( other.seal( baseSettings, otherSettings ) );
    SW_EXPECT_EQUAL( serverSettings._wireVersion, sameSettings._wireVersion );
    SW_EXPECT_TRUE( serverSettings._wireVersion != otherSettings._wireVersion );

    LoopbackNetwork network;
    NetEndpoint     server;
    NetEndpoint     sameClient;
    NetEndpoint     otherClient;
    SW_REQUIRE_TRUE( server.initialize( network.createEndpoint( 4100 ), serverSettings ) );
    SW_REQUIRE_TRUE( sameClient.initialize( network.createEndpoint( 5101 ), sameSettings ) );
    SW_REQUIRE_TRUE( otherClient.initialize( network.createEndpoint( 5102 ), otherSettings ) );
    SW_REQUIRE_TRUE( server.listen() );
    SW_REQUIRE_TRUE( sameClient.connect( NetConnectDesc{ NetAddress::makeLoopback( 4100 ) } ) );
    SW_REQUIRE_TRUE( otherClient.connect( NetConnectDesc{ NetAddress::makeLoopback( 4100 ) } ) );
    MonotonicNanoseconds time = MonotonicNanoseconds{};
    SW_EXPECT_LOG( "Net.ConnectionRefused" );
    SW_EXPECT_LOG( "Net.ServerRefused" );
    for ( int32 frame = 0; frame < 20; ++frame )
    {
        time += Duration::fromSeconds( 1 ) / 60;
        server.update( time );
        sameClient.update( time );
        otherClient.update( time );
    }
    SW_EXPECT_TRUE( sameClient.getConnectionState( 0 ) == NetConnectionState::Connected );
    vector<NetEndpointEvent> listEvent;
    test::NetInboundReader{ otherClient }.takeEvents( listEvent );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listEvent.size() );
    SW_EXPECT_TRUE( listEvent[0]._reason == NetDisconnectReason::VersionMismatch );

    // 확인한 채널 안에서는 복제 칸만 오가고, 등록하지 않은 형식으로 읽으면 SchemaMismatch 다.
    ReplicatedLayoutSample sent;
    sent._health = 9;
    BitWriter writer;
    SW_REQUIRE_TRUE( current.writeReplicated( kPawnTypeForTest, sent, writer ) );
    const vector<uint8>    bytes = writer.releaseBytes();
    ReplicatedLayoutSample received;
    BitReader              reader( bytes.data(), static_cast<int32>( bytes.size() ) );
    SW_REQUIRE_TRUE( same.readReplicated( kPawnTypeForTest, reader, received, nullptr ) == LayoutReadResult::Ok );
    SW_EXPECT_EQUAL( received._health, 9 );
    PropertyRoleSubject wrongType;
    BitReader           wrongReader( bytes.data(), static_cast<int32>( bytes.size() ) );
    SW_EXPECT_LOG( "NetMessageChannel.MessageTypeXNot" );
    SW_EXPECT_TRUE( current.readReplicated( kPawnTypeForTest, wrongReader, wrongType, nullptr ) == LayoutReadResult::SchemaMismatch );
}

/**
 * @brief [NetMessageChannelTest] 표를 통째로 등록하면 줄마다 하나씩 등록한 것과 와이어 버전이 같다(상태가 void 인 줄은 올리지 않는다)
 */
SW_TEST_CASE( NetMessageChannelTest, TypeTableRegistersEveryStateRow )
{
    NetMessageChannel table;
    NetMessageChannel single;
    SW_REQUIRE_TRUE( table.registerReplicatedTypes( NetMessageChannelTestTypes{} ) );
    SW_REQUIRE_TRUE( single.registerReplicatedTypes( EnemyOnlyTypesForTest{} ) );
    SW_EXPECT_TRUE( table.computeSchemaHash() != single.computeSchemaHash() );
    SW_REQUIRE_TRUE( single.registerReplicatedTypes( PawnOnlyTypesForTest<ReplicatedLayoutSample>{} ) );
    SW_EXPECT_EQUAL( table.computeSchemaHash(), single.computeSchemaHash() );
}

/**
 * @brief [NetMessageChannelTest] 라이브 객체에 받은 복제 상태는 값이 바뀐 칸의 RepNotify 만 읽은 뒤에 부른다 — 이전 값을 받는 함수에는 읽기 전 값이, 바뀌지 않은 칸은 부르지 않는다
 */
SW_TEST_CASE( NetMessageChannelTest, ReplicatedReadCallsRepNotifyOfChangedProperties )
{
    NetMessageChannel channel;
    SW_REQUIRE_TRUE( channel.registerReplicatedTypes( PawnOnlyTypesForTest<PropertyRoleSubject>{} ) );
    NetEndpointDesc sealedSettings;
    SW_REQUIRE_TRUE( channel.seal( NetEndpointDesc{}, sealedSettings ) );

    PropertyRoleSubject sent;
    sent._health = 40;
    BitWriter firstWriter;
    SW_REQUIRE_TRUE( channel.writeReplicated( kPawnTypeForTest, sent, firstWriter ) );
    const vector<uint8> firstBytes = firstWriter.releaseBytes();

    PropertyRoleSubject live; // _health 100 · _team 0 에서 시작한다
    BitReader           firstReader( firstBytes.data(), static_cast<int32>( firstBytes.size() ) );
    SW_REQUIRE_TRUE( channel.readReplicated( kPawnTypeForTest, firstReader, live, nullptr ) == LayoutReadResult::Ok );
    SW_EXPECT_EQUAL( 40, live._health );
    SW_EXPECT_EQUAL( 100, live._oldHealthSeen ); // 바뀐 칸은 이전 값과 함께
    SW_EXPECT_EQUAL( 0, live._teamNotifyCount ); // 바뀌지 않은 칸은 부르지 않는다

    sent._team = 2; // 체력은 그대로
    BitWriter secondWriter;
    SW_REQUIRE_TRUE( channel.writeReplicated( kPawnTypeForTest, sent, secondWriter ) );
    const vector<uint8> secondBytes = secondWriter.releaseBytes();
    BitReader           secondReader( secondBytes.data(), static_cast<int32>( secondBytes.size() ) );
    SW_REQUIRE_TRUE( channel.readReplicated( kPawnTypeForTest, secondReader, live, nullptr ) == LayoutReadResult::Ok );
    SW_EXPECT_EQUAL( 1, live._teamNotifyCount );
    SW_EXPECT_EQUAL( 100, live._oldHealthSeen ); // 체력 알림은 다시 불리지 않았다(불렸다면 40)
}

SW_TEST_FILE_END()
