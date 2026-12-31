#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/NetSnapshot.h"
#include "Game/Framework/Kits/Feature/Network/NetClientServer/RemotePawnTable.h"
#include "Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationClient.h"
#include "Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationServer.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Layout/LayoutBitReport.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"
#include "Unit/Foundation/Network/NetTestUtil.h"
#include "Unit/Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationServerTestAccess.h"
#include "Unit/Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationTestFixture.h"

#include <type_traits>

SW_TEST_FILE_BEGIN( TestNetSnapshotRevision )

// 복제 객체 상태 판 번호 — 서버는 바뀐 복제 객체에만 새 판을 주고, 연결별 보낸 기록은 (복제 객체, 판)만 들며, 델타는 판이 바뀐 복제 객체의 바뀐 조각만 싣는다.

using namespace sw;

namespace
{
    struct NetSnapshotRevisionTestInternal
    {
        static constexpr NetObjectTypeID kFirstType = test::ReplicationTestTypeTable::get<test::FirstTestNetType>();

        static NetObjectState makeNetObject( uint32 netObjectID, uint8 value, uint64 revision )
        {
            NetObjectState netObject{ {}, netObjectID, kFirstType };
            netObject._buffer.assign( 4, value );
            netObject._revision = revision;
            return netObject;
        }

        static vector<uint8> makeBytes( uint8 value, size_t count ) { return vector<uint8>( count, value ); }

        static uint64 findRevision( const ReplicationServer& server, uint32 netObjectID )
        {
            const NetObjectState* pNetObject = test::ReplicationTestAccess::readWorld( server ).findNetObject( netObjectID );
            return pNetObject != nullptr ? pNetObject->_revision : 0u;
        }
    };

    /** @brief 서버 하나와 클라이언트 하나를 루프백으로 잇고, 클라이언트가 받은 스냅샷 메시지의 바이트 수를 셉니다. */
    struct NetSnapshotRevisionTestFixture : test::ReplicationTestFixture
    {
        size_t _receivedBytes{ 0 }; ///< 마지막 `pollUntilDelivered` 동안 클라이언트가 받은 바이트

        NetSnapshotRevisionTestFixture()
            : ReplicationTestFixture{ 11u, 4300, 4400 }
        {
        }

        /** @brief 판의 `pollUntilDelivered` 를 가린다 — 같은 8 걸음에 클라이언트가 받은 바이트를 센다. */
        void pollUntilDelivered()
        {
            _receivedBytes = 0;
            _cluster.deliver( [this]( int32 connectionID, const SecretBuffer& buffer, NetChannelType )
            { (void)test::NetTestUtil::dispatchTo( _server, connectionID, buffer ); }, [this]( const SecretBuffer& buffer, NetChannelType )
            {
                _receivedBytes += buffer.size();
                (void)test::NetTestUtil::dispatchTo( _client, 0, buffer );
            }, 8 );
        }

        /** @brief 복제 객체 열 개(id 1~10, 32 바이트)를 싣고 보냅니다. @p changedNetObjectID 만 값이 @p changedValue 입니다(0 이면 바뀐 것 없음). */
        void sendTick( uint32 tick, uint32 changedNetObjectID, uint8 changedValue )
        {
            _server.beginTick( tick );
            for ( uint32 netObjectID = 1; netObjectID <= 10; ++netObjectID )
            {
                const uint8 value = netObjectID == changedNetObjectID ? changedValue : static_cast<uint8>( netObjectID );
                _server.setNetObject( netObjectID, test::ReplicationTestTypeTable::get<test::GimmickTestNetType>(), NetSnapshotRevisionTestInternal::makeBytes( value, 32 ) );
            }
            _server.endTick();
            _server.sendSnapshots();
            pollUntilDelivered();
        }
    };

    /** @brief 클라이언트가 세운 남의 폰 하나입니다(`RemotePawnTable` 의 항목 — 세운 횟수만 센다). */
    struct OutageRemote
    {
        uint32 _netObjectID{ 0 };
        uint32 _spawnCount{ 0 };
    };

    /**
     * @brief 보낸 기록이 짧고(4 틱) 예산이 복제 객체 열 개(32 바이트씩)를 한 번에 못 싣는 서버와, 그 클라이언트의 남의 폰 표입니다.
     * @details 확인이 기록보다 오래 끊기면 서버가 기준 없는 본문을 예산만큼만 싣는다 — 관련 객체가 예산보다 많은 판(MMO)이 확인 2.1 초 끊김마다 겪는 꼴을 틱 몇 개로 만든다.
     */
    struct NetSnapshotOutageTestFixture : NetSnapshotRevisionTestFixture
    {
        static constexpr uint32 kNetObjectCount = 10;
        static constexpr int32  kHistorySize    = 4;
        static constexpr int32  kBudgetBytes    = 150;

        RemotePawnTable<OutageRemote> _table;
        uint32                        _destroyedCount;

        NetSnapshotOutageTestFixture()
            : _table{}
            , _destroyedCount{ 0 }
        {
            ReplicationServerDesc serverSettings;
            serverSettings._historySize         = kHistorySize;
            serverSettings._snapshotBudgetBytes = kBudgetBytes;
            SW_EXPECT_TRUE( _server.initialize( &_cluster.getServer(), serverSettings ) ); // 아직 아무것도 보내지 않았다 — 기본 설정을 갈아 끼운다
        }

        /** @brief 틱 하나를 싣고 보냅니다. 복제 객체 열 개가 모두 @p value 다. @p bAcksReachServer 가 false 면 클라이언트가 보낸 것(스냅샷 확인)을 서버가 받지 못한다. */
        void sendTickOfValue( uint32 tick, uint8 value, bool bAcksReachServer )
        {
            _server.beginTick( tick );
            for ( uint32 netObjectID = 1; netObjectID <= kNetObjectCount; ++netObjectID )
            {
                _server.setNetObject( netObjectID, test::ReplicationTestTypeTable::get<test::GimmickTestNetType>(), NetSnapshotRevisionTestInternal::makeBytes( value, 32 ) );
            }
            _server.endTick();
            _server.sendSnapshots();
            _cluster.deliver( [this, bAcksReachServer]( int32 connectionID, const SecretBuffer& buffer, NetChannelType )
            {
                if ( bAcksReachServer )
                    (void)test::NetTestUtil::dispatchTo( _server, connectionID, buffer );
            }, [this]( const SecretBuffer& buffer, NetChannelType )
            { (void)test::NetTestUtil::dispatchTo( _client, 0, buffer ); }, 8 );
        }

        /**
         * @brief 게임의 프레임처럼 가장 새 스냅샷의 복제 id 로 남의 폰 표를 맞춥니다(빠진 것을 거두고 새것을 세운다). 스냅샷이 없으면 아무것도 하지 않는다.
         * @details 게임은 보간 구간의 스냅샷으로 맞춘다(`ReplicationClient::collectVisibleNetObjects`) — 끊긴 뒤의 스냅샷 어느 것이 골라져도 같으려면 스냅샷마다 열 개가 모두 있어야 하고, 그것을 여기서 가장 새 것으로 본다.
         */
        void syncRemoteTable()
        {
            const NetSnapshot* pLatest = _client.getLatest();
            if ( pLatest == nullptr )
                return;
            vector<uint32> listVisible;
            for ( const NetObjectState& netObject : pLatest->_listNetObject )
            {
                listVisible.push_back( netObject._netObjectID );
            }
            _table.retainVisible( listVisible, [this]( const OutageRemote& )
            { ++_destroyedCount; } );
            for ( const uint32 netObjectID : listVisible )
            {
                (void)_table.getOrCreate( netObjectID, []( OutageRemote& added )
                { ++added._spawnCount; } );
            }
        }

        /** @brief 가장 새 스냅샷에서 이어 둔 채(`_bCarried`)인 복제 객체 수입니다. */
        size_t countCarried() const
        {
            const NetSnapshot* pLatest = _client.getLatest();
            size_t             count   = 0;
            for ( size_t index = 0; pLatest != nullptr && index < pLatest->_listNetObject.size(); ++index )
            {
                count += pLatest->_listNetObject[index]._bCarried ? 1u : 0u;
            }
            return count;
        }
    };
} // namespace

/** @brief [NetSnapshotRevisionTest] 종류 · 바이트가 같으면 판을 물려받고, 바뀌거나 지웠다 다시 만든 복제 객체는 겹치지 않는 새 판을 받는다. */
SW_TEST_CASE( NetSnapshotRevisionTest, EndTickRevisesOnlyChangedNetObjects )
{
    static constexpr NetObjectTypeID kFirst  = test::ReplicationTestTypeTable::get<test::FirstTestNetType>();
    static constexpr NetObjectTypeID kSecond = test::ReplicationTestTypeTable::get<test::SecondTestNetType>();
    ReplicationServer                server;
    SW_REQUIRE_TRUE( server.initialize( nullptr, ReplicationServerDesc{} ) );
    const auto setTick = [&server]( uint32 tick, uint8 secondValue, NetObjectTypeID secondType, bool bWithThird )
    {
        server.beginTick( tick );
        server.setNetObject( 3, kFirst, NetSnapshotRevisionTestInternal::makeBytes( 30, 8 ) );
        server.setNetObject( 2, secondType, NetSnapshotRevisionTestInternal::makeBytes( secondValue, 8 ) );
        if ( bWithThird )
            server.setNetObject( 1, kFirst, NetSnapshotRevisionTestInternal::makeBytes( 10, 8 ) );
        server.endTick();
    };
    setTick( 1, 20, kFirst, true );
    const uint64 first  = NetSnapshotRevisionTestInternal::findRevision( server, 1 );
    const uint64 second = NetSnapshotRevisionTestInternal::findRevision( server, 2 );
    const uint64 third  = NetSnapshotRevisionTestInternal::findRevision( server, 3 );
    SW_EXPECT_TRUE( first != 0 && second != 0 && third != 0 );
    SW_EXPECT_TRUE( first != second && second != third && first != third );

    setTick( 2, 21, kFirst, true ); // 2 의 바이트만 바뀐다
    SW_EXPECT_EQUAL( first, NetSnapshotRevisionTestInternal::findRevision( server, 1 ) );
    SW_EXPECT_EQUAL( third, NetSnapshotRevisionTestInternal::findRevision( server, 3 ) );
    const uint64 secondChanged = NetSnapshotRevisionTestInternal::findRevision( server, 2 );
    SW_EXPECT_TRUE( secondChanged > second );

    setTick( 3, 21, kSecond, true ); // 2 의 종류만 바뀐다
    SW_EXPECT_TRUE( NetSnapshotRevisionTestInternal::findRevision( server, 2 ) > secondChanged );

    setTick( 4, 21, kSecond, false ); // 1 이 사라진다
    SW_EXPECT_TRUE( test::ReplicationTestAccess::readWorld( server ).findNetObject( 1 ) == nullptr );
    setTick( 5, 21, kSecond, true ); // 같은 바이트로 다시 만들어도 옛 판과 겹치지 않는다
    SW_EXPECT_TRUE( NetSnapshotRevisionTestInternal::findRevision( server, 1 ) > first );
}

/**
 * @brief [NetSnapshotRevisionTest] 한 틱에 같은 id 를 두 번 넣으면 오류를 남기고 그 id 는 월드에 하나만 남는다
 * @details 음성 대조: 겹침을 보지 않으면 월드 목록에 같은 id 가 둘 남아 개수 기대가 진다.
 */
SW_TEST_CASE( NetSnapshotRevisionTest, DuplicateNetObjectIDKeepsOneState )
{
    static constexpr NetObjectTypeID kFirst = test::ReplicationTestTypeTable::get<test::FirstTestNetType>();
    ReplicationServer                server;
    SW_REQUIRE_TRUE( server.initialize( nullptr, ReplicationServerDesc{} ) );
    server.beginTick( 1 );
    server.setNetObject( 7, kFirst, NetSnapshotRevisionTestInternal::makeBytes( 10, 8 ) );
    server.setNetObject( 7, kFirst, NetSnapshotRevisionTestInternal::makeBytes( 20, 8 ) );
    server.setNetObject( 8, kFirst, NetSnapshotRevisionTestInternal::makeBytes( 30, 8 ) );
    SW_EXPECT_LOG( "ReplicationServer.DuplicateNetObject" );
    server.endTick();
    SW_EXPECT_EQUAL( size_t{ 2 }, test::ReplicationTestAccess::readWorld( server )._listNetObject.size() );
}

/** @brief [NetSnapshotRevisionTest] 델타는 기준과 판이 다른 복제 객체만 싣고, 기록은 (복제 객체, 판)만 들며, 받는 쪽은 같은 상태를 복원한다. */
SW_TEST_CASE( NetSnapshotRevisionTest, WriteDeltaSendsOnlyRevisedNetObjects )
{
    static_assert( std::is_trivially_copyable<NetSentSnapshot::ObjectRecord>::value && sizeof( NetSentSnapshot::ObjectRecord ) <= 16, "보낸 기록은 상태 바이트 없이 (복제 객체, 판)만 든다" );
    using Internal = NetSnapshotRevisionTestInternal;
    vector<NetObjectState> listWorld;
    listWorld.push_back( Internal::makeNetObject( 1, 11, 10 ) ); // 기준과 같은 판
    listWorld.push_back( Internal::makeNetObject( 2, 22, 21 ) ); // 판이 바뀌었다
    listWorld.push_back( Internal::makeNetObject( 3, 33, 30 ) ); // 새 복제 객체
    const vector<uint32> listRelevant{ 0, 1, 2 };
    const vector<int32>  listOrder{ 0, 1, 2 };
    const NetOwnerState  ownerState;
    NetSentSnapshot      baseline;
    baseline._tick = 5;
    baseline._listNetObject.push_back( NetSentSnapshot::ObjectRecord{ 10, 1 } );
    baseline._listNetObject.push_back( NetSentSnapshot::ObjectRecord{ 20, 2 } );
    baseline._listNetObject.push_back( NetSentSnapshot::ObjectRecord{ 90, 9 } ); // 사라진 복제 객체

    const NetSnapshot::DeltaSource source{ listWorld, listRelevant, listOrder, ownerState, 6, 0 };
    NetSnapshotBody      body;
    NetSentSnapshot      written;
    vector<uint8>        listCurrent;
    NetSnapshot::writeDelta( source, &baseline, 1000, body, written, listCurrent );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listCurrent.size() );
    SW_EXPECT_EQUAL( NetSnapshot::kNetObjectAlreadyCurrent, listCurrent[0] );
    SW_EXPECT_EQUAL( NetSnapshot::kNetObjectWritten, listCurrent[1] );
    SW_EXPECT_EQUAL( NetSnapshot::kNetObjectWritten, listCurrent[2] );
    SW_EXPECT_EQUAL( uint32{ 6 }, written._tick );
    SW_REQUIRE_EQUAL( size_t{ 3 }, written._listNetObject.size() );
    SW_EXPECT_TRUE( written._listNetObject[0]._netObjectID == 1 && written._listNetObject[0]._revision == 10 );
    SW_EXPECT_TRUE( written._listNetObject[1]._netObjectID == 2 && written._listNetObject[1]._revision == 21 );
    SW_EXPECT_TRUE( written._listNetObject[2]._netObjectID == 3 && written._listNetObject[2]._revision == 30 );

    // 받는 쪽: 기준(틱 5)의 바이트 위에 복원하면 서버 월드와 같다.
    NetSnapshot clientBaseline;
    clientBaseline._tick = 5;
    clientBaseline._listNetObject.push_back( Internal::makeNetObject( 1, 11, 0 ) );
    clientBaseline._listNetObject.push_back( Internal::makeNetObject( 2, 2, 0 ) );
    clientBaseline._listNetObject.push_back( Internal::makeNetObject( 9, 99, 0 ) );
    NetSnapshot restored;
    SW_REQUIRE_TRUE( NetSnapshot::readDelta( body, &clientBaseline, test::kReplicationTestTypes, restored ) == NetSnapshot::ReadResult::Ok );
    SW_EXPECT_EQUAL( uint32{ 6 }, restored._tick );
    SW_REQUIRE_EQUAL( size_t{ 3 }, restored._listNetObject.size() );
    for ( size_t index = 0; index < listWorld.size(); ++index )
    {
        SW_EXPECT_EQUAL( listWorld[index]._netObjectID, restored._listNetObject[index]._netObjectID );
        SW_EXPECT_TRUE( listWorld[index]._buffer == restored._listNetObject[index]._buffer );
    }
}

/** @brief [NetSnapshotRevisionTest] 확인한 기준이 있으면 바뀐 조각만 싣고 복원이 서버와 같다 — 여러 틱을 건너뛰어도, 크기가 바뀌면 통째로 싣는다. */
SW_TEST_CASE( NetSnapshotRevisionTest, AckedBaselineCarriesOnlyChangedChunks )
{
    NetSnapshotRevisionTestFixture fixture;
    vector<uint8>              bytes = NetSnapshotRevisionTestInternal::makeBytes( 5, 66 ); // 마지막 조각은 2 바이트다
    const auto                 send  = [&fixture, &bytes]( uint32 tick )
    {
        fixture._server.beginTick( tick );
        fixture._server.setNetObject( 1, test::ReplicationTestTypeTable::get<test::GimmickTestNetType>(), bytes );
        fixture._server.endTick();
        fixture._server.sendSnapshots();
        fixture.pollUntilDelivered();
        const NetObjectState* pNetObject = fixture._client.getLatest() != nullptr ? fixture._client.getLatest()->findNetObject( 1 ) : nullptr;
        SW_REQUIRE_NOT_NULL( pNetObject );
        SW_EXPECT_TRUE( pNetObject->_buffer == bytes );
    };
    send( 1 );
    send( 2 );
    const size_t idleBytes = fixture._receivedBytes;

    bytes[9]  = 77; // 조각 2
    bytes[65] = 78; // 마지막 조각(2 바이트)
    send( 3 );
    SW_EXPECT_TRUE( fixture._receivedBytes > idleBytes );
    SW_EXPECT_TRUE( fixture._receivedBytes < idleBytes + 16 ); // id + 마스크 17 비트 + 6 바이트와 두 길이 칸 — 통째(66 바이트)가 아니다

    // 보내지 않은 틱 사이에 다른 조각 둘이 차례로 바뀌어도 기준 뒤에 바뀐 조각을 모두 싣는다.
    bytes[0] = 1;
    fixture._server.beginTick( 4 );
    fixture._server.setNetObject( 1, test::ReplicationTestTypeTable::get<test::GimmickTestNetType>(), bytes );
    fixture._server.endTick();
    bytes[20] = 2;
    send( 5 );

    bytes.push_back( 3 ); // 크기가 바뀌면 조각으로 이을 수 없다
    send( 6 );
    SW_EXPECT_TRUE( fixture._receivedBytes > idleBytes + 60 );
}

/** @brief [NetSnapshotRevisionTest] 기준에 없는 복제 객체를 가리키는 조각은 기준을 기다리고, 기준의 크기와 맞지 않는 조각은 깨진 델타다. */
SW_TEST_CASE( NetSnapshotRevisionTest, ChunkDeltaNeedsItsBaseline )
{
    NetSnapshot baseline;
    baseline._tick = 5;
    baseline._listNetObject.push_back( NetSnapshotRevisionTestInternal::makeNetObject( 2, 9, 0 ) ); // 4 바이트 — 조각 하나
    const auto read = [&baseline]( uint32 netObjectID, uint32 chunkCount, const vector<uint8>& bytes, NetSnapshot& outRestored )
    {
        NetSnapshotBody body;
        body._tick         = 6;
        body._bHasBaseline = true;
        body._baselineTick = 5;
        NetSnapshotChunkBody chunk;
        chunk._netObjectID  = netObjectID;
        chunk._changedChunk = DynamicBitset{ chunkCount };
        chunk._changedChunk.set();
        chunk._bytes = bytes;
        body._listChunk.push_back( chunk );
        return NetSnapshot::readDelta( body, &baseline, test::kReplicationTestTypes, outRestored );
    };
    const vector<uint8> bytes{ 1, 2, 3, 4 };
    NetSnapshot         restored;
    SW_REQUIRE_TRUE( read( 2, 1, bytes, restored ) == NetSnapshot::ReadResult::Ok );
    SW_EXPECT_TRUE( restored.findNetObject( 2 )->_buffer == bytes );
    SW_EXPECT_TRUE( read( 3, 1, bytes, restored ) == NetSnapshot::ReadResult::BaselineMissing );
    SW_EXPECT_TRUE( read( 2, 0, vector<uint8>{}, restored ) == NetSnapshot::ReadResult::Malformed );
    SW_EXPECT_TRUE( read( 2, 2, vector<uint8>( 8, uint8{ 1 } ), restored ) == NetSnapshot::ReadResult::Malformed ); // 조각 수가 기준보다 많다
    SW_EXPECT_TRUE( read( 2, 1, vector<uint8>( 3, uint8{ 1 } ), restored ) == NetSnapshot::ReadResult::Malformed ); // 바이트가 모자란다
    SW_EXPECT_TRUE( read( 2, 1, vector<uint8>( 5, uint8{ 1 } ), restored ) == NetSnapshot::ReadResult::Malformed ); // 바이트가 남는다
}

/** @brief [NetSnapshotRevisionTest] 소유자 상태는 확인된 기준에서 바뀐 조각만 가고, 받는 쪽은 틱마다 서버가 정한 바이트 전체를 되찾는다 — 스냅샷을 잃어도, 크기가 바뀌어도. */
SW_TEST_CASE( NetSnapshotRevisionTest, OwnerStateCarriesOnlyChangedChunks )
{
    NetSnapshotRevisionTestFixture fixture;
    fixture._server.beginTick( 1 );
    fixture._server.endTick();
    fixture._server.sendSnapshots(); // 서버가 이 연결의 자리를 만든다 — 그 전에는 소유자 상태를 받지 않는다
    fixture.pollUntilDelivered();

    vector<uint8> bytes = NetSnapshotRevisionTestInternal::makeBytes( 5, 179 ); // 마지막 조각은 3 바이트다
    const auto    send  = [&fixture, &bytes]( uint32 tick, bool bDelivered )
    {
        SW_REQUIRE_TRUE( fixture._server.setOwnerState( fixture._connectionID, tick, bytes ) );
        fixture._server.beginTick( tick );
        fixture._server.endTick();
        fixture._server.sendSnapshots();
        if ( bDelivered == false )
        {
            fixture._cluster.deliver( []( int32, const SecretBuffer&, NetChannelType ) {}, []( const SecretBuffer&, NetChannelType ) {}, 8 ); // 잃은 스냅샷
            return;
        }
        fixture.pollUntilDelivered();
        const NetOwnerState* pOwnerState = fixture._client.findOwnerState();
        SW_REQUIRE_NOT_NULL( pOwnerState );
        SW_EXPECT_TRUE( pOwnerState->_buffer == bytes );
        SW_EXPECT_EQUAL( tick, pOwnerState->_inputTick );
    };
    send( 2, true );
    const size_t fullBytes = fixture._receivedBytes;
    send( 3, true );
    const size_t idleBytes = fixture._receivedBytes;
    SW_EXPECT_TRUE( fullBytes >= idleBytes + 179 - 6 ); // 바뀐 것이 없으면 마스크 45 비트(6 바이트)뿐이다

    bytes[9]   = 77; // 조각 2
    bytes[178] = 78; // 마지막 조각(3 바이트)
    send( 4, true );
    SW_EXPECT_TRUE( fixture._receivedBytes >= idleBytes + 7 );
    SW_EXPECT_TRUE( fixture._receivedBytes <= idleBytes + 8 );

    bytes[40] = 1;
    send( 5, false );
    bytes[80] = 2;
    send( 6, true ); // 잃은 틱에 바뀐 조각도 기준(틱 4)에서 바뀐 것이라 함께 간다

    bytes.push_back( 3 ); // 크기가 바뀌면 통째다
    send( 7, true );
    SW_EXPECT_TRUE( fixture._receivedBytes > idleBytes + 170 );
}

/** @brief [NetSnapshotRevisionTest] 소유자 상태의 조각이 기준의 크기와 맞지 않거나 기준 없는 본문에 실리면 깨진 델타다. */
SW_TEST_CASE( NetSnapshotRevisionTest, OwnerChunksNeedTheirBaseline )
{
    NetSnapshot baseline;
    baseline._tick                = 5;
    baseline._ownerState._buffer  = vector<uint8>{ 9, 9, 9, 9, 9, 9 }; // 조각 둘(4 · 2 바이트)
    baseline._ownerState._bPresent = true;
    const auto read = [&baseline]( bool bHasBaseline, uint32 chunkCount, const vector<uint8>& bytes, NetSnapshot& outRestored )
    {
        NetSnapshotBody body;
        body._tick              = 6;
        body._bHasBaseline      = bHasBaseline;
        body._baselineTick      = bHasBaseline ? 5u : 0u;
        body._ownerState        = NetOwnerState{ bytes, 4, true };
        body._ownerChangedChunk = DynamicBitset{ chunkCount };
        if ( chunkCount > 0 )
            body._ownerChangedChunk.set( chunkCount - 1 );
        return NetSnapshot::readDelta( body, &baseline, test::kReplicationTestTypes, outRestored );
    };
    const vector<uint8> lastChunk{ 1, 2 };
    const vector<uint8> mergedBytes{ 9, 9, 9, 9, 1, 2 };
    NetSnapshot         restored;
    SW_REQUIRE_TRUE( read( true, 2, lastChunk, restored ) == NetSnapshot::ReadResult::Ok );
    SW_EXPECT_TRUE( restored._ownerState._buffer == mergedBytes );
    SW_EXPECT_EQUAL( uint32{ 4 }, restored._ownerState._inputTick );
    SW_REQUIRE_TRUE( read( false, 0, lastChunk, restored ) == NetSnapshot::ReadResult::Ok ); // 마스크가 없으면 통째다
    SW_EXPECT_TRUE( restored._ownerState._buffer == lastChunk );

    SW_EXPECT_TRUE( read( false, 2, lastChunk, restored ) == NetSnapshot::ReadResult::Malformed );          // 기준이 없다고 말하고 조각을 실었다
    SW_EXPECT_TRUE( read( true, 1, vector<uint8>( 4, uint8{ 1 } ), restored ) == NetSnapshot::ReadResult::Malformed ); // 조각 수가 기준보다 적다
    SW_EXPECT_TRUE( read( true, 3, vector<uint8>( 4, uint8{ 1 } ), restored ) == NetSnapshot::ReadResult::Malformed ); // 조각 수가 기준보다 많다
    SW_EXPECT_TRUE( read( true, 2, vector<uint8>( 1, uint8{ 1 } ), restored ) == NetSnapshot::ReadResult::Malformed ); // 바이트가 모자란다
    SW_EXPECT_TRUE( read( true, 2, vector<uint8>( 3, uint8{ 1 } ), restored ) == NetSnapshot::ReadResult::Malformed ); // 바이트가 남는다
    baseline._ownerState._buffer.clear();
    SW_EXPECT_TRUE( read( true, 1, vector<uint8>( 4, uint8{ 1 } ), restored ) == NetSnapshot::ReadResult::Malformed ); // 기준에 소유자 상태가 없다
}

/** @brief [NetSnapshotRevisionTest] 스냅샷 본문의 비트를 칸마다 센다 — 빈 본문의 머리와, 복제 객체 하나가 통째 · 조각으로 실릴 때 더하는 비트. */
SW_TEST_CASE( NetSnapshotRevisionTest, SnapshotBitsByField )
{
    const expected<const LayoutSchema*> schema = LayoutSerializer::findSchema<NetSnapshotBody>();
    SW_REQUIRE_TRUE( schema.has_value() );
    NetSnapshotBody             body;
    const test::LayoutBitReport empty = test::LayoutBitReport::make( **schema, body );
    empty.log( "NetSnapshotBody(empty)" );
    SW_EXPECT_EQUAL( 8 + 8 + 1, empty.computeTotalBits( "_ownerState" ) );                          // 길이 · 입력 틱 · 있음
    SW_EXPECT_EQUAL( 7, empty.computeTotalBits( "_ownerChangedChunk" ) );                           // 조각 수만
    SW_EXPECT_EQUAL( 8 + 1 + 1 + 8 + 8 + 17 + 7 + 3 * 10, empty.computeTotalBits( {} ) );           // 틱이 128 부터 가변 정수마다 8 비트씩 는다

    NetSnapshotChunkBody chunk;
    chunk._netObjectID  = 9;
    chunk._changedChunk = DynamicBitset{ 4 };
    chunk._changedChunk.set( 0 );
    chunk._bytes.assign( 4, uint8{ 1 } );
    body._listFull.push_back( NetSnapshotObjectBody{ 5, 2, vector<uint8>( 13, uint8{ 3 } ) } );
    body._listChunk.push_back( chunk );
    const test::LayoutBitReport filled = test::LayoutBitReport::make( **schema, body );
    filled.log( "NetSnapshotBody(13 byte object: full + one chunk)" );
    SW_EXPECT_EQUAL( 10 + 8 + 8 + 8 + 13 * 8, filled.computeTotalBits( "_listFull" ) );      // 목록 길이 · id · 종류 · 바이트 수 · 상태
    SW_EXPECT_EQUAL( 10 + 8 + 7 + 4 + 8 + 4 * 8, filled.computeTotalBits( "_listChunk" ) ); // 목록 길이 · id · 조각 수 · 마스크 · 바이트 수 · 조각
}

/** @brief [NetSnapshotRevisionTest] 스냅샷 · 입력 본문은 비어도 가득 차도 그대로 오가고, 상한을 넘으면 쓰지 못하며, 잘림 · 남는 바이트 · 틱이 감기는 입력은 거절한다. */
SW_TEST_CASE( NetSnapshotRevisionTest, BodiesAreStrict )
{
    using Message = NetClientServerMessage;
    test::NetBodyTestUtil::expectStrict<Message::Table::MessageOf<NetClientServerSnapshotMessage>>( NetSnapshotBody{} );
    test::NetBodyTestUtil::expectStrict<Message::Table::MessageOf<NetClientServerInputMessage>>( NetInputBody{} );
    test::NetBodyTestUtil::expectStrict<Message::Table::MessageOf<NetClientServerSnapshotAckMessage>>( NetSnapshotAckBody{ 70000 } );
    NetSnapshotBody snapshot;
    snapshot._tick                  = 300;
    snapshot._bHasBaseline          = true;
    snapshot._baselineTick          = 299;
    snapshot._firstMissingInputTick = 1234;
    snapshot._ownerState            = NetOwnerState{ vector<uint8>( 40, uint8{ 7 } ), 1233, true };
    snapshot._ownerChangedChunk     = DynamicBitset{ static_cast<uint32>( NetSnapshotChunkBody::kMaxChunkCount ) };
    snapshot._ownerChangedChunk.set( 1 );
    snapshot._listRemoved = vector<uint32>{ 1, 200, 70000 };
    snapshot._listFull.push_back( NetSnapshotObjectBody{ 5, 2, vector<uint8>( 255, uint8{ 3 } ) } );
    NetSnapshotChunkBody chunk;
    chunk._netObjectID  = 9;
    chunk._changedChunk = DynamicBitset{ static_cast<uint32>( NetSnapshotChunkBody::kMaxChunkCount ) };
    chunk._changedChunk.set( 63 );
    chunk._bytes = vector<uint8>{ 1, 2, 3 };
    snapshot._listChunk.push_back( chunk );
    test::NetBodyTestUtil::expectStrict<Message::Table::MessageOf<NetClientServerSnapshotMessage>>( snapshot );
    NetInputBody input;
    input._firstTick = 42;
    input._listInput.assign( static_cast<size_t>( NetInputBody::kMaxInputCount ), NetInputItemBody{ vector<uint8>{ 1, 2 } } );
    test::NetBodyTestUtil::expectStrict<Message::Table::MessageOf<NetClientServerInputMessage>>( input );

    SW_EXPECT_LOG( "Net.MessageBodyOutOfRange" );
    input._listInput.emplace_back();
    test::NetBodyTestUtil::expectWriteRefused<Message::Table::MessageOf<NetClientServerInputMessage>>( input );
    input._listInput.assign( 1, NetInputItemBody{ vector<uint8>( 256, uint8{ 0 } ) } );
    test::NetBodyTestUtil::expectWriteRefused<Message::Table::MessageOf<NetClientServerInputMessage>>( input );
    snapshot._ownerChangedChunk.push_back( true );
    test::NetBodyTestUtil::expectWriteRefused<Message::Table::MessageOf<NetClientServerSnapshotMessage>>( snapshot );
    snapshot._ownerChangedChunk.resize( 1 );
    snapshot._listFull[0]._state.push_back( 0 );
    test::NetBodyTestUtil::expectWriteRefused<Message::Table::MessageOf<NetClientServerSnapshotMessage>>( snapshot );
    snapshot._listFull.clear();
    snapshot._listRemoved.assign( static_cast<size_t>( NetSnapshotBody::kMaxListedObjects ) + 1, 1u );
    test::NetBodyTestUtil::expectWriteRefused<Message::Table::MessageOf<NetClientServerSnapshotMessage>>( snapshot );

    // 마지막 틱이 틱의 범위를 넘는 입력 — 값 하나하나는 범위 안이라 쓰이지만 읽는 쪽 검사가 막는다.
    NetInputBody wrapped;
    wrapped._firstTick = 0xFFFFFFFEu;
    wrapped._listInput.resize( 2 );
    const vector<uint8> bytes = test::NetBodyTestUtil::write<Message::Table::MessageOf<NetClientServerInputMessage>>( wrapped );
    NetInputBody        received;
    SW_EXPECT_FALSE( test::NetBodyTestUtil::read<Message::Table::MessageOf<NetClientServerInputMessage>>( bytes, bytes.size(), received ) );
}

/** @brief [NetSnapshotRevisionTest] 입력 묶음은 오래된 것부터 메시지 상한까지 담고, 확인이 오르면 나머지가 이어 실린다. */
SW_TEST_CASE( NetSnapshotRevisionTest, BundledInputsStartWithTheOldest )
{
    NetInputSendWindow window;
    window.initialize( NetClientServerMessage::kMaxInputCount, NetClientServerMessage::kInputFormat );
    const vector<uint8> big( 200, uint8{ 3 } );
    for ( uint32 tick = 0; tick < 10; ++tick )
    {
        SW_REQUIRE_TRUE( window.tryAppend( tick, big.data(), static_cast<int32>( big.size() ) ) );
    }
    uint32 sentEnd = 0;
    int32  rounds  = 0;
    for ( ; rounds < 5 && sentEnd < 10; ++rounds )
    {
        const NetInputBody body = NetInputBody::make( window );
        SW_EXPECT_EQUAL( sentEnd, body._firstTick );
        SW_REQUIRE_TRUE( 3 <= body._listInput.size() || body._firstTick + body._listInput.size() == 10u );
        const size_t messageBytes = test::NetBodyTestUtil::write<NetClientServerMessage::Table::MessageOf<NetClientServerInputMessage>>( body ).size() + 2; // 종류 · 세대 바이트
        SW_EXPECT_TRUE( messageBytes <= static_cast<size_t>( NetConnection::kMaxSingleMessageSize ) );
        sentEnd += static_cast<uint32>( body._listInput.size() );
        window.acknowledge( sentEnd );
    }
    SW_EXPECT_EQUAL( 10u, sentEnd );
    SW_EXPECT_TRUE( rounds > 1 );
}

/** @brief [NetSnapshotRevisionTest] 통째로 실린 복제 객체의 타입 번호는 받는 모음을 지나야 한다 — 표에 없는 번호 · 모음에 없는 번호는 오류와 함께 깨진 델타다. */
SW_TEST_CASE( NetSnapshotRevisionTest, FullNetObjectRejectsUnknownType )
{
    const auto read = []( uint32 wireTypeID, const NetObjectTypeSet& acceptedTypes, NetSnapshot& outRestored )
    {
        NetSnapshotBody body;
        body._tick = 1;
        body._listFull.push_back( NetSnapshotObjectBody{ 5, wireTypeID, vector<uint8>{ 1, 2 } } );
        return NetSnapshot::readDelta( body, nullptr, acceptedTypes, outRestored );
    };
    constexpr NetObjectTypeID kGimmick = test::ReplicationTestTypeTable::get<test::GimmickTestNetType>();
    NetSnapshot               restored;
    SW_REQUIRE_TRUE( read( kGimmick.getValue(), test::kReplicationTestTypes, restored ) == NetSnapshot::ReadResult::Ok );
    const NetObjectState* pNetObject = restored.findNetObject( 5 );
    SW_REQUIRE_NOT_NULL( pNetObject );
    SW_EXPECT_TRUE( pNetObject->_typeID == kGimmick );

    SW_EXPECT_LOG( "NetSnapshot.UnknownNetObjectType" );
    SW_EXPECT_TRUE( read( 5u, test::kReplicationTestTypes, restored ) == NetSnapshot::ReadResult::Malformed ); // 표에 없는 번호
    SW_EXPECT_LOG( "NetSnapshot.UnknownNetObjectType" );
    SW_EXPECT_TRUE( read( kGimmick.getValue(), NetObjectTypeSet{ test::kArrIndexedTestType[0] }, restored ) == NetSnapshot::ReadResult::Malformed ); // 표에는 있지만 받지 않는 번호

    NetSnapshotBody twice; // 새 복제 객체 하나를 두 번 실은 메시지
    twice._listFull.assign( 2, NetSnapshotObjectBody{ 5, kGimmick.getValue(), vector<uint8>{ 1 } } );
    SW_EXPECT_TRUE( NetSnapshot::readDelta( twice, nullptr, test::kReplicationTestTypes, restored ) == NetSnapshot::ReadResult::Malformed );
}

/** @brief [NetSnapshotRevisionTest] 확인을 받은 뒤에는 확인한 틱의 기록이 기준이 되어 바뀐 복제 객체 하나만 싣는다. 아무것도 안 바뀌면 머리만 간다. */
SW_TEST_CASE( NetSnapshotRevisionTest, AckedBaselineCarriesOnlyChangedNetObject )
{
    NetSnapshotRevisionTestFixture fixture;
    fixture.sendTick( 1, 0, 0 );
    const size_t fullBytes = fixture._receivedBytes;
    SW_REQUIRE_TRUE( test::ReplicationTestAccess::hasSnapshot( fixture._client ) );
    vector<int32> listConnection;
    fixture._cluster.getServer().collectConnected( listConnection );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listConnection.size() );
    SW_EXPECT_EQUAL( uint32{ 1 }, ReplicationServerTestAccess::getAckedTick( fixture._server, listConnection.front() ) );

    fixture.sendTick( 2, 4, 200 ); // 복제 객체 4 만 바뀐다
    const size_t changedBytes = fixture._receivedBytes;
    fixture.sendTick( 3, 4, 200 ); // 바뀐 것 없음
    const size_t idleBytes = fixture._receivedBytes;
    SW_EXPECT_TRUE( changedBytes > idleBytes + 32 );             // 바뀐 복제 객체 하나의 상태가 실렸다
    SW_EXPECT_TRUE( changedBytes < idleBytes + 32 + 16 );        // 그 하나뿐이다
    SW_EXPECT_TRUE( fullBytes > idleBytes + size_t{ 10 } * 32 ); // 첫 스냅샷은 기준 없이 열 개 모두
    const NetSnapshot* pLatest = fixture._client.getLatest();
    SW_REQUIRE_NOT_NULL( pLatest );
    const NetObjectState* pChanged = pLatest->findNetObject( 4 );
    SW_REQUIRE_NOT_NULL( pChanged );
    SW_EXPECT_TRUE( pChanged->_buffer == NetSnapshotRevisionTestInternal::makeBytes( 200, 32 ) );
    SW_EXPECT_EQUAL( size_t{ 10 }, pLatest->_listNetObject.size() );
}

/** @brief [NetSnapshotRevisionTest] 예산이 소유자 상태만으로 차도 우선도가 가장 높은 복제 객체 하나는 실린다 — 막힌 회선에서 남의 폰이 굶지 않는다. */
SW_TEST_CASE( NetSnapshotRevisionTest, OneNetObjectGoesEvenWhenTheOwnerStateFillsTheBudget )
{
    using Internal = NetSnapshotRevisionTestInternal;
    vector<NetObjectState> listWorld;
    listWorld.push_back( Internal::makeNetObject( 1, 11, 10 ) );
    listWorld.push_back( Internal::makeNetObject( 2, 22, 21 ) );
    const vector<uint32> listRelevant{ 0, 1 };
    const vector<int32>  listOrder{ 1, 0 }; // 2 가 먼저다
    NetOwnerState        ownerState;
    ownerState._buffer.assign( 200, uint8{ 7 } );
    ownerState._bPresent = true;
    const NetSnapshot::DeltaSource source{ listWorld, listRelevant, listOrder, ownerState, 6, 0 };
    NetSnapshotBody      body;
    NetSentSnapshot      written;
    vector<uint8>        listCurrent;
    NetSnapshot::writeDelta( source, nullptr, 133, body, written, listCurrent );
    SW_REQUIRE_EQUAL( size_t{ 1 }, written._listNetObject.size() );
    SW_EXPECT_EQUAL( uint32{ 2 }, written._listNetObject[0]._netObjectID );
}

/**
 * @brief [NetSnapshotRevisionTest] 결함: 기준 없는 본문(확인이 보낸 기록의 링 버퍼보다 오래 끊긴 연결)이 예산에 밀려 일부만 실으면 받는 쪽이 목록을 비우고 실린 것만 남겨,
 *        못 실린 복제 객체가 사라졌다가 뒤 델타에 다시 섰다(그 사이 `RemotePawnTable::retainVisible` 이 몸을 거둔다).
 *        다 싣지 못한 본문은 그렇다고 알리고(`_bComplete`), 받는 쪽은 가진 것을 이어 두었다가 다 실린 본문에서 서버가 더는 보내지 않는 것만 거둔다
 * @details 서버에는 1 · 2 · 3 이 관련 있고, 받는 쪽은 1 · 2 · 9 를 가졌다(9 는 그 사이 서버에서 사라졌다). 첫 예산은 복제 객체 하나만 든다.
 *          변이: 받는 쪽이 `_bComplete` 를 보지 않고 비우면 첫 복원에 1 · 9 가 없다. 다 실린 본문에서 이어 둔 것을 거두지 않으면 9 가 끝까지 남는다.
 */
SW_TEST_CASE( NetSnapshotRevisionTest, PartialBaselinelessSnapshotKeepsWhatTheClientHas )
{
    using Internal = NetSnapshotRevisionTestInternal;
    vector<NetObjectState> listWorld;
    listWorld.push_back( Internal::makeNetObject( 1, 11, 10 ) );
    listWorld.push_back( Internal::makeNetObject( 2, 22, 21 ) );
    listWorld.push_back( Internal::makeNetObject( 3, 33, 30 ) );
    const vector<uint32> listRelevant{ 0, 1, 2 };
    const vector<int32>  listOrder{ 1, 2, 0 }; // 2 가 먼저다
    NetOwnerState        heavyOwnerState;      // 예산을 채워 복제 객체 하나만 실린다(첫 항목 예외)
    heavyOwnerState._buffer.assign( 200, uint8{ 7 } );
    heavyOwnerState._bPresent = true;
    const NetSnapshot::DeltaSource source{ listWorld, listRelevant, listOrder, heavyOwnerState, 6, 0 };
    NetSnapshotBody      partial;
    NetSentSnapshot      firstRecord;
    vector<uint8>        currentBytes;
    NetSnapshot::writeDelta( source, nullptr, 133, partial, firstRecord, currentBytes );
    SW_REQUIRE_EQUAL( size_t{ 1 }, firstRecord._listNetObject.size() );
    SW_EXPECT_FALSE( partial._bHasBaseline );
    SW_EXPECT_FALSE( partial._bComplete ); // 1 · 3 을 싣지 못했다

    NetSnapshot clientLatest;
    clientLatest._tick = 5;
    clientLatest._listNetObject.push_back( Internal::makeNetObject( 1, 1, 0 ) );
    clientLatest._listNetObject.push_back( Internal::makeNetObject( 2, 2, 0 ) );
    clientLatest._listNetObject.push_back( Internal::makeNetObject( 9, 99, 0 ) );
    NetSnapshot first;
    SW_REQUIRE_TRUE( NetSnapshot::readDelta( partial, &clientLatest, test::kReplicationTestTypes, first ) == NetSnapshot::ReadResult::Ok );
    SW_REQUIRE_EQUAL( size_t{ 3 }, first._listNetObject.size() ); // 1 · 2 · 9 — 못 실린 것이 남아 있다
    const NetObjectState* pCarried = first.findNetObject( 1 );
    const NetObjectState* pWritten = first.findNetObject( 2 );
    SW_REQUIRE_TRUE( pCarried != nullptr && pWritten != nullptr );
    SW_EXPECT_TRUE( pCarried->_bCarried );
    SW_EXPECT_TRUE( pCarried->_buffer == clientLatest._listNetObject[0]._buffer ); // 마지막으로 받은 값 그대로
    SW_EXPECT_FALSE( pWritten->_bCarried );
    SW_EXPECT_TRUE( pWritten->_buffer == listWorld[1]._buffer );
    NetSnapshot firstConnect; // 가진 스냅샷이 없는 받는 쪽(첫 연결)은 실린 것만 든다
    SW_REQUIRE_TRUE( NetSnapshot::readDelta( partial, nullptr, test::kReplicationTestTypes, firstConnect ) == NetSnapshot::ReadResult::Ok );
    SW_EXPECT_EQUAL( size_t{ 1 }, firstConnect._listNetObject.size() );

    // 다음 델타(기준은 첫 기록)가 나머지를 싣는다 — 관련 셋이 모두 기록에 들어 다 실린 본문이다.
    const NetOwnerState  lightOwnerState;
    const NetSnapshot::DeltaSource nextSource{ listWorld, listRelevant, listOrder, lightOwnerState, 7, 0 };
    NetSnapshotBody      rest;
    NetSentSnapshot      secondRecord;
    NetSnapshot::writeDelta( nextSource, &firstRecord, 1000, rest, secondRecord, currentBytes );
    SW_EXPECT_TRUE( rest._bHasBaseline );
    SW_EXPECT_TRUE( rest._bComplete );
    NetSnapshot second;
    SW_REQUIRE_TRUE( NetSnapshot::readDelta( rest, &first, test::kReplicationTestTypes, second ) == NetSnapshot::ReadResult::Ok );
    SW_REQUIRE_EQUAL( listWorld.size(), second._listNetObject.size() ); // 이어 둔 채 남은 9 는 거뒀다
    for ( size_t index = 0; index < listWorld.size(); ++index )
    {
        SW_EXPECT_EQUAL( listWorld[index]._netObjectID, second._listNetObject[index]._netObjectID );
        SW_EXPECT_TRUE( listWorld[index]._buffer == second._listNetObject[index]._buffer );
        SW_EXPECT_FALSE( second._listNetObject[index]._bCarried );
    }
}

/**
 * @brief [NetSnapshotRevisionTest] 확인이 보낸 기록보다 오래 끊긴 연결을 서버 · 망 · 클라이언트 · 남의 폰 표까지 한 줄로 돌린다 — 예산에 밀려 일부만 실린 기준 없는 본문이
 *        틱마다 와도 클라이언트의 남의 폰은 하나도 거둬지지 않고, 확인이 돌아오면 모두 새 값이 되며 이어 둔 표시가 내려간다
 * @details 위 케이스(`PartialBaselinelessSnapshotKeepsWhatTheClientHas`)는 쓰기 · 읽기 함수만 본다. 여기는 그 사이의 길이다: `ReplicationServer::sendSnapshot` 이 확인 틱의 기록을
 *          못 찾아 기준 없이 쓰고(`_historySize`), 메시지가 루프백 엔드포인트를 지나고, `ReplicationClient::receive` 가 가장 새 스냅샷을 넘겨 이어 두고, 표가 그 목록으로 거둔다.
 *          두 프로세스 시나리오 대신 한 프로세스에서 본다 — 이 길은 프로세스 경계에 기대는 곳이 없고(같은 `NetEndpoint` 가 소켓 대신 루프백을 탄다), 예산보다 많은 관련 객체와
 *          한 방향 끊김을 틱 단위로 정확히 만들 수 있다. 변이: 받는 쪽이 `_bComplete` 를 보지 않으면 끊긴 구간에서 스냅샷의 객체 수가 줄고 표가 거둔다.
 */
SW_TEST_CASE( NetSnapshotRevisionTest, AckOutageLongerThanTheSentHistoryKeepsEveryRemote )
{
    NetSnapshotOutageTestFixture    fixture;
    uint32 tick = 0;
    // 확인이 오가는 동안 예산(틱마다 몇 개)으로 열 개가 모두 건너간다.
    const auto hasEveryNetObject = [&fixture]
    {
        const NetSnapshot* pLatest = fixture._client.getLatest();
        return pLatest != nullptr && pLatest->_listNetObject.size() == NetSnapshotOutageTestFixture::kNetObjectCount;
    };
    for ( uint32 round = 0; round < 30 && hasEveryNetObject() == false; ++round )
    {
        fixture.sendTickOfValue( ++tick, 1, true );
    }
    SW_REQUIRE_TRUE( hasEveryNetObject() );
    fixture.syncRemoteTable();
    SW_REQUIRE_EQUAL( size_t{ NetSnapshotOutageTestFixture::kNetObjectCount }, fixture._table.getCount() );

    // 확인이 끊긴다. 객체는 틱마다 모두 바뀐다. 기록(4 틱)이 밀려난 뒤로는 서버가 기준 없이 예산만큼만 싣는다.
    const uint32 ackedBeforeOutage = ReplicationServerTestAccess::getAckedTick( fixture._server, fixture._connectionID );
    uint32       carriedTickCount  = 0;
    for ( int32 outageTick = 0; outageTick < NetSnapshotOutageTestFixture::kHistorySize + 6; ++outageTick )
    {
        ++tick;
        fixture.sendTickOfValue( tick, static_cast<uint8>( 100u + tick ), false );
        const NetSnapshot* pLatest = fixture._client.getLatest();
        SW_REQUIRE_NOT_NULL( pLatest );
        SW_EXPECT_EQUAL( tick, pLatest->_tick );                                                // 스냅샷은 계속 닿는다(끊긴 것은 확인 쪽이다)
        SW_EXPECT_EQUAL( size_t{ NetSnapshotOutageTestFixture::kNetObjectCount }, pLatest->_listNetObject.size() ); // 못 실린 것도 남아 있다
        carriedTickCount += fixture.countCarried() > 0 ? 1u : 0u;
        fixture.syncRemoteTable();
    }
    SW_EXPECT_EQUAL( ackedBeforeOutage, ReplicationServerTestAccess::getAckedTick( fixture._server, fixture._connectionID ) ); // 서버는 그동안 확인을 받지 못했다
    SW_EXPECT_TRUE( carriedTickCount > 0 );                                                                                    // 일부만 실린 기준 없는 본문이 실제로 왔다
    SW_EXPECT_EQUAL( 0u, fixture._destroyedCount );

    // 확인이 돌아온다. 값이 멈추면 몇 틱 안에 열 개가 모두 서버의 값이 되고 이어 둔 표시가 내려간다.
    constexpr uint8 kFinalValue = 200;
    const auto      hasFinalValues     = [&fixture]
    {
        const NetSnapshot* pLatest  = fixture._client.getLatest();
        bool               bFinal = pLatest != nullptr && pLatest->_listNetObject.size() == NetSnapshotOutageTestFixture::kNetObjectCount && fixture.countCarried() == 0;
        for ( size_t index = 0; bFinal && index < pLatest->_listNetObject.size(); ++index )
        {
            bFinal = pLatest->_listNetObject[index]._buffer == NetSnapshotRevisionTestInternal::makeBytes( kFinalValue, 32 );
        }
        return bFinal;
    };
    for ( uint32 round = 0; round < 30 && hasFinalValues() == false; ++round )
    {
        fixture.sendTickOfValue( ++tick, kFinalValue, true );
        fixture.syncRemoteTable();
    }
    SW_EXPECT_TRUE( hasFinalValues() );
    SW_EXPECT_TRUE( ReplicationServerTestAccess::getAckedTick( fixture._server, fixture._connectionID ) > ackedBeforeOutage );
    SW_EXPECT_EQUAL( 0u, fixture._destroyedCount ); // 끊겼다 돌아오는 내내 하나도 거두지 않았다
    SW_REQUIRE_EQUAL( size_t{ NetSnapshotOutageTestFixture::kNetObjectCount }, fixture._table.getCount() );
    for ( const OutageRemote& remote : fixture._table.getEntries() )
    {
        SW_EXPECT_EQUAL( 1u, remote._spawnCount ); // 다시 세운 것도 없다
    }
}

SW_TEST_FILE_END()
