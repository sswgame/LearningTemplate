// EngineConstantValuesCapacityTest: 이름 값 저장소(`EngineConstantValues`)는 값이 65,535 개를 넘어도 이름마다 제 값을 찾는다(nogpu).
#include "pch.h"

#include "Core/String/StringBuilder.h"

#include "Engine/Rendering/Renderer/Frame/Resource/EngineConstantValues.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEngineConstantValuesCapacity )

using namespace sw;

/**
 * @brief [EngineConstantValuesCapacityTest] uint16 칸을 넘는 수의 값을 넣어도 마지막 값과 첫 값을 제 이름으로 찾는다
 * @details 변이: 표 칸을 uint16 으로 되돌리면 65,536 번째 항목 번호 + 1 이 0(빈 칸)으로 감겨 그 이름을 찾지 못하고, 뒤 항목이 앞 항목을 가리킨다.
 */
SW_TEST_CASE( EngineConstantValuesCapacityTest, FindsValuesBeyondUint16Entries )
{
    constexpr uint32     kValueCount = 65537;
    EngineConstantValues values;
    hashed_string        firstName;
    hashed_string        lastName;
    for ( uint32 valueIndex = 0; valueIndex < kValueCount; ++valueIndex )
    {
        StringBuilder<constant::buffer::kMax64> nameBuilder;
        nameBuilder.appendFormat( "EngineConstantValuesCapacityTest.%#", valueIndex );
        const hashed_string name{ nameBuilder.view() };
        values.setUint( name, valueIndex );
        if ( valueIndex == 0 )
            firstName = name;
        lastName = name;
    }

    uint32       size   = 0;
    const uint8* pFirst = values.find( firstName, size );
    SW_REQUIRE_TRUE( pFirst != nullptr && size == sizeof( uint32 ) );
    uint32 firstValue = 1;
    Memory::copy( &firstValue, pFirst, sizeof( uint32 ) );
    SW_EXPECT_TRUE( firstValue == 0 );

    const uint8* pLast = values.find( lastName, size );
    SW_REQUIRE_TRUE( pLast != nullptr && size == sizeof( uint32 ) );
    uint32 lastValue = 0;
    Memory::copy( &lastValue, pLast, sizeof( uint32 ) );
    SW_EXPECT_TRUE( lastValue == kValueCount - 1 );
}

SW_TEST_FILE_END()
