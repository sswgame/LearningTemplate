// ReflectBuiltinType — UI 바인딩의 값 종류는 내장 타입 표의 갈래에서 나온다. 성분이 하나인 압축 타입은 숫자 바인딩이고 여럿이면 그 밖이다(nogpu).
#include "pch.h"

#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/UI/Binding/UIBindingConverter.h"
#include "Engine/UI/Binding/UIBindingValue.h"
#include "Engine/UI/Widget/TextWidget.h"

#include "Foundation/Reflection/ReflectedValue.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestUIBindingValueType )

using namespace sw;

/**
 * @brief [UIBindingValueTypeTest] 값 비교는 글 비교와 같은 답이다 — 종류 · 불리언 · 숫자(비트) · 글
 */
SW_TEST_CASE( UIBindingValueTypeTest, SameValueMatchesTextComparison )
{
    SW_EXPECT_TRUE( UIBindingValue::makeBool( true ).isSameValue( UIBindingValue::makeBool( true ) ) );
    SW_EXPECT_FALSE( UIBindingValue::makeBool( true ).isSameValue( UIBindingValue::makeBool( false ) ) );
    SW_EXPECT_TRUE( UIBindingValue::makeNumber( 0.1, false ).isSameValue( UIBindingValue::makeNumber( 0.1, false ) ) );
    SW_EXPECT_FALSE( UIBindingValue::makeNumber( 0.1, false ).isSameValue( UIBindingValue::makeNumber( 0.2, false ) ) );
    SW_EXPECT_FALSE( UIBindingValue::makeNumber( 0.0, false ).isSameValue( UIBindingValue::makeNumber( -0.0, false ) ) ); // 글이 "0" 과 "-0" 으로 다르다
    SW_EXPECT_TRUE( UIBindingValue::makeText( "a" ).isSameValue( UIBindingValue::makeText( "a" ) ) );
    SW_EXPECT_FALSE( UIBindingValue::makeText( "a" ).isSameValue( UIBindingValue::makeText( "b" ) ) );
    SW_EXPECT_FALSE( UIBindingValue::makeText( "1" ).isSameValue( UIBindingValue::makeNumber( 1.0, true ) ) );
    SW_EXPECT_TRUE( UIBindingValue{}.isSameValue( UIBindingValue{} ) );
}

/**
 * @brief [UIBindingValueTypeTest] 정수 필드에 쓰는 숫자는 NaN · 무한대면 거절하고 범위 밖이면 그 타입의 끝값으로 자른다(그대로 캐스트하면 정의되지 않은 동작)
 */
SW_TEST_CASE( UIBindingValueTypeTest, IntegerWriteRejectsNonFiniteAndSaturates )
{
    TextWidget     widget;
    UIPropertyPath path{};
    SW_REQUIRE_TRUE( UIBindingValue::resolveWidgetTarget( *TextWidget::StaticType(), "_slot._row", path ).has_value() );
    const auto readRow = [&widget]()
    { return widget.getLayoutSlot()._row; };

    SW_EXPECT_FALSE( UIBindingValue::writeValue( path, &widget, UIBindingValue::makeNumber( std::numeric_limits<float64>::quiet_NaN(), false ) ) );
    SW_EXPECT_FALSE( UIBindingValue::writeValue( path, &widget, UIBindingValue::makeNumber( std::numeric_limits<float64>::infinity(), false ) ) );
    SW_EXPECT_EQUAL( uint16( 0 ), readRow() );

    SW_EXPECT_TRUE( UIBindingValue::writeValue( path, &widget, UIBindingValue::makeNumber( 1.0e12, false ) ) );
    SW_EXPECT_EQUAL( std::numeric_limits<uint16>::max(), readRow() );
    SW_EXPECT_TRUE( UIBindingValue::writeValue( path, &widget, UIBindingValue::makeNumber( -5.0, false ) ) );
    SW_EXPECT_EQUAL( uint16( 0 ), readRow() );
    SW_EXPECT_TRUE( UIBindingValue::writeValue( path, &widget, UIBindingValue::makeNumber( 2.6, false ) ) );
    SW_EXPECT_EQUAL( uint16( 3 ), readRow() );
}

/**
 * @brief [UIBindingValueTypeTest] 종류는 내장 타입 표의 갈래를 따른다 — unorm8 · half · float32 는 숫자, half2 는 그 밖, bool · string 은 제 갈래
 */
SW_TEST_CASE( UIBindingValueTypeTest, TypeFollowsTheBuiltinClass )
{
    SW_EXPECT_TRUE( ReflectBuiltinInfo::getBuiltinType( ReflectBuiltinIndex::kunorm8 ) == ReflectBuiltinType::Number );
    SW_EXPECT_TRUE( ReflectBuiltinInfo::getBuiltinType( ReflectBuiltinIndex::khalf ) == ReflectBuiltinType::Number );
    SW_EXPECT_TRUE( ReflectBuiltinInfo::getBuiltinType( ReflectBuiltinIndex::khalf2 ) == ReflectBuiltinType::Other );
    SW_EXPECT_TRUE( ReflectBuiltinInfo::getBuiltinType( ReflectBuiltinIndex::kfloat32 ) == ReflectBuiltinType::Number );
    SW_EXPECT_TRUE( ReflectBuiltinInfo::getBuiltinType( ReflectBuiltinIndex::kbool ) == ReflectBuiltinType::Bool );
    SW_EXPECT_TRUE( ReflectBuiltinInfo::getBuiltinType( ReflectBuiltinIndex::kstring ) == ReflectBuiltinType::Text );
}

/**
 * @brief [UIBindingValueTypeTest] 종류는 줄 차례가 아니라 줄마다의 갈래에서 나온다 — 표에서 Layout 이 num 인 줄은 모두 숫자 바인딩이다
 * @details 숫자 줄(int8 .. float64)이 이어져 있다고 가정하던 때는 그 사이에 줄을 끼우면 숫자 바인딩이 엉뚱한 줄을 읽었다.
 */
SW_TEST_CASE( UIBindingValueTypeTest, EveryRowTypeComesFromItsOwnClass )
{
    for ( size_t index = 0; index < static_cast<size_t>( ReflectBuiltinIndex::kCount ); ++index )
    {
        const ReflectBuiltinIndex builtinIndex = static_cast<ReflectBuiltinIndex>( index );
        const hashed_string&      typeName     = ReflectBuiltinInfo::getBuiltinTypeName( builtinIndex );
        const ReflectBuiltinType  type         = ReflectBuiltinInfo::getBuiltinType( builtinIndex );
        if ( ReflectBuiltinTraitTable::get( builtinIndex )._layout == ReflectBuiltinLayout::Number )
            SW_EXPECT_TRUE_MSG( type == ReflectBuiltinType::Number, typeName.c_str() );
    }
}

/** @brief [UIBindingValueTypeTest] 엔진 변환기의 이름 목록이 그대로다. 등록 줄이 빠지거나 이름이 바뀌면 그 변환기를 쓴 UI 문서의 바인딩이 연결되지 않는다 */
SW_TEST_CASE( UIBindingValueTypeTest, EngineConverterNamesStayTheSame )
{
    SW_EXPECT_EQUAL( string( "Invert, IsZero, NotEmpty, Percent, Seconds" ), UIBindingConverterRegistry::joinNames() );
}

SW_TEST_FILE_END()
