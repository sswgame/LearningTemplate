// RTSUnitIDStateTest — 유닛 id(`RTSUnitID`)를 반사 상태 칸(`PROPERTY( RuntimeState )`)으로 싣는다. 생성 코드가 칸마다 id 의 값 코덱을 묶고(`PropertyInfo::findStateValue`),
// 상태 바이트는 packed uint64 그대로 왕복한다. id 가 SlotHandle 별칭이던 때는 내장 표 줄(역할 None)이라 파서가 이런 칸을 거절했다(Frontier 교전의 `_worker` · `_soldier`).
// 키트 Game_RealTimeStrategy(nogpu).
#include "pch.h"

#include "Core/Identity/SlotHandle.h"
#include "Core/Container/vector.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSUnitID.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSUnitIDTestAccess.h"

namespace sw
{
    /** @brief 유닛 id 하나와 그 시퀀스를 상태 칸으로 든 형식입니다(디렉터가 드는 유닛 id · 명령의 유닛 목록 꼴). */
    REFLECT()
    struct RTSUnitIDStateTestState
    {
        REFLECT_BODY();
        SW_DECLARE_STATE_IO() { io.reflected( *this ); }

        PROPERTY( RuntimeState )
        RTSUnitID _unit;
        PROPERTY( RuntimeState )
        vector<RTSUnitID> _listUnit;
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestRTSUnitIDState )

// 유닛 id 는 표 밖의 값 형식이라 코덱이 있고, 런타임 표의 핸들(SlotHandle)은 코덱이 없다.
static_assert( sw::StateIO::findStateValue<sw::RTSUnitID>() != nullptr );
static_assert( sw::StateIO::findStateValue<sw::vector<sw::RTSUnitID>>() != nullptr );
static_assert( sw::StateIO::findStateValue<sw::SlotHandle>() == nullptr );

/** @brief [RTSUnitIDStateTest] 유닛 id 칸과 그 시퀀스에 생성 코드가 값 코덱을 묶고, 상태 바이트는 packed uint64 그대로이며 세대까지 왕복한다 */
SW_TEST_CASE( RTSUnitIDStateTest, GeneratedCodeBindsAndRoundTripsTheIDCodec )
{
    const sw::TypeInfo* pType = sw::TypeLookupCache{}.find( sw::ReflectTypeName::typeFullyQualifiedName<sw::RTSUnitIDStateTestState>() );
    SW_REQUIRE_NOT_NULL( pType );
    const sw::PropertyInfo* pUnit = pType->findProperty( sw::hashed_string( "_unit" ) );
    const sw::PropertyInfo* pList = pType->findProperty( sw::hashed_string( "_listUnit" ) );
    SW_REQUIRE_NOT_NULL( pUnit );
    SW_REQUIRE_NOT_NULL( pList );
    SW_EXPECT_TRUE( pUnit->findStateValue() != nullptr );
    SW_EXPECT_TRUE( pList->findStateValue() != nullptr );

    sw::RTSUnitIDStateTestState state;
    state._unit     = sw::RTSUnitID::make( 12, 5 );
    state._listUnit = { sw::RTSUnitID::make( 3, 1 ), sw::RTSUnitID::make( 7, 9 ) };
    sw::Archive written;
    state.writeState( written );

    // 머리 뒤 본문은 손 본문(`RTSSimulation` 의 유닛 칸)이 쓰던 바이트와 같다
    sw::Archive expected;
    expected << sw::RTSUnitIDTestAccess::getPacked( state._unit ) << uint32{ 2 } << sw::RTSUnitIDTestAccess::getPacked( state._listUnit[0] ) << sw::RTSUnitIDTestAccess::getPacked( state._listUnit[1] );
    SW_REQUIRE_EQUAL( size_t{ sw::StateIO::kReflectedHeaderBytes + expected.getSize() }, size_t{ written.getSize() } );
    const uint8* pBody = static_cast<const uint8*>( written.getData() ) + sw::StateIO::kReflectedHeaderBytes;
    SW_EXPECT_TRUE( sw::Memory::compare( expected.getData(), pBody, expected.getSize() ) == 0 );

    sw::Archive                 reading( written.getData(), written.getSize() );
    sw::RTSUnitIDStateTestState restored;
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_TRUE( restored._unit == state._unit );
    SW_EXPECT_EQUAL( 5u, restored._unit.generation() );
    SW_REQUIRE_EQUAL( size_t{ 2 }, restored._listUnit.size() );
    SW_EXPECT_TRUE( restored._listUnit[0] == state._listUnit[0] );
    SW_EXPECT_TRUE( restored._listUnit[1] == state._listUnit[1] );
}

SW_TEST_FILE_END()

#include "TestRTSUnitIDState.cpp.gen.inl"
