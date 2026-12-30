#include "pch.h"

#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Framework/TestCaseRegistration.h"

#include <type_traits>

SW_TEST_FILE_BEGIN( TestPrivateField )

using namespace sw;

namespace
{
    class PrivateFieldSample
    {
    public:
        explicit PrivateFieldSample( int32 count )
            : _count{ count }
            , _inner{ count + 1 }
        {
        }

        const int32* getCountAddress() const { return &_count; }

    private:
        struct Inner
        {
            int32 _value;
        };

        int32 _count;
        Inner _inner;
    };

    template <typename TName>
    constexpr UnboundPrivateField kSampleField{};
    template <>
    constexpr PrivateField<&PrivateFieldSample::_count> kSampleField<struct Count>{};
    template <>
    constexpr PrivateField<&PrivateFieldSample::_inner> kSampleField<struct InnerValue>{};

    /** @brief 상수 형식 @p TField 로 @p TObject 를 읽어 @p TValue 참조로 받을 수 있으면 true 입니다. */
    template <typename TField, typename TObject, typename TValue, typename = void>
    constexpr bool kCanRead = false;
    template <typename TField, typename TObject, typename TValue>
    constexpr bool kCanRead<TField, TObject, TValue, std::void_t<decltype( std::declval<TField>().read( std::declval<const TObject&>() ) )>> =
        std::is_same_v<decltype( std::declval<TField>().read( std::declval<const TObject&>() ) ), const TValue&>;

    using CountField = decltype( kSampleField<Count> );
    static_assert( kCanRead<CountField, PrivateFieldSample, int32> );
    static_assert( kCanRead<CountField, PrivateFieldSample, float32> == false, "멤버와 다른 형식의 참조로 읽히면 안 된다" );
    static_assert( kCanRead<CountField, UnboundPrivateField, int32> == false, "다른 형식의 객체를 읽으면 안 된다" );
    static_assert( kCanRead<decltype( kSampleField<struct Unbound> ), PrivateFieldSample, int32> == false, "묶지 않은 이름은 읽을 수 없어야 한다" );
} // namespace

/** @brief [PrivateFieldTest] 비공개 멤버와 비공개 중첩 형식의 멤버를 사본 없이 읽는다 */
SW_TEST_CASE( PrivateFieldTest, ReadsPrivateMemberInPlace )
{
    const PrivateFieldSample sample{ 3 };
    SW_EXPECT_TRUE( &kSampleField<Count>.read( sample ) == sample.getCountAddress() );
    SW_EXPECT_EQUAL( kSampleField<Count>.read( sample ), 3 );
    SW_EXPECT_EQUAL( kSampleField<InnerValue>.read( sample )._value, 4 );
}

/** @brief [PrivateFieldTest] 개발 명령이 쓰는 참조로 고치면 그 멤버가 바뀐다 */
SW_TEST_CASE( PrivateFieldTest, EditsPrivateMemberInPlace )
{
    PrivateFieldSample sample{ 3 };
    kSampleField<Count>.edit( sample ) = 7;
    SW_EXPECT_EQUAL( *sample.getCountAddress(), 7 );
}

SW_TEST_FILE_END()
