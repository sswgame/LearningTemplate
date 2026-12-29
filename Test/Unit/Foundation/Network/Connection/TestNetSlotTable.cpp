#include "pch.h"

#include "Foundation/Network/Connection/NetSlotTable.h"
#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestNetSlotTable )

// NetSlotTable — 주소 맵은 지금 그 주소를 가진 슬롯만 가리킨다. 풀기는 다른 슬롯이 다시 묶은 같은 주소를 지우지 않는다.
// 빈 슬롯 · 연결 수 · 연결된 슬롯 찾기는 상태(Disconnected · Connected)로 가른다. 열기 · 닫기 · 놓기가 살아 있는 목록과 빈 슬롯 목록을 맞춘다(감사 N-8).

using namespace sw;

namespace
{
    constexpr MonotonicNanoseconds kStart{}; ///< 테스트 시계의 기준점
} // namespace

SW_TEST_CASE( NetSlotTableTest, ResetMakesEmptySlotsAndClearsAddresses )
{
    NetSlotTable table;
    table.reset( 3 );
    SW_EXPECT_EQUAL( 3, table.getCount() );
    SW_EXPECT_TRUE( table.isValid( 2 ) );
    SW_EXPECT_FALSE( table.isValid( 3 ) );
    SW_EXPECT_FALSE( table.isValid( -1 ) );
    SW_EXPECT_TRUE( table.findFreeSlot() == 0 );

    const NetAddress address = NetAddress::makeLoopback( 5000 );
    table.bindAddress( 1, address );
    SW_EXPECT_TRUE( table.findByAddress( address ) == 1 );
    SW_EXPECT_TRUE( table.get( 1 )._address == address );

    table.reset( 2 );
    SW_EXPECT_FALSE( table.findByAddress( address ).has_value() );
    SW_EXPECT_EQUAL( 2, table.getCount() );
}

SW_TEST_CASE( NetSlotTableTest, UnbindLeavesAnAddressReboundToAnotherSlot )
{
    NetSlotTable table;
    table.reset( 2 );
    const NetAddress address = NetAddress::makeLoopback( 5000 );
    table.bindAddress( 0, address );
    table.bindAddress( 1, address ); // 같은 주소의 새 연결이 다른 슬롯을 잡았다
    table.unbindAddress( 0 );        // 옛 슬롯을 닫아도 새 슬롯의 묶음은 남는다
    SW_EXPECT_TRUE( table.findByAddress( address ) == 1 );
    table.unbindAddress( 1 );
    SW_EXPECT_FALSE( table.findByAddress( address ).has_value() );
}

/**
 * @brief [NetSlotTableTest] 연결 값(아래 32 비트)이 살아 있는 다른 슬롯과 겹치면 묶기가 거절되고 앞선 슬롯을 그대로 가리킨다. 앞선 슬롯을 닫으면 같은 값을 다시 묶을 수 있다
 */
SW_TEST_CASE( NetSlotTableTest, CollidingConnectionTokenIsRefused )
{
    NetSlotTable table;
    table.reset( 3 );
    table.get( 0 )._clientSalt = 0x1111'0000'0000'00ABull;
    table.get( 0 )._serverSalt = 0x0000'0000'0000'0001ull;
    table.get( 1 )._clientSalt = 0x2222'0000'0000'00AAull; // 위 32 비트만 다르고 아래 32 비트의 연결 값은 0xAA 로 같다
    table.get( 1 )._serverSalt = 0x0000'0000'0000'0000ull;
    SW_REQUIRE_TRUE( table.bindToken( 0 ) );
    table.open( 0, NetConnectionState::Connected );
    SW_EXPECT_TRUE( table.bindToken( 0 ) ); // 같은 슬롯을 다시 묶는 것은 겹침이 아니다
    SW_EXPECT_FALSE( table.bindToken( 1 ) );
    SW_EXPECT_TRUE( table.findByToken( 0xAAu ) == 0 );

    table.close( 0, false );
    SW_EXPECT_FALSE( table.findByToken( 0xAAu ).has_value() );
    SW_EXPECT_TRUE( table.bindToken( 1 ) );
    SW_EXPECT_TRUE( table.findByToken( 0xAAu ) == 1 );
}

SW_TEST_CASE( NetSlotTableTest, ConnectedQueriesFollowSlotState )
{
    NetSlotTable table;
    table.reset( 3 );
    table.open( 0, NetConnectionState::Connected );
    table.open( 2, NetConnectionState::Connected );
    table.get( 2 )._clientSalt = 0xF0u;
    table.get( 2 )._serverSalt = 0x0Fu;
    SW_EXPECT_TRUE( table.findFreeSlot() == 1 );
    SW_EXPECT_EQUAL( 2, table.countConnected() );
    SW_EXPECT_TRUE( table.findConnected( 1 ) == nullptr );
    SW_EXPECT_TRUE( table.findConnected( 7 ) == nullptr );
    SW_REQUIRE_TRUE( table.findConnected( 2 ) != nullptr );
    SW_EXPECT_EQUAL( static_cast<uint64>( 0xFFu ), table.findConnected( 2 )->getConnectionToken() );

    vector<int32> listConnection{ 9 };
    table.collectConnected( listConnection );
    SW_REQUIRE_EQUAL( 2, static_cast<int32>( listConnection.size() ) );
    SW_EXPECT_EQUAL( 0, listConnection[0] );
    SW_EXPECT_EQUAL( 2, listConnection[1] );

    int32 visited = 0;
    for ( const NetEndpointSlot& slot : table )
    {
        visited += slot._state == NetConnectionState::Connected ? 1 : 0;
    }
    SW_EXPECT_EQUAL( 2, visited );

    table.close( 0, false );
    SW_EXPECT_TRUE( table.findFreeSlot() == 0 );
    SW_EXPECT_EQUAL( 1, table.countConnected() );
}

// 빈 슬롯은 가장 낮은 번호부터 나가고, 붙잡아 둔(끊김 사건을 게임 스레드가 아직 꺼내지 않은) 슬롯은 놓을 때까지 다시 나가지 않는다(감사 P0-8 · N-8).
SW_TEST_CASE( NetSlotTableTest, FreeListHandsOutLowestAndHoldsClosedSlotsUntilReleased )
{
    NetSlotTable table;
    table.reset( 4 );
    for ( int32 index = 0; index < 4; ++index )
    {
        SW_REQUIRE_TRUE( table.findFreeSlot() == index );
        table.open( index, NetConnectionState::Connected );
    }
    SW_EXPECT_FALSE( table.findFreeSlot().has_value() ); // 가득 찼다

    table.close( 2, true );
    SW_EXPECT_TRUE( table.get( 2 )._state == NetConnectionState::Disconnected );
    SW_EXPECT_TRUE( table.get( 2 )._bReleasePending == SW_TRUE );
    SW_EXPECT_FALSE( table.findFreeSlot().has_value() ); // 붙잡혀 있다
    table.close( 3, false );
    SW_EXPECT_TRUE( table.findFreeSlot() == 3 );
    table.release( 2 );
    SW_EXPECT_TRUE( table.findFreeSlot() == 2 ); // 낮은 번호가 먼저
    table.release( 2 );                          // 두 번 놓아도 한 번만 들어간다
    table.open( 2, NetConnectionState::Connected );
    SW_EXPECT_TRUE( table.findFreeSlot() == 3 );
    table.open( 3, NetConnectionState::Connecting );
    SW_EXPECT_FALSE( table.findFreeSlot().has_value() );
    SW_EXPECT_EQUAL( 4, static_cast<int32>( table.getLiveSlots().size() ) );
    SW_EXPECT_EQUAL( 3, table.countConnected() ); // Connecting 은 살아 있지만 연결된 것은 아니다

    table.reset( 2 ); // 다시 채우면 모두 빈 슬롯이다
    SW_EXPECT_TRUE( table.findFreeSlot() == 0 );
    SW_EXPECT_TRUE( table.getLiveSlots().empty() );
}

// 살아 있는 목록은 번호 순이고, 기한이 된 슬롯만 모은다. 연 슬롯과 `markDue` 한 슬롯은 다음 갱신에서 바로 본다.
SW_TEST_CASE( NetSlotTableTest, LiveListCollectsOnlyDueSlots )
{
    NetSlotTable table;
    table.reset( 8 );
    table.open( 5, NetConnectionState::Connected );
    table.open( 1, NetConnectionState::Connected );
    table.open( 3, NetConnectionState::Connecting );
    const vector<NetSlotTable::LiveSlot>& listLive = table.getLiveSlots();
    SW_REQUIRE_EQUAL( 3, static_cast<int32>( listLive.size() ) );
    SW_EXPECT_EQUAL( 1, listLive[0]._slotIndex );
    SW_EXPECT_EQUAL( 3, listLive[1]._slotIndex );
    SW_EXPECT_EQUAL( 5, listLive[2]._slotIndex );

    vector<int32> listDue;
    table.collectDueSlots( kStart, listDue );
    SW_EXPECT_EQUAL( 3, static_cast<int32>( listDue.size() ) ); // 막 연 슬롯은 모두 기한이다

    table.setDueTime( 1, kStart + Duration::fromSeconds( 2 ) );
    table.setDueTime( 3, kStart + Duration::fromSeconds( 1 ) );
    table.setDueTime( 5, kStart + Duration::fromSeconds( 3 ) );
    table.collectDueSlots( kStart + Duration::fromMilliseconds( 500 ), listDue );
    SW_EXPECT_TRUE( listDue.empty() );
    table.collectDueSlots( kStart + Duration::fromSeconds( 2 ), listDue );
    SW_REQUIRE_EQUAL( 2, static_cast<int32>( listDue.size() ) );
    SW_EXPECT_EQUAL( 1, listDue[0] );
    SW_EXPECT_EQUAL( 3, listDue[1] );

    table.markDue( 5 ); // 받은 패킷 · 넣은 메시지
    table.markDue( 6 ); // 살아 있지 않은 슬롯은 그대로 둔다
    table.collectDueSlots( kStart + Duration::fromMilliseconds( 500 ), listDue );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( listDue.size() ) );
    SW_EXPECT_EQUAL( 5, listDue[0] );

    table.close( 3, false );
    table.collectDueSlots( kStart + Duration::fromSeconds( 10 ), listDue );
    SW_REQUIRE_EQUAL( 2, static_cast<int32>( listDue.size() ) );
    SW_EXPECT_EQUAL( 1, listDue[0] );
    SW_EXPECT_EQUAL( 5, listDue[1] );

    table.markAllDue();
    table.setDueTime( 1, kStart + Duration::fromSeconds( 4 ) );
    table.collectDueSlots( kStart, listDue );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( listDue.size() ) );
    SW_EXPECT_EQUAL( 5, listDue[0] );
}

SW_TEST_CASE( NetSlotTableTest, ConnectionObjectLivesOnlyWhileTheSlotIsOpen )
{
    // 연결 객체(약 75 KB)는 정원만큼 미리 잡지 않는다 — 열 때 만들고 닫을 때 놓는다(언리얼 · GameNetworkingSockets 처럼 연결마다).
    NetSlotTable table;
    table.reset( 256 );
    for ( const NetEndpointSlot& slot : table )
    {
        SW_EXPECT_TRUE( slot._connection == nullptr );
    }
    table.open( 3, NetConnectionState::Connecting );
    SW_REQUIRE_TRUE( table.get( 3 )._connection != nullptr );
    SW_EXPECT_TRUE( table.get( 4 )._connection == nullptr );
    SW_REQUIRE_TRUE( table.get( 3 )._connection->sendMessage( NetChannelType::ReliableOrdered, reinterpret_cast<const uint8*>( "ab" ), 2 ) );
    table.close( 3, true );
    SW_EXPECT_TRUE( table.get( 3 )._connection == nullptr ); // 받은 메시지 · 신뢰 창도 함께 버린다
    table.release( 3 );
    table.open( 3, NetConnectionState::Connected );
    SW_REQUIRE_TRUE( table.get( 3 )._connection != nullptr );
    SW_EXPECT_EQUAL( 0, table.get( 3 )._connection->getPendingReliableCount() ); // 새 연결은 옛 연결의 신뢰 창을 잇지 않는다
}

/** @brief [NetSlotTableTest] 받은 메시지를 남기는 닫기는 연결 객체를 `release` 까지 들고, 그동안 슬롯은 살아 있지도 비어 있지도 않다 */
SW_TEST_CASE( NetSlotTableTest, ClosingWithReceivedKeepsTheConnectionUntilRelease )
{
    NetSlotTable table;
    table.reset( 2 );
    table.open( 0, NetConnectionState::Connected );
    SW_EXPECT_FALSE( table.get( 0 ).hasClosedConnection() );
    table.closeKeepingReceived( 0 );
    SW_EXPECT_TRUE( table.get( 0 )._state == NetConnectionState::Disconnected );
    SW_EXPECT_TRUE( table.get( 0 ).hasClosedConnection() );
    SW_EXPECT_TRUE( table.getLiveSlots().empty() );
    SW_EXPECT_TRUE( table.findFreeSlot() == 1 ); // 번호는 붙잡혀 있다
    SW_EXPECT_EQUAL( 1, table.countReleasePending() );
    table.release( 0 );
    SW_EXPECT_TRUE( table.get( 0 )._connection == nullptr );
    SW_EXPECT_FALSE( table.get( 0 ).hasClosedConnection() );
    SW_EXPECT_TRUE( table.findFreeSlot() == 0 );

    // 붙잡기만 하는 닫기는 연결 객체를 바로 놓는다.
    table.open( 0, NetConnectionState::Connected );
    table.close( 0, true );
    SW_EXPECT_FALSE( table.get( 0 ).hasClosedConnection() );
    SW_EXPECT_TRUE( table.get( 0 )._connection == nullptr );
}

/** @brief [NetSlotTableTest] 연결의 주체는 어느 닫기든 슬롯이 빌 때까지 남고, 빈 슬롯에는 남지 않는다 */
SW_TEST_CASE( NetSlotTableTest, PrincipalLastsUntilTheSlotIsFree )
{
    constexpr uint64 kPrincipal = 7;
    NetSlotTable     table;
    table.reset( 1 );
    for ( const bool bKeepReceived : { false, true } )
    {
        table.open( 0, NetConnectionState::Connected );
        SW_EXPECT_EQUAL( uint64( 0 ), table.get( 0 )._principalID );
        table.get( 0 )._principalID = kPrincipal;
        if ( bKeepReceived )
            table.closeKeepingReceived( 0 );
        else
            table.close( 0, true );
        SW_EXPECT_EQUAL( kPrincipal, table.get( 0 )._principalID );
        table.release( 0 );
        SW_EXPECT_EQUAL( uint64( 0 ), table.get( 0 )._principalID );
    }
    // 붙잡지 않는 닫기는 바로 빈 슬롯이다.
    table.open( 0, NetConnectionState::Connected );
    table.get( 0 )._principalID = kPrincipal;
    table.close( 0, false );
    SW_EXPECT_EQUAL( uint64( 0 ), table.get( 0 )._principalID );
}

SW_TEST_CASE( NetSlotTableTest, NextDueTimeIsTheEarliestLiveDeadline )
{
    // 네트워크 스레드는 이 시각까지만 잔다(`NetEndpoint::waitForReceive`) — 살아 있는 슬롯이 없으면 기한이 없다.
    NetSlotTable table;
    table.reset( 4 );
    SW_EXPECT_TRUE( table.getNextDueTime() == MonotonicNanoseconds::max() );
    table.open( 0, NetConnectionState::Connected );
    table.open( 2, NetConnectionState::Connected );
    SW_EXPECT_TRUE( table.getNextDueTime() == MonotonicNanoseconds::min() ); // 막 연 슬롯은 바로 본다
    table.setDueTime( 0, kStart + Duration::fromSeconds( 5 ) );
    table.setDueTime( 2, kStart + Duration::fromSeconds( 3 ) );
    SW_EXPECT_TRUE( table.getNextDueTime() == kStart + Duration::fromSeconds( 3 ) );
    table.close( 2, false );
    SW_EXPECT_TRUE( table.getNextDueTime() == kStart + Duration::fromSeconds( 5 ) ); // 닫힌 슬롯의 기한은 빠진다
    table.markDue( 0 );
    SW_EXPECT_TRUE( table.getNextDueTime() == MonotonicNanoseconds::min() );
}

SW_TEST_CASE( NetSlotTableTest, ReleasePendingCountsHeldClosedSlots )
{
    NetSlotTable table;
    table.reset( 3 );
    table.open( 0, NetConnectionState::Connected );
    table.open( 1, NetConnectionState::Connected );
    SW_EXPECT_EQUAL( 0, table.countReleasePending() );
    table.close( 0, true ); // 끊김 사건을 게임 스레드가 꺼낼 때까지 붙잡는다
    table.close( 1, false );
    SW_EXPECT_EQUAL( 1, table.countReleasePending() );
    table.release( 0 );
    SW_EXPECT_EQUAL( 0, table.countReleasePending() );
}

/**
 * @brief [NetSlotTableTest] 주소별 살아 있는 수는 열기 · 닫기 · 살아 있는 슬롯의 주소 바꾸기를 따르고, 포트가 달라도 한 주소로 센다
 * @details 수를 표로 들고 있어(접속 응답마다 살아 있는 슬롯을 다 세지 않는다) 세 곳이 표를 맞추지 않으면 주소당 상한이 틀린 수로 거절하거나 통과시킨다.
 */
SW_TEST_CASE( NetSlotTableTest, LiveCountPerRemoteFollowsOpenCloseAndRebind )
{
    NetSlotTable table;
    table.reset( 4 );
    const NetAddress first      = NetAddress::make( 10, 0, 0, 1, 5000 );
    const NetAddress firstOther = NetAddress::make( 10, 0, 0, 1, 5001 ); // 같은 호스트의 다른 포트
    const NetAddress second     = NetAddress::make( 10, 0, 0, 2, 5000 );
    table.bindAddress( 0, first );
    SW_EXPECT_EQUAL( 0, table.countLiveFromRemote( first ) ); // 묶기만 한 슬롯은 아직 살아 있지 않다
    table.open( 0, NetConnectionState::Connected );
    table.bindAddress( 1, firstOther );
    table.open( 1, NetConnectionState::Connecting );
    table.bindAddress( 2, second );
    table.open( 2, NetConnectionState::Connected );
    SW_EXPECT_EQUAL( 2, table.countLiveFromRemote( first ) );
    SW_EXPECT_EQUAL( 2, table.countLiveFromRemote( firstOther ) );
    SW_EXPECT_EQUAL( 1, table.countLiveFromRemote( second ) );

    // 살아 있는 슬롯이 주소를 옮기면(경로 이전) 수도 따라 옮긴다.
    table.unbindAddress( 1 );
    table.bindAddress( 1, second );
    SW_EXPECT_EQUAL( 1, table.countLiveFromRemote( first ) );
    SW_EXPECT_EQUAL( 2, table.countLiveFromRemote( second ) );

    table.unbindAddress( 0 );
    table.close( 0, true ); // 끊김 사건을 기다리며 붙잡힌 슬롯은 살아 있는 것이 아니다
    SW_EXPECT_EQUAL( 0, table.countLiveFromRemote( first ) );
    table.close( 1, false );
    table.close( 2, false );
    SW_EXPECT_EQUAL( 0, table.countLiveFromRemote( second ) );

    table.bindAddress( 3, first );
    table.open( 3, NetConnectionState::Connected );
    SW_EXPECT_EQUAL( 1, table.countLiveFromRemote( first ) );
    table.reset( 4 ); // 다시 채우면 수도 비운다
    SW_EXPECT_EQUAL( 0, table.countLiveFromRemote( first ) );
}

/**
 * @brief [NetSlotTableTest] 주소 맵은 IPv6 주소 전체로 가른다 — 끝 바이트만 다른 두 상대가 한 슬롯에 묶이지 않는다(감사 N-14)
 */
SW_TEST_CASE( NetSlotTableTest, Ipv6PeersThatDifferInTheLastByteAreDistinct )
{
    NetSlotTable table;
    table.reset( 2 );
    constexpr uint8  kArrFirst[NetAddress::kByteCount]  = { 0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x01 };
    constexpr uint8  kArrSecond[NetAddress::kByteCount] = { 0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x02 };
    const NetAddress first                              = NetAddress::makeIpv6( kArrFirst, 5000 );
    const NetAddress second                             = NetAddress::makeIpv6( kArrSecond, 5000 );
    table.bindAddress( 0, first );
    SW_EXPECT_FALSE( table.findByAddress( second ).has_value() );
    table.bindAddress( 1, second );
    SW_EXPECT_TRUE( table.findByAddress( first ) == 0 );
    SW_EXPECT_TRUE( table.findByAddress( second ) == 1 );
    SW_EXPECT_FALSE( table.findByAddress( NetAddress::make( 0x20, 0x01, 0x0d, 0xb8, 5000 ) ).has_value() ); // 앞 4 바이트가 같은 IPv4 는 다른 주소다
}

SW_TEST_FILE_END()
