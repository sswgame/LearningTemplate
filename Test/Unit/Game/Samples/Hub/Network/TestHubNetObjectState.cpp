// HubNetObjectStateTest — 허브 복제 객체의 상태 바이트는 칸 선언(`HubNetObjectState`)이 정하고 왕복하면 같다. 종류 번호는 MMO 머리 하나만 싣고 받는 모음이 가른다.
#include "pch.h"

#include "Core/Serialization/BitWriter.h"

#include "Engine/Data/Serialization/Layout/ReplicatedLayout.h"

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

/** @brief [HubNetObjectStateTest] 허브 MMO 보기가 받는 타입 번호는 허브 복제 객체 셋뿐이다 — 같은 표의 폰 번호 · 표에 없는 번호는 MMO 새로 보임으로 받지 않는다 */
SW_TEST_CASE( HubNetObjectStateTest, MMOViewAcceptsOnlyHubNetObjectTypes )
{
    static_assert( HubNetObjectTypeID::kMMOTypes.contains( HubNetObjectTypeID::kAvatar ) && HubNetObjectTypeID::kMMOTypes.contains( HubNetObjectTypeID::kHerb ) );
    static_assert( HubNetObjectTypeID::kMMOTypes.contains( HubNetTypes::get<HubNetObjectType::HubPawn>() ) == false );
    const optional<NetObjectTypeID> creature = HubNetObjectTypeID::kMMOTypes.tryFromWire( static_cast<uint32>( HubNetObjectType::HubCreature ) );
    SW_REQUIRE_TRUE( creature.has_value() );
    SW_EXPECT_TRUE( *creature == HubNetObjectTypeID::kCreature );
    SW_EXPECT_FALSE( HubNetObjectTypeID::kMMOTypes.tryFromWire( static_cast<uint32>( HubNetObjectType::ShooterPawn ) ).has_value() );
    SW_EXPECT_FALSE( HubNetObjectTypeID::kMMOTypes.tryFromWire( 0u ).has_value() );
    SW_EXPECT_FALSE( HubNetObjectTypeID::kMMOTypes.tryFromWire( 0x1000u ).has_value() );
}

SW_TEST_FILE_END()
