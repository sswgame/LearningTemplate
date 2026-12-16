/**
 * @file TestPropertyGridLayout.cpp
 * @brief 속성 격자의 숫자 칸 범위 제한이 정수 칸의 값을 바꾸지 않는지 봅니다(nogpu).
 */
#include "pch.h"

#include "Editor/Common/Widgets/PropertyGrid/Model/PropertyGridLayout.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestPropertyGridLayout )

using namespace sw;
using namespace sw::editor;

/**
 * @brief [PropertyGridLayoutTest] 범위 안의 64 비트 정수는 아래 비트까지 그대로 남고, 범위 밖이면 경계로 자른다
 * @details 결함이면 정수 칸의 편집이 float64 수 명령을 지나 2^53 을 넘는 id · 마스크의 아래 비트가 깎였다.
 */
SW_TEST_CASE( PropertyGridLayoutTest, IntegerClampKeepsEveryBit )
{
    PropertyGridNumericRange open{};
    const uint64             bigUnsigned = ( uint64{ 1 } << 60 ) + 1;
    const int64              bigSigned   = -( int64{ 1 } << 60 ) - 1;
    SW_EXPECT_EQUAL( bigUnsigned, PropertyGridLayout::clampIntegerToAllowedRange( open, bigUnsigned ) );
    SW_EXPECT_EQUAL( bigSigned, PropertyGridLayout::clampIntegerToAllowedRange( open, bigSigned ) );

    PropertyGridNumericRange bounded{};
    bounded._bHasClampMin = true;
    bounded._clampMin     = 10.0;
    bounded._bHasClampMax = true;
    bounded._clampMax     = 1e30; // 형식의 범위를 넘는 경계는 형식의 끝이다
    SW_EXPECT_EQUAL( int64{ 10 }, PropertyGridLayout::clampIntegerToAllowedRange( bounded, int64{ 3 } ) );
    SW_EXPECT_EQUAL( bigUnsigned, PropertyGridLayout::clampIntegerToAllowedRange( bounded, bigUnsigned ) );
    SW_EXPECT_EQUAL( uint8{ 10 }, PropertyGridLayout::clampIntegerToAllowedRange( bounded, uint8{ 0 } ) );
}

SW_TEST_FILE_END()
