#include "pch.h"

#define SW_TEST_INTERNAL // 상태 상한 가드(`ScopedNetStateLimit`)가 엔진 설정을 직접 바꾼다

#include "Game/Framework/Kits/Feature/Network/NetClientServer/NetSnapshot.h"
#include "Game/Framework/Kits/Feature/Network/NetClientServer/RemotePawnTable.h"
#include "Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationClient.h"
#include "Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationServer.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Layout/LayoutBitReport.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"
#include "Unit/Engine/Network/Session/ScopedNetStateLimit.h"
#include "Unit/Foundation/Network/NetTestUtil.h"
#include "Unit/Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationServerTestAccess.h"
#include "Unit/Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationTestFixture.h"

#include <limits>
#include <type_traits>

SW_TEST_FILE_BEGIN( TestNetSnapshotRevision )

// 복제 객체 상태 판 번호 — 서버는 바뀐 복제 객체에만 새 판을 주고, 연결별 보낸 기록은 (복제 객체, 판)만 들며, 델타는 판이 바뀐 복제 객체의 바뀐 조각만 싣는다.
// 큰 상태 — 메시지 하나에 들지 않는 복제 객체는 신뢰 묶음으로 먼저 가고, 배열에 원소를 끼우거나 빼도 바뀐 원소 몫만 간다.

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

        /** @brief 원소 수와, 원소마다 10 바이트(`CharacterWornItem` 한 칸의 가장 긴 꼴)인 목록 상태입니다. 원소마다 바이트가 달라 밀린 자리를 알아본다. */
        static vector<uint8> makeListBytes( const vector<uint32>& listElement )
        {
            constexpr uint32 kElementBytes = 10;
            vector<uint8>    bytes{ static_cast<uint8>( listElement.size() ), 1, 2, 3 };
            for ( const uint32 element : listElement )
            {
                for ( uint32 index = 0; index < kElementBytes; ++index )
                {
                    bytes.push_back( static_cast<uint8>( element * 37u + index * 11u + 1u ) );
                }
            }
            return bytes;
        }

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

        /** @brief 복제 객체 1 을 @p bytes 로 싣고 보냅니다. @p bDelivered 가 false 면 그 틱에 오간 것을 모두 잃습니다. */
        void sendObjectTick( uint32 tick, const vector<uint8>& bytes, bool bDelivered = true )
        {
            _server.beginTick( tick );
            _server.setNetObject( 1, test::ReplicationTestTypeTable::get<test::GimmickTestNetType>(), bytes );
            _server.endTick();
            _server.sendSnapshots();
            if ( bDelivered )
                pollUntilDelivered();
            else
                _cluster.deliver( []( int32, const SecretBuffer&, NetChannelType ) {}, []( const SecretBuffer&, NetChannelType ) {}, 8 );
        }

        /** @brief 클라이언트의 가장 새 스냅샷에 있는 복제 객체 1 입니다. 없으면 nullptr 입니다. */
        const NetObjectState* findObject() const { return _client.getLatest() != nullptr ? _client.getLatest()->findNetObject( 1 ) : nullptr; }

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

/** @brief [NetSnapshotRevisionTest] 확인한 기준이 있으면 바뀐 조각만 싣고 복원이 서버와 같다 — 여러 틱을 건너뛰어도, 크기가 바뀌어도. */
SW_TEST_CASE( NetSnapshotRevisionTest, AckedBaselineCarriesOnlyChangedChunks )
{
    NetSnapshotRevisionTestFixture fixture;
    vector<uint8>              bytes = NetSnapshotRevisionTestInternal::makeBytes( 5, 66 ); // 마지막 조각은 2 바이트다
    const auto                 send  = [&fixture, &bytes]( uint32 tick )
    {
        fixture.sendObjectTick( tick, bytes );
        const NetObjectState* pNetObject = fixture.findObject();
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
    SW_EXPECT_TRUE( fixture._receivedBytes < idleBytes + 16 ); // id + 묶음 비트 + 묶음 둘의 마스크 + 6 바이트와 길이 칸 — 통째(66 바이트)가 아니다

    // 보내지 않은 틱 사이에 다른 조각 둘이 차례로 바뀌어도 기준 뒤에 바뀐 조각을 모두 싣는다.
    bytes[0] = 1;
    fixture._server.beginTick( 4 );
    fixture._server.setNetObject( 1, test::ReplicationTestTypeTable::get<test::GimmickTestNetType>(), bytes );
    fixture._server.endTick();
    bytes[20] = 2;
    send( 5 );

    bytes.push_back( 3 ); // 길이가 바뀌어도 바뀐 조각만 간다
    send( 6 );
    SW_EXPECT_TRUE( fixture._receivedBytes > idleBytes );
    SW_EXPECT_TRUE( fixture._receivedBytes < idleBytes + 16 );
}

/**
 * @brief [NetSnapshotRevisionTest] 목록의 원소 하나를 바꾸거나 · 끝에 더하거나 · 가운데에 끼우거나 · 빼면 상태 전체가 아니라 그 원소 몫만 실리고, 클라이언트는 서버와 같은 바이트를 되찾는다
 * @details 변이: 길이 변화를 잇지 않으면(`NetStateSplice`) 더하기 · 끼우기 · 빼기가 상태 전체(300 바이트 남짓)를 다시 싣는다.
 */
SW_TEST_CASE( NetSnapshotRevisionTest, ListChangesCarryOnlyTheirElement )
{
    using Internal = NetSnapshotRevisionTestInternal;
    NetSnapshotRevisionTestFixture fixture;
    vector<uint32>                 listElement;
    for ( uint32 element = 0; element < 32; ++element )
    {
        listElement.push_back( element );
    }
    uint32     tick = 0;
    const auto send = [&fixture, &listElement, &tick]
    {
        const vector<uint8> bytes = Internal::makeListBytes( listElement );
        SW_EXPECT_TRUE( bytes.size() > size_t{ 255 } );
        fixture.sendObjectTick( ++tick, bytes );
        const NetObjectState* pNetObject = fixture.findObject();
        SW_REQUIRE_NOT_NULL( pNetObject );
        SW_EXPECT_TRUE( pNetObject->_buffer == bytes );
    };
    send();
    SW_EXPECT_TRUE( fixture._receivedBytes > size_t{ 300 } ); // 처음은 통째다
    send();
    const size_t     idleBytes       = fixture._receivedBytes;
    constexpr size_t kOneElementCost = 40; // 원소 10 바이트가 걸치는 조각 셋 · 원소 수 조각 하나 · 마스크 · 길이 변화 · 머리

    listElement[12] = 100;
    send();
    SW_EXPECT_TRUE( fixture._receivedBytes < idleBytes + kOneElementCost );
    listElement.push_back( 101 );
    send();
    SW_EXPECT_TRUE( fixture._receivedBytes < idleBytes + kOneElementCost );
    listElement.insert( listElement.begin() + 5, 102u );
    send();
    SW_EXPECT_TRUE( fixture._receivedBytes < idleBytes + kOneElementCost );
    listElement.erase( listElement.begin() + 7 );
    send();
    SW_EXPECT_TRUE( fixture._receivedBytes < idleBytes + kOneElementCost );

    // 잃은 틱에 바뀐 길이도 기준에서 차례로 이어진다.
    for ( uint32 lost = 0; lost < 3; ++lost )
    {
        listElement.insert( listElement.begin() + static_cast<ptrdiff_t>( lost * 9 ), 110u + lost );
        fixture.sendObjectTick( ++tick, Internal::makeListBytes( listElement ), false );
    }
    listElement.erase( listElement.begin() + 20 );
    send();
    SW_EXPECT_TRUE( fixture._receivedBytes < idleBytes + kOneElementCost * 3 );

    // 이어 둔 기록보다 많이 바뀌었으면 통째로 다시 받는다.
    for ( int32 lost = 0; lost <= NetStateDelta::kMaxSpliceCount; ++lost )
    {
        listElement.erase( listElement.begin() + 1 );
        fixture.sendObjectTick( ++tick, Internal::makeListBytes( listElement ), false );
    }
    send();
    SW_EXPECT_TRUE( fixture._receivedBytes > idleBytes + listElement.size() * 10 );
}

/**
 * @brief [NetSnapshotRevisionTest] 메시지 하나에 들지 않는 상태(몇 KB · 상한까지)도 클라이언트에 닿고, 그 뒤의 변경은 바뀐 원소 몫만 간다. 새 월드에서는 앞 월드의 상태를 보이지 않는다
 * @details 음성 대조: 큰 상태를 나눠 보내지 않으면 복제 객체가 끝까지 생기지 않는다. 클라이언트가 새 월드에서 묶음을 비우지 않으면 같은 순번의 옛 바이트가 보인다.
 */
SW_TEST_CASE( NetSnapshotRevisionTest, LargeStatesArriveAndKeepTheirDeltas )
{
    using Internal = NetSnapshotRevisionTestInternal;
    NetSnapshotRevisionTestFixture fixture;
    uint32                         tick            = 0;
    const auto                     sendUntilArrive = [&fixture, &tick]( const vector<uint8>& bytes )
    {
        constexpr int32 kMaxRounds = 30;
        for ( int32 round = 0; round < kMaxRounds; ++round )
        {
            fixture.sendObjectTick( ++tick, bytes );
            const NetObjectState* pNetObject = fixture.findObject();
            if ( pNetObject == nullptr )
                continue;
            SW_EXPECT_TRUE( pNetObject->_buffer == bytes ); // 보이는 순간부터 온전하다 — 반쯤 온 상태나 옛 상태를 보이지 않는다
            return;
        }
        SW_EXPECT_TRUE_MSG( false, "큰 상태가 끝내 닿지 않았다" );
    };
    const auto resetWorld = [&fixture]( uint32 generation )
    {
        fixture._client.onWorldOpened( generation );
        fixture._server.onPeerEnteredWorld( fixture._connectionID );
    };

    vector<uint32> listElement;
    for ( uint32 element = 0; element < 200; ++element )
    {
        listElement.push_back( element );
    }
    sendUntilArrive( Internal::makeListBytes( listElement ) ); // 2 KB
    fixture.sendObjectTick( ++tick, Internal::makeListBytes( listElement ) );
    const size_t idleBytes = fixture._receivedBytes;
    listElement.insert( listElement.begin() + 100, 777u );
    fixture.sendObjectTick( ++tick, Internal::makeListBytes( listElement ) );
    SW_REQUIRE_NOT_NULL( fixture.findObject() );
    SW_EXPECT_TRUE( fixture.findObject()->_buffer == Internal::makeListBytes( listElement ) );
    SW_EXPECT_TRUE( fixture._receivedBytes < idleBytes + 48 );

    resetWorld( 2 );
    sendUntilArrive( Internal::makeBytes( 9, 2000 ) );
    resetWorld( 3 );
    sendUntilArrive( Internal::makeBytes( 7, static_cast<size_t>( NetStateDelta::getMaxStateBytes() ) ) );
}

/** @brief [NetSnapshotRevisionTest] 큰 상태가 틱마다 통째로 바뀌어도 클라이언트는 멈추지 않고 새 상태를 이어 받는다 */
SW_TEST_CASE( NetSnapshotRevisionTest, LargeStateThatAlwaysChangesKeepsMoving )
{
    using Internal = NetSnapshotRevisionTestInternal;
    NetSnapshotRevisionTestFixture fixture;
    uint8                          lastValue   = 0;
    uint32                         changeCount = 0;
    for ( uint32 tick = 1; tick <= 40; ++tick )
    {
        fixture.sendObjectTick( tick, Internal::makeBytes( static_cast<uint8>( tick ), 2000 ) );
        const NetObjectState* pNetObject = fixture.findObject();
        if ( pNetObject == nullptr )
            continue;
        const uint8 value = pNetObject->_buffer[0];
        SW_EXPECT_TRUE( pNetObject->_buffer == Internal::makeBytes( value, 2000 ) ); // 두 틱이 섞이지 않는다
        SW_EXPECT_TRUE( value >= lastValue );
        changeCount += value > lastValue ? 1u : 0u;
        lastValue = value;
    }
    SW_EXPECT_TRUE( changeCount >= 5u );
}

/** @brief [NetSnapshotRevisionTest] 엔진 설정의 상한을 넘는 상태는 오류를 남기고 실리지 않으며, 다른 복제 객체는 그대로 간다. 받는 쪽도 같은 설정으로 넘는 상태를 깨진 메시지로 본다 */
SW_TEST_CASE( NetSnapshotRevisionTest, StateOverTheLimitIsReported )
{
    using Internal = NetSnapshotRevisionTestInternal;
    constexpr int32                 kLimitBytes = 2048; // 설정의 기본값이 아닌 값이라야 상수를 읽는 구현이 진다
    const test::ScopedNetStateLimit limit{ kLimitBytes };
    NetSnapshotRevisionTestFixture  fixture;
    fixture._server.beginTick( 1 );
    SW_EXPECT_LOG( "ReplicationServer.ReplicationServerNetObjectStateBytes" );
    fixture._server.setNetObject( 1, Internal::kFirstType, Internal::makeBytes( 1, static_cast<size_t>( kLimitBytes ) + 1 ) );
    fixture._server.setNetObject( 2, Internal::kFirstType, Internal::makeBytes( 2, 8 ) );
    fixture._server.endTick();
    fixture._server.sendSnapshots();
    fixture.pollUntilDelivered();
    SW_REQUIRE_NOT_NULL( fixture._client.getLatest() );
    SW_EXPECT_NULL( fixture.findObject() );
    SW_EXPECT_NOT_NULL( fixture._client.getLatest()->findNetObject( 2 ) );

    const auto receive = [&fixture]( size_t stateBytes )
    {
        NetLargeStateBody received;
        received._sequence = 1;
        received._listNetObject.push_back( NetSnapshotObjectBody{ 1, Internal::kFirstType.getValue(), Internal::makeBytes( 1, stateBytes ) } );
        return fixture._client.receive( NetMessageKey<NetClientServerLargeStateMessage>{}, NetMessageContext{}, received );
    };
    SW_EXPECT_TRUE( receive( static_cast<size_t>( kLimitBytes ) ) == NetHandleResult::Handled );
    SW_EXPECT_TRUE( receive( static_cast<size_t>( kLimitBytes ) + 1 ) == NetHandleResult::Malformed );

    SW_EXPECT_LOG( "ReplicationServer.ReplicationServerOwnerStateConnection" );
    SW_EXPECT_FALSE( fixture._server.setOwnerState( fixture._connectionID, 1, Internal::makeBytes( 1, static_cast<size_t>( NetSnapshot::kMaxInlineStateBytes ) + 1 ) ) );
}

/** @brief [NetSnapshotRevisionTest] 큰 상태는 확인된 묶음이 있을 때만 그 판으로 실리고, 받는 쪽은 자기가 든 묶음과 순번 · id 가 맞을 때만 옮긴다. 어긋난 묶음은 깨진 메시지다 */
SW_TEST_CASE( NetSnapshotRevisionTest, LargeStateNeedsItsConfirmedMessage )
{
    using Internal = NetSnapshotRevisionTestInternal;
    vector<NetObjectState> listWorld;
    listWorld.push_back( Internal::makeNetObject( 1, 11, 10 ) );
    listWorld[0]._buffer.assign( 1000, uint8{ 11 } );
    const vector<uint32>     listRelevant{ 0 };
    const vector<int32>      listOrder{ 0 };
    const NetOwnerState      ownerState;
    NetSnapshot::DeltaSource source{ listWorld, listRelevant, listOrder, ownerState, 6, 0 };
    NetSnapshotBody          body;
    NetSentSnapshot          written;
    vector<uint8>            listCurrent;
    NetSnapshot::writeDelta( source, nullptr, 1000, body, written, listCurrent );
    SW_EXPECT_EQUAL( NetSnapshot::kNetObjectNeedsLargeState, listCurrent[0] );
    SW_EXPECT_TRUE( written._listNetObject.empty() );
    SW_EXPECT_FALSE( body._bComplete ); // 받는 쪽은 가진 것을 이어 둔다
    SW_EXPECT_EQUAL( 0u, body._largeStateSequence );

    NetSentLargeState sent;
    sent._sequence = 4;
    sent._listNetObject.push_back( NetSentSnapshot::ObjectRecord{ 8, 1 } ); // 지금 판(10)보다 먼저 보낸 판이다
    source._pLargeState = &sent;
    NetSnapshot::writeDelta( source, nullptr, 1000, body, written, listCurrent );
    SW_EXPECT_EQUAL( NetSnapshot::kNetObjectWritten, listCurrent[0] );
    SW_EXPECT_EQUAL( 4u, body._largeStateSequence );
    SW_REQUIRE_EQUAL( size_t{ 1 }, written._listNetObject.size() );
    SW_EXPECT_EQUAL( uint64{ 8 }, written._listNetObject[0]._revision ); // 받는 쪽이 가질 것은 묶음의 판이다

    NetLargeStateBody held;
    held._sequence = 4;
    held._listNetObject.push_back( NetSnapshotObjectBody{ 1, Internal::kFirstType.getValue(), Internal::makeBytes( 5, 1000 ) } );
    NetSnapshot restored;
    SW_REQUIRE_TRUE( NetSnapshot::readDelta( body, nullptr, test::kReplicationTestTypes, restored, &held ) == NetSnapshot::ReadResult::Ok );
    SW_REQUIRE_NOT_NULL( restored.findNetObject( 1 ) );
    SW_EXPECT_TRUE( restored.findNetObject( 1 )->_buffer == held._listNetObject[0]._state );
    SW_EXPECT_TRUE( NetSnapshot::readDelta( body, nullptr, test::kReplicationTestTypes, restored ) == NetSnapshot::ReadResult::BaselineMissing );
    held._sequence = 5;
    SW_EXPECT_TRUE( NetSnapshot::readDelta( body, nullptr, test::kReplicationTestTypes, restored, &held ) == NetSnapshot::ReadResult::BaselineMissing );
    held._sequence                     = 4;
    held._listNetObject[0]._netObjectID = 2;
    SW_EXPECT_TRUE( NetSnapshot::readDelta( body, nullptr, test::kReplicationTestTypes, restored, &held ) == NetSnapshot::ReadResult::BaselineMissing );
    held._listNetObject[0] = NetSnapshotObjectBody{ 1, 5u, vector<uint8>{ 1 } };
    SW_EXPECT_LOG( "NetSnapshot.UnknownNetObjectType" );
    SW_EXPECT_TRUE( NetSnapshot::readDelta( body, nullptr, test::kReplicationTestTypes, restored, &held ) == NetSnapshot::ReadResult::Malformed );

    ReplicationClient client{ test::kReplicationTestTypes };
    const auto        receive = [&client]( uint32 sequence, uint32 firstID, uint32 secondID )
    {
        NetLargeStateBody received;
        received._sequence = sequence;
        received._listNetObject.push_back( NetSnapshotObjectBody{ firstID, Internal::kFirstType.getValue(), vector<uint8>{ 1 } } );
        received._listNetObject.push_back( NetSnapshotObjectBody{ secondID, Internal::kFirstType.getValue(), vector<uint8>{ 1 } } );
        return client.receive( NetMessageKey<NetClientServerLargeStateMessage>{}, NetMessageContext{}, received );
    };
    SW_EXPECT_TRUE( receive( 1, 1, 2 ) == NetHandleResult::Handled );
    SW_EXPECT_TRUE( receive( 0, 1, 2 ) == NetHandleResult::Malformed ); // 0 은 받은 것이 없다는 순번이다
    SW_EXPECT_TRUE( receive( 2, 2, 1 ) == NetHandleResult::Malformed );
    SW_EXPECT_TRUE( receive( 2, 2, 2 ) == NetHandleResult::Malformed );
}

/** @brief [NetSnapshotRevisionTest] 바로 싣는 상한까지 찬 소유자 상태와 항목이 가장 긴 머리와 함께 메시지 하나에 든다 — `kMaxInlineStateBytes` 가 뺀 몫이 모자라면 진다 */
SW_TEST_CASE( NetSnapshotRevisionTest, LargestInlineStatesFitOneMessage )
{
    constexpr uint32 kLongest     = 0xFFFFFFFFu; // 가변 정수의 가장 긴 꼴
    constexpr size_t kInlineBytes = static_cast<size_t>( NetSnapshot::kMaxInlineStateBytes );
    NetSnapshotBody  body;
    body._tick                  = kLongest;
    body._baselineTick          = kLongest;
    body._firstMissingInputTick = kLongest;
    body._largeStateSequence    = kLongest;
    body._ownerState            = NetOwnerState{ vector<uint8>( kInlineBytes, uint8{ 7 } ), kLongest, true };
    body._ownerChangedGroup     = DynamicBitset{ static_cast<uint32>( kInlineBytes ) / static_cast<uint32>( NetStateDelta::kGroupBytes ) };
    NetSnapshotChunkBody chunk;
    chunk._netObjectID = kLongest;
    chunk._delta._listSplice.assign( static_cast<size_t>( NetStateDelta::kMaxSpliceCount ), NetStateSplice{ static_cast<uint32>( NetStateDelta::kMaxWireStateBytes ), -NetStateDelta::kMaxWireStateBytes } );
    chunk._delta._changedGroup = DynamicBitset{ static_cast<uint32>( NetStateDelta::kMaxGroupCount ) };
    constexpr size_t kMaskBytes = static_cast<size_t>( NetStateDelta::kMaxGroupCount ) / 8; // 묶음 마스크도 바로 싣는 몫에 든다(`NetStateHistory::tryFillDelta`)
    chunk._delta._bytes.assign( kInlineBytes - kMaskBytes, uint8{ 7 } );
    body._listChunk.push_back( chunk );
    const size_t messageBytes = test::NetBodyTestUtil::write<NetClientServerMessage::Table::MessageOf<NetClientServerSnapshotMessage>>( body ).size() + 2; // 종류 · 세대 바이트
    SW_EXPECT_TRUE( messageBytes <= static_cast<size_t>( NetConnection::kMaxSingleMessageSize ) );
}

/** @brief [NetSnapshotRevisionTest] 기준에 없는 복제 객체를 가리키는 조각은 기준을 기다리고, 기준의 크기와 맞지 않는 조각 · 길이 변화는 깨진 델타다. */
SW_TEST_CASE( NetSnapshotRevisionTest, ChunkDeltaNeedsItsBaseline )
{
    NetSnapshot baseline;
    baseline._tick = 5;
    baseline._listNetObject.push_back( NetSnapshotRevisionTestInternal::makeNetObject( 2, 9, 0 ) ); // 4 바이트 — 조각 하나
    const auto read = [&baseline]( uint32 netObjectID, uint32 groupCount, const vector<uint8>& bytes, NetSnapshot& outRestored, const vector<NetStateSplice>& listSplice = {} )
    {
        NetSnapshotBody body;
        body._tick         = 6;
        body._bHasBaseline = true;
        body._baselineTick = 5;
        NetSnapshotChunkBody chunk;
        chunk._netObjectID         = netObjectID;
        chunk._delta._listSplice   = listSplice;
        chunk._delta._changedGroup = DynamicBitset{ groupCount };
        chunk._delta._changedGroup.set();
        chunk._delta._bytes = bytes;
        body._listChunk.push_back( chunk );
        return NetSnapshot::readDelta( body, &baseline, test::kReplicationTestTypes, outRestored );
    };
    const vector<uint8> bytes{ 0x01, 1, 2, 3, 4 }; // 조각 마스크 · 조각 0
    NetSnapshot         restored;
    SW_REQUIRE_TRUE( read( 2, 1, bytes, restored ) == NetSnapshot::ReadResult::Ok );
    const vector<uint8> replacedBytes{ 1, 2, 3, 4 };
    SW_EXPECT_TRUE( restored.findNetObject( 2 )->_buffer == replacedBytes );
    SW_EXPECT_TRUE( read( 3, 1, bytes, restored ) == NetSnapshot::ReadResult::BaselineMissing );
    SW_EXPECT_TRUE( read( 2, 0, vector<uint8>{}, restored ) == NetSnapshot::ReadResult::Malformed );
    SW_EXPECT_TRUE( read( 2, 2, vector<uint8>{ 0x01, 1, 2, 3, 4, 0x01, 1, 2, 3, 4 }, restored ) == NetSnapshot::ReadResult::Malformed ); // 묶음 수가 기준보다 많다
    SW_EXPECT_TRUE( read( 2, 1, vector<uint8>{}, restored ) == NetSnapshot::ReadResult::Malformed );                                     // 마스크가 없다
    SW_EXPECT_TRUE( read( 2, 1, vector<uint8>{ 0x00 }, restored ) == NetSnapshot::ReadResult::Malformed );                               // 바뀌었다는 묶음에 바뀐 조각이 없다
    SW_EXPECT_TRUE( read( 2, 1, vector<uint8>{ 0x02, 1, 2, 3, 4 }, restored ) == NetSnapshot::ReadResult::Malformed );                   // 상태 밖의 조각이다
    SW_EXPECT_TRUE( read( 2, 1, vector<uint8>{ 0x01, 1, 2, 3 }, restored ) == NetSnapshot::ReadResult::Malformed );                      // 바이트가 모자란다
    SW_EXPECT_TRUE( read( 2, 1, vector<uint8>{ 0x01, 1, 2, 3, 4, 5 }, restored ) == NetSnapshot::ReadResult::Malformed );                // 바이트가 남는다

    const vector<uint8> appended{ 0x02, 5, 6, 7, 8 }; // 조각 1
    SW_REQUIRE_TRUE( read( 2, 1, appended, restored, { NetStateSplice{ 4, 4 } } ) == NetSnapshot::ReadResult::Ok );
    const vector<uint8> grownBytes{ 9, 9, 9, 9, 5, 6, 7, 8 };
    SW_EXPECT_TRUE( restored.findNetObject( 2 )->_buffer == grownBytes );
    constexpr int32 kSmallest = std::numeric_limits<int32>::min();
    SW_EXPECT_TRUE( read( 2, 1, appended, restored, { NetStateSplice{ 5, 4 } } ) == NetSnapshot::ReadResult::Malformed );         // 상태 밖의 자리다
    SW_EXPECT_TRUE( read( 2, 1, bytes, restored, { NetStateSplice{ 0, 0 } } ) == NetSnapshot::ReadResult::Malformed );            // 길이가 바뀌지 않았다
    SW_EXPECT_TRUE( read( 2, 1, bytes, restored, { NetStateSplice{ 1, -4 } } ) == NetSnapshot::ReadResult::Malformed );           // 가진 것보다 많이 지운다
    SW_EXPECT_TRUE( read( 2, 1, bytes, restored, { NetStateSplice{ 0, kSmallest } } ) == NetSnapshot::ReadResult::Malformed );
    SW_EXPECT_TRUE( read( 2, 4, bytes, restored, { NetStateSplice{ 4, 100 } } ) == NetSnapshot::ReadResult::Malformed );          // 받은 바이트보다 더 자란다
    SW_EXPECT_TRUE( read( 2, 1, bytes, restored, { NetStateSplice{ 4, NetStateDelta::getMaxStateBytes() } } ) == NetSnapshot::ReadResult::Malformed ); // 상한을 넘는다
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
    SW_EXPECT_TRUE( fullBytes >= idleBytes + 179 - 6 ); // 바뀐 것이 없으면 묶음 비트 여섯뿐이다

    bytes[9]   = 77; // 조각 2
    bytes[178] = 78; // 마지막 조각(3 바이트)
    send( 4, true );
    SW_EXPECT_TRUE( fixture._receivedBytes >= idleBytes + 9 ); // 조각 7 바이트와 묶음 둘의 마스크
    SW_EXPECT_TRUE( fixture._receivedBytes <= idleBytes + 10 );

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
    baseline._ownerState._buffer  = vector<uint8>{ 9, 9, 9, 9, 9, 9 }; // 조각 둘(4 · 2 바이트), 묶음 하나
    baseline._ownerState._bPresent = true;
    const auto read = [&baseline]( bool bHasBaseline, uint32 groupCount, const vector<uint8>& bytes, NetSnapshot& outRestored )
    {
        NetSnapshotBody body;
        body._tick              = 6;
        body._bHasBaseline      = bHasBaseline;
        body._baselineTick      = bHasBaseline ? 5u : 0u;
        body._ownerState        = NetOwnerState{ bytes, 4, true };
        body._ownerChangedGroup = DynamicBitset{ groupCount };
        if ( groupCount > 0 )
            body._ownerChangedGroup.set( 0 );
        return NetSnapshot::readDelta( body, &baseline, test::kReplicationTestTypes, outRestored );
    };
    const vector<uint8> lastChunk{ 0x02, 1, 2 }; // 조각 마스크 · 조각 1
    const vector<uint8> mergedBytes{ 9, 9, 9, 9, 1, 2 };
    NetSnapshot         restored;
    SW_REQUIRE_TRUE( read( true, 1, lastChunk, restored ) == NetSnapshot::ReadResult::Ok );
    SW_EXPECT_TRUE( restored._ownerState._buffer == mergedBytes );
    SW_EXPECT_EQUAL( uint32{ 4 }, restored._ownerState._inputTick );
    SW_REQUIRE_TRUE( read( false, 0, lastChunk, restored ) == NetSnapshot::ReadResult::Ok ); // 마스크가 없으면 통째다
    SW_EXPECT_TRUE( restored._ownerState._buffer == lastChunk );

    SW_EXPECT_TRUE( read( false, 1, lastChunk, restored ) == NetSnapshot::ReadResult::Malformed );                   // 기준이 없다고 말하고 조각을 실었다
    SW_EXPECT_TRUE( read( true, 2, lastChunk, restored ) == NetSnapshot::ReadResult::Malformed );                    // 묶음 수가 기준보다 많다
    SW_EXPECT_TRUE( read( true, 1, vector<uint8>{ 0x04, 1, 2 }, restored ) == NetSnapshot::ReadResult::Malformed );    // 상태 밖의 조각이다
    SW_EXPECT_TRUE( read( true, 1, vector<uint8>{ 0x02, 1 }, restored ) == NetSnapshot::ReadResult::Malformed );       // 바이트가 모자란다
    SW_EXPECT_TRUE( read( true, 1, vector<uint8>{ 0x02, 1, 2, 3 }, restored ) == NetSnapshot::ReadResult::Malformed ); // 바이트가 남는다
    baseline._ownerState._buffer.clear();
    SW_EXPECT_TRUE( read( true, 1, lastChunk, restored ) == NetSnapshot::ReadResult::Malformed ); // 기준에 소유자 상태가 없다
}

/** @brief [NetSnapshotRevisionTest] 스냅샷 본문의 비트를 칸마다 센다 — 빈 본문의 머리와, 복제 객체 하나가 통째 · 조각으로 실릴 때 더하는 비트. */
SW_TEST_CASE( NetSnapshotRevisionTest, SnapshotBitsByField )
{
    const expected<const LayoutSchema*> schema = LayoutSerializer::findSchema<NetSnapshotBody>();
    SW_REQUIRE_TRUE( schema.has_value() );
    NetSnapshotBody             body;
    const test::LayoutBitReport empty = test::LayoutBitReport::make( **schema, body );
    empty.log( "NetSnapshotBody(empty)" );
    SW_EXPECT_EQUAL( 9 + 8 + 1, empty.computeTotalBits( "_ownerState" ) );                     // 길이 · 입력 틱 · 있음
    SW_EXPECT_EQUAL( 11, empty.computeTotalBits( "_ownerChangedGroup" ) );                     // 묶음 수만
    SW_EXPECT_EQUAL( 8 + 1 + 1 + 8 + 8 + 18 + 11 + 4 * 10 + 8, empty.computeTotalBits( {} ) ); // 목록 넷의 길이와 묶음 순번. 틱이 128 부터 가변 정수마다 8 비트씩 는다

    NetSnapshotChunkBody chunk;
    chunk._netObjectID         = 9;
    chunk._delta._changedGroup = DynamicBitset{ 1 };
    chunk._delta._changedGroup.set( 0 );
    chunk._delta._bytes.assign( 5, uint8{ 1 } );
    body._listFull.push_back( NetSnapshotObjectBody{ 5, 2, vector<uint8>( 13, uint8{ 3 } ) } );
    body._listChunk.push_back( chunk );
    const test::LayoutBitReport filled = test::LayoutBitReport::make( **schema, body );
    filled.log( "NetSnapshotBody(13 byte object: full + one chunk)" );
    SW_EXPECT_EQUAL( 10 + 8 + 8 + 16 + 13 * 8, filled.computeTotalBits( "_listFull" ) );         // 목록 길이 · id · 종류 · 바이트 수 · 상태
    SW_EXPECT_EQUAL( 10 + 8 + 3 + 11 + 1 + 9 + 5 * 8, filled.computeTotalBits( "_listChunk" ) ); // 목록 길이 · id · 길이 변화 수 · 묶음 수 · 묶음 비트 · 바이트 수 · 조각 마스크와 조각
}

/** @brief [NetSnapshotRevisionTest] 스냅샷 · 입력 본문은 비어도 가득 차도 그대로 오가고, 상한을 넘으면 쓰지 못하며, 잘림 · 남는 바이트 · 틱이 감기는 입력은 거절한다. */
SW_TEST_CASE( NetSnapshotRevisionTest, BodiesAreStrict )
{
    using Message = NetClientServerMessage;
    test::NetBodyTestUtil::expectStrict<Message::Table::MessageOf<NetClientServerSnapshotMessage>>( NetSnapshotBody{} );
    test::NetBodyTestUtil::expectStrict<Message::Table::MessageOf<NetClientServerInputMessage>>( NetInputBody{} );
    test::NetBodyTestUtil::expectStrict<Message::Table::MessageOf<NetClientServerSnapshotAckMessage>>( NetSnapshotAckBody{ 70000, 3 } );
    test::NetBodyTestUtil::expectStrict<Message::Table::MessageOf<NetClientServerLargeStateMessage>>( NetLargeStateBody{} );
    NetSnapshotBody snapshot;
    snapshot._tick                  = 300;
    snapshot._bHasBaseline          = true;
    snapshot._baselineTick          = 299;
    snapshot._firstMissingInputTick = 1234;
    snapshot._ownerState            = NetOwnerState{ vector<uint8>( 40, uint8{ 7 } ), 1233, true };
    snapshot._ownerChangedGroup     = DynamicBitset{ static_cast<uint32>( NetStateDelta::kMaxGroupCount ) };
    snapshot._ownerChangedGroup.set( 1 );
    snapshot._listRemoved = vector<uint32>{ 1, 200, 70000 };
    snapshot._listFull.push_back( NetSnapshotObjectBody{ 5, 2, vector<uint8>( 255, uint8{ 3 } ) } );
    NetSnapshotChunkBody chunk;
    chunk._netObjectID         = 9;
    chunk._delta._listSplice   = vector<NetStateSplice>{ NetStateSplice{ 7, 300 }, NetStateSplice{ 0, -12 } };
    chunk._delta._changedGroup = DynamicBitset{ static_cast<uint32>( NetStateDelta::kMaxGroupCount ) };
    chunk._delta._changedGroup.set( 63 );
    chunk._delta._bytes = vector<uint8>{ 1, 2, 3 };
    snapshot._listChunk.push_back( chunk );
    snapshot._largeStateSequence = 300;
    snapshot._listFromLargeState = vector<uint32>{ 2, 90000 };
    test::NetBodyTestUtil::expectStrict<Message::Table::MessageOf<NetClientServerSnapshotMessage>>( snapshot );
    NetLargeStateBody largeState;
    largeState._sequence = 2;
    largeState._listNetObject.push_back( NetSnapshotObjectBody{ 5, 2, vector<uint8>( 700, uint8{ 3 } ) } );
    largeState._listNetObject.push_back( NetSnapshotObjectBody{ 6, 2, vector<uint8>( 3, uint8{ 4 } ) } );
    test::NetBodyTestUtil::expectStrict<Message::Table::MessageOf<NetClientServerLargeStateMessage>>( largeState );
    NetInputBody input;
    input._firstTick = 42;
    input._listInput.assign( static_cast<size_t>( NetInputBody::kMaxInputCount ), NetInputItemBody{ vector<uint8>{ 1, 2 } } );
    test::NetBodyTestUtil::expectStrict<Message::Table::MessageOf<NetClientServerInputMessage>>( input );

    SW_EXPECT_LOG( "Net.MessageBodyOutOfRange" );
    input._listInput.emplace_back();
    test::NetBodyTestUtil::expectWriteRefused<Message::Table::MessageOf<NetClientServerInputMessage>>( input );
    input._listInput.assign( 1, NetInputItemBody{ vector<uint8>( 256, uint8{ 0 } ) } );
    test::NetBodyTestUtil::expectWriteRefused<Message::Table::MessageOf<NetClientServerInputMessage>>( input );
    largeState._listNetObject[0]._state.assign( static_cast<size_t>( NetStateDelta::kMaxWireStateBytes ) + 1, uint8{ 0 } );
    test::NetBodyTestUtil::expectWriteRefused<Message::Table::MessageOf<NetClientServerLargeStateMessage>>( largeState );
    snapshot._ownerChangedGroup.push_back( true );
    test::NetBodyTestUtil::expectWriteRefused<Message::Table::MessageOf<NetClientServerSnapshotMessage>>( snapshot );
    snapshot._ownerChangedGroup.resize( 1 );
    snapshot._listFull[0]._state.assign( static_cast<size_t>( NetStateDelta::kMaxWireStateBytes ) + 1, uint8{ 0 } );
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
