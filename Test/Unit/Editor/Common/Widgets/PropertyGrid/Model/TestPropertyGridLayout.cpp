/**
 * @file TestPropertyGridLayout.cpp
 * @brief 속성 격자의 배치 규칙 — 숫자 칸 범위 제한이 정수 칸의 값을 바꾸지 않는지, `EditCondition` 판정이 맞는지 봅니다(nogpu).
 */
#include "pch.h"

#include "Editor/Common/Widgets/PropertyGrid/Model/PropertyGridLayout.h"

#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/TextAddress.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Reflection/ReflectionTestSamples.h"

SW_TEST_FILE_BEGIN( TestPropertyGridLayout )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @brief @p pName 프로퍼티의 판정입니다. 프로퍼티가 있는지는 부르는 쪽이 먼저 본다(없으면 `Enabled`). */
    PropertyEditState getState( const TypeInfo& type, const DisplayMetaSubject& subject, const utf8* pName )
    {
        const PropertyInfo* pProp = type.findPropertyInHierarchy( hashed_string( pName ) );
        return pProp != nullptr ? PropertyGridLayout::getEditState( *pProp, ObjectAddress{ &subject } ) : PropertyEditState::Enabled;
    }
} // namespace

/**
 * @brief [PropertyGridLayoutTest] EditCondition 이 다른 프로퍼티 값을 따라 막고 · 숨긴다 — bool · 부정 · 열거형 같음 · 다름
 */
SW_TEST_CASE( PropertyGridLayoutTest, EditConditionFollowsTheOtherProperty )
{
    const TypeInfo* pType = DisplayMetaSubject::StaticType();
    SW_REQUIRE_NOT_NULL( pType );
    const TypeInfo&    type = *pType;
    DisplayMetaSubject subject;
    for ( const utf8* pName : { "_speed", "_fallback", "_orbitRadius", "_blend", "_height" } )
    {
        SW_REQUIRE_NOT_NULL( type.findPropertyInHierarchy( hashed_string( pName ) ) );
    }

    SW_EXPECT_TRUE( getState( type, subject, "_speed" ) == PropertyEditState::Disabled );
    SW_EXPECT_TRUE( getState( type, subject, "_fallback" ) == PropertyEditState::Enabled );
    SW_EXPECT_TRUE( getState( type, subject, "_orbitRadius" ) == PropertyEditState::Disabled );
    SW_EXPECT_TRUE( getState( type, subject, "_blend" ) == PropertyEditState::Disabled );
    SW_EXPECT_TRUE( getState( type, subject, "_height" ) == PropertyEditState::Enabled );

    subject._bEnabled = SW_TRUE;
    subject._mode     = DisplayMetaMode::Orbit;
    SW_EXPECT_TRUE( getState( type, subject, "_speed" ) == PropertyEditState::Enabled );
    SW_EXPECT_TRUE( getState( type, subject, "_fallback" ) == PropertyEditState::Hidden );
    SW_EXPECT_TRUE( getState( type, subject, "_orbitRadius" ) == PropertyEditState::Enabled );
    SW_EXPECT_TRUE( getState( type, subject, "_blend" ) == PropertyEditState::Enabled );

    subject._mode = DisplayMetaMode::Follow;
    SW_EXPECT_TRUE( getState( type, subject, "_orbitRadius" ) == PropertyEditState::Disabled );
    SW_EXPECT_TRUE( getState( type, subject, "_blend" ) == PropertyEditState::Enabled );
}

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
