// MMONetObjectHeaderTest — MMO 복제 객체 머리(`MMONetObjectEnterHeader` · `MMONetObjectUpdateHeader`)는 칸 선언이 바이트를 정한다.
// 왕복하면 비트 그대로 같고, 자리가 NaN · 선언 범위 밖이면 쓰기 · 읽기가 거절하며 서버는 그런 복제 객체를 받지 않는다(nogpu, 에셋 없음).
#include "pch.h"

#include "Core/Serialization/BitWriter.h"

#include "Engine/Data/Serialization/Layout/ReplicatedLayout.h"

#include "Game/Framework/Kits/Feature/Network/NetMMO/MMOReplicator.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Kits/Feature/Network/NetMMO/MMOTestKind.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestMMONetObjectHeader )

using namespace sw;

namespace
{
    constexpr const utf8* kOutOfRangeNetObjectCountField = "_outOfRangeNetObjectCount"; ///< `MMOReplicator` 의 `PROPERTY( Transient )` 칸
}

/** @brief [MMONetObjectHeaderTest] 새로 보임 머리는 id · 자리 · 타입 · 정적 id 가 그대로 돌아오고, 선언 범위 밖 자리는 쓰지 않는다. */
SW_TEST_CASE( MMONetObjectHeaderTest, EnterHeaderRoundTripsAndRejectsOutOfRangePosition )
{
    MMONetObjectEnterHeader sent;
    sent._header._netObjectID = 70000;
    sent._header._position    = float3{ -1234.5f, 8.25f, 99999.0f };
    sent._typeID              = 3;
    sent._staticID            = 0x0123456789ABCDEFull;
    BitWriter writer;
    SW_REQUIRE_TRUE( ReplicatedLayout::writeFull( sent, writer ) );

    BitReader               reader( writer.getBytes().data(), static_cast<int32>( writer.getBytes().size() ) );
    MMONetObjectEnterHeader received;
    SW_REQUIRE_TRUE( ReplicatedLayout::readFull( reader, received, nullptr ) == LayoutReadResult::Ok );
    SW_EXPECT_EQUAL( sent._header._netObjectID, received._header._netObjectID );
    SW_EXPECT_TRUE( received._header._position == sent._header._position ); // 양자화하지 않는다 — 비트 그대로
    SW_EXPECT_EQUAL( sent._typeID, received._typeID );
    SW_EXPECT_EQUAL( sent._staticID, received._staticID );

    MMONetObjectUpdateHeader far;
    far._position._x = 2000000.0f; // 선언 범위(±1,000,000 m) 밖
    BitWriter farWriter;
    SW_EXPECT_FALSE( ReplicatedLayout::writeFull( far, farWriter ) );
    MMONetObjectUpdateHeader notANumber;
    notANumber._position._y = std::numeric_limits<float32>::quiet_NaN();
    BitWriter nanWriter;
    SW_EXPECT_FALSE( ReplicatedLayout::writeFull( notANumber, nanWriter ) );
}

/** @brief [MMONetObjectHeaderTest] 갱신 머리 자리에 NaN 비트를 실은 바이트는 읽기가 거절하고, 서버는 그런 자리의 복제 객체를 받지 않는다. */
SW_TEST_CASE( MMONetObjectHeaderTest, NonFinitePositionIsRejectedOnBothSides )
{
    // 머리의 바이트 — 복제 객체 id(가변 길이) 뒤에 자리 셋(원본 비트). 받는 쪽이 깨진 바이트를 받는 경우를 만든다.
    BitWriter corrupt;
    corrupt.writeVarUint( 5u );
    corrupt.writeFloat( std::numeric_limits<float32>::quiet_NaN() );
    corrupt.writeFloat( 0.0f );
    corrupt.writeFloat( 0.0f );
    BitReader                reader( corrupt.getBytes().data(), static_cast<int32>( corrupt.getBytes().size() ) );
    MMONetObjectUpdateHeader received;
    SW_EXPECT_TRUE( ReplicatedLayout::readFull( reader, received, nullptr ) != LayoutReadResult::Ok );
    SW_EXPECT_EQUAL( uint32{ 0 }, received._netObjectID ); // `Ok` 가 아니면 바꾸지 않는다

    MMOReplicator replicator;
    MMONetObject  netObject{ test::kMMOAvatarType };
    netObject._netObjectID        = 9;
    netObject._position._value._z = std::numeric_limits<float32>::infinity();
    SW_EXPECT_LOG( "MMOReplicator.NetObjectHeaderOutOfRange" );
    replicator.setNetObject( netObject );
    SW_EXPECT_EQUAL( uint64{ 1 }, test::ReflectedFieldRead::read<uint64>( replicator, kOutOfRangeNetObjectCountField ) );
}

SW_TEST_FILE_END()
