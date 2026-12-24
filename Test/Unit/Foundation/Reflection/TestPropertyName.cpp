// PropertyName — 코드가 적은 속성 이름은 멤버에서 오고, 글과는 견줄 수 없다.
#include "pch.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Framework/TestCaseRegistration.h"

#include <type_traits>
#include <utility>

SW_TEST_FILE_BEGIN( TestPropertyName )

using namespace sw;

namespace
{
    struct NamedSample
    {
        int32 _count{ 0 };
        uint8 _bEnabled : 1;
    };

    template <typename TLeft, typename TRight, typename = void>
    struct IsComparable : std::false_type
    {
    };

    template <typename TLeft, typename TRight>
    struct IsComparable<TLeft, TRight, std::void_t<decltype( std::declval<const TLeft&>() == std::declval<const TRight&>() )>> : std::true_type
    {
    };
} // namespace

/** @brief [PropertyNameTest] 이름은 멤버 글자 그대로이고(비트 필드 포함) 데이터에서 온 같은 이름과 같다 */
SW_TEST_CASE( PropertyNameTest, NameComesFromMember )
{
    static_assert( string_view{ SW_PROPERTY_NAME_TEXT( NamedSample, _count ) } == "_count" );
    SW_EXPECT_TRUE( SW_PROPERTY_NAME( NamedSample, _count ).get() == hashed_string( "_count" ) );
    SW_EXPECT_TRUE( SW_PROPERTY_NAME( NamedSample, _bEnabled ) == PropertyName::fromData( hashed_string( "_bEnabled" ) ) );
    SW_EXPECT_TRUE( SW_PROPERTY_NAME( NamedSample, _bEnabled ) != SW_PROPERTY_NAME( NamedSample, _count ) );
}

/** @brief [PropertyNameTest] 글(리터럴 · `hashed_string`)과의 비교는 컴파일되지 않는다 — `onPropertyChanged` 안의 글자 비교를 막는 계약 */
SW_TEST_CASE( PropertyNameTest, TextIsNotComparable )
{
    static_assert( IsComparable<PropertyName, PropertyName>::value );
    static_assert( IsComparable<PropertyName, hashed_string>::value == false );
    static_assert( IsComparable<PropertyName, const utf8*>::value == false );
    static_assert( std::is_convertible_v<hashed_string, PropertyName> == false );
}

SW_TEST_FILE_END()
