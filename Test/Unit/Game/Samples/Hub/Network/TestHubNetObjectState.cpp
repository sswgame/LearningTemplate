// HubNetObjectStateTest — 허브 복제 객체의 상태 바이트는 칸 선언(`HubNetObjectState`)이 정하고 왕복하면 같다. 종류 번호는 MMO 머리 하나만 싣고 받는 모음이 가른다.
#include "pch.h"

#include "Core/Serialization/BitWriter.h"

#include "Engine/Data/Serialization/Layout/ReplicatedLayout.h"
#include "Engine/Network/Session/NetMessageChannel.h"

#include "Game/Samples/Hub/Network/HubNetTypeTable.h"
#include "Game/Samples/Hub/Network/IHubServer.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestHubNetObjectState )

using namespace sw;

/** @brief [HubNetObjectStateTest] 짐승의 체력이 같은 값으로 돌아온다. 상태 바이트에는 종류 번호가 없다(MMO 머리와 두 번 싣지 않는다). */
SW_TEST_CASE( HubNetObjectStateTest, NetObjectStateRoundTrips )
{
    HubNetObjectState sent;
    sent._stateValue = -3; // 가변 길이 부호 정수도 그대로 온다
    BitWriter writer;
    SW_REQUIRE_TRUE( ReplicatedLayout::writeFull( sent, writer ) );

    BitReader         reader( writer.getBytes().data(), static_cast<int32>( writer.getBytes().size() ) );
    HubNetObjectState received;
    received._stateValue = 7;
    SW_REQUIRE_TRUE( ReplicatedLayout::readFull( reader, received, nullptr ) == LayoutReadResult::Ok );
    SW_EXPECT_EQUAL( sent._stateValue, received._stateValue );
    SW_EXPECT_TRUE( reader.readEnd() );
}

/** @brief [HubNetObjectStateTest] 표의 상태 형식은 모두 복제 스키마가 있어 핸드셰이크에 오른다(앞 선언의 철자가 틀리면 여기서 진다) */
SW_TEST_CASE( HubNetObjectStateTest, EveryTableStateHasReplicatedSchema )
{
    NetMessageChannel channel;
    SW_EXPECT_TRUE( channel.registerReplicatedTypes( HubNetTypeTable{} ) );
}

/** @brief [HubNetObjectStateTest] 허브 폰 스냅샷은 폰 · 말 · 기믹 · 바닥에 놓인 것만 받고, 소유자 상태 스키마와 MMO · 사격장 번호는 거절한다 */
SW_TEST_CASE( HubNetObjectStateTest, HubSnapshotAcceptsOnlyItsNetObjectTypes )
{
    constexpr NetObjectTypeSet kTypes = HubNetTypeTable::makeReceivedSet<HubNetReceiver::HubSnapshot>();
    for ( const uint32 wireType : { 5u, 6u, 7u, 8u } )
    {
        SW_EXPECT_TRUE( kTypes.tryFromWire( wireType ).has_value() );
    }
    for ( const uint32 wireType : { 1u, 3u, 4u, 16u, 19u } )
    {
        SW_EXPECT_FALSE( kTypes.tryFromWire( wireType ).has_value() );
    }
}

/** @brief [HubNetObjectStateTest] 허브 MMO 보기가 받는 타입 번호는 허브 복제 객체 셋뿐이다 — 같은 표의 폰 번호 · 표에 없는 번호는 MMO 새로 보임으로 받지 않는다 */
SW_TEST_CASE( HubNetObjectStateTest, MMOViewAcceptsOnlyHubNetObjectTypes )
{
    constexpr NetObjectTypeSet kTypes = HubNetTypeTable::makeReceivedSet<HubNetReceiver::MMOView>();
    static_assert( kTypes.contains( HubNetTypeTable::get<HubAvatarNetType>() ) && kTypes.contains( HubNetTypeTable::get<HubHerbNetType>() ) );
    static_assert( kTypes.contains( HubNetTypeTable::get<HubPawnNetType>() ) == false );
    const optional<NetObjectTypeID> creature = kTypes.tryFromWire( 2u );
    SW_REQUIRE_TRUE( creature.has_value() );
    SW_EXPECT_TRUE( *creature == HubNetTypeTable::get<HubCreatureNetType>() );
    SW_EXPECT_FALSE( kTypes.tryFromWire( 16u ).has_value() );
    SW_EXPECT_FALSE( kTypes.tryFromWire( 0u ).has_value() );
    SW_EXPECT_FALSE( kTypes.tryFromWire( 0x1000u ).has_value() );
}

SW_TEST_FILE_END()
