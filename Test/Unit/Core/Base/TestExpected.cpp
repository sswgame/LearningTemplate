#include "pch.h"

#include "Core/Base/expected.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestExpected )

// ------------------------------------------------------------------------------
// sw::expected · sw::optional — 값 · 오류 · 없음, 잇기, 복사 · 이동, 비교
// ------------------------------------------------------------------------------

namespace
{
    sw::expected<int32> parseDigit( utf8 character )
    {
        if ( character < '0' || character > '9' )
        {
            return sw::unexpected( sw::Error{
                sw::Error::Type::InvalidArgument, "not a digit", sw::string_view{ &character, 1 }
            } );
        }
        return character - '0';
    }

    sw::optional<int32> findEven( int32 value )
    {
        if ( value % 2 != 0 )
            return sw::nullopt;
        return value;
    }

    sw::expected<void> requirePositive( int32 value )
    {
        if ( value <= 0 )
            return sw::unexpected( sw::Error{ sw::Error::Type::InvalidArgument, "not positive" } );
        return {};
    }

    struct StepCounter
    {
        int32 _step{ 0 };

        int32 getStep() const { return _step; }
        bool  isStarted() const { return _step > 0; }
    };

    /** @brief 이동 횟수를 셉니다. */
    struct MoveCounter
    {
        int32 _moveCount{ 0 };
        int32 _value{ 0 };

        MoveCounter() = default;
        explicit MoveCounter( int32 value )
            : _value{ value }
        {
        }
        MoveCounter( const MoveCounter& ) = delete;
        MoveCounter( MoveCounter&& other ) noexcept
            : _moveCount{ other._moveCount + 1 }
            , _value{ other._value }
        {
        }
    };

    template <typename TResult>
    TResult makeInPlace( int32 value )
    {
        TResult made{ std::in_place, value };
        made->_value += 1;
        return made;
    }
} // namespace

/**
 * @brief [ExpectedTest] 자리에 만든 결과를 이름으로 돌려주면 값이 한 번도 옮겨지지 않는지 검증
 */
SW_TEST_CASE( ExpectedTest, InPlaceResultIsReturnedWithoutMoves )
{
    const sw::expected<MoveCounter> made  = makeInPlace<sw::expected<MoveCounter>>( 4 );
    const sw::optional<MoveCounter> found = makeInPlace<sw::optional<MoveCounter>>( 7 );
    SW_REQUIRE_TRUE( made.has_value() && found.has_value() );
    SW_EXPECT_EQUAL( 5, made->_value );
    SW_EXPECT_EQUAL( 8, found->_value );
    SW_EXPECT_EQUAL( 0, made->_moveCount );
    SW_EXPECT_EQUAL( 0, found->_moveCount );
}

SW_TEST_CASE( ExpectedTest, ValueAndError )
{
    const sw::expected<int32> seven = parseDigit( '7' );
    SW_REQUIRE_TRUE( seven.has_value() );
    SW_EXPECT_TRUE( static_cast<bool>( seven ) );
    SW_EXPECT_EQUAL( *seven, 7 );
    SW_EXPECT_EQUAL( seven.value(), 7 );
    SW_EXPECT_TRUE( seven == 7 );

    const sw::expected<int32> bad = parseDigit( 'x' );
    SW_REQUIRE_FALSE( bad.has_value() );
    SW_EXPECT_TRUE( bad.error().type() == sw::Error::Type::InvalidArgument );
    SW_EXPECT_TRUE( bad.error().message() == "not a digit" );
    SW_EXPECT_TRUE( bad.error().detail() == "x" );
    SW_EXPECT_EQUAL( bad.value_or( -1 ), -1 );
}

SW_TEST_CASE( ExpectedTest, ErrorDetailIsCopiedAndTruncated )
{
    sw::string_view detail;
    sw::Error       error{ sw::Error::Type::NotFound, "missing" };
    {
        const sw::string temporary( sw::Error::kDetailCapacity + 20, 'a' );
        error.appendDetail( temporary ); // 입력이 사라져도 오류는 제 사본을 든다
    }
    detail = error.detail();
    SW_EXPECT_EQUAL( detail.size(), sw::Error::kDetailCapacity );
    SW_EXPECT_TRUE( detail.front() == 'a' && detail.back() == 'a' );
    error.appendDetail( "more" ); // 꽉 찼으면 버린다
    SW_EXPECT_EQUAL( error.detail().size(), sw::Error::kDetailCapacity );
}

SW_TEST_CASE( ExpectedTest, ErrorPrependDetailKeepsTheFrontAndDropsTheTail )
{
    sw::Error error{ sw::Error::Type::InvalidArgument, "not a number", "x" };
    error.prependDetail( "material 3: " );
    SW_EXPECT_TRUE( error.detail() == "material 3: x" );
    SW_EXPECT_TRUE( error.message() == "not a number" ); // 문장은 안쪽 리터럴 그대로

    sw::Error full{ sw::Error::Type::NotFound, "missing", sw::string( sw::Error::kDetailCapacity, 'b' ) };
    full.prependDetail( "ctx:" ); // 넘치면 원래 대상의 끝을 버린다
    SW_EXPECT_EQUAL( full.detail().size(), sw::Error::kDetailCapacity );
    SW_EXPECT_TRUE( full.detail().substr( 0, 4 ) == "ctx:" && full.detail().back() == 'b' );

    sw::Error huge{ sw::Error::Type::NotFound, "missing", "tail" };
    huge.prependDetail( sw::string( sw::Error::kDetailCapacity + 5, 'c' ) ); // 앞 글이 칸보다 길면 앞 글만 남는다
    SW_EXPECT_EQUAL( huge.detail().size(), sw::Error::kDetailCapacity );
    SW_EXPECT_TRUE( huge.detail().back() == 'c' );
}

SW_TEST_CASE( ExpectedTest, OptionalAlias )
{
    sw::optional<int32> empty;
    SW_EXPECT_FALSE( empty.has_value() );
    SW_EXPECT_TRUE( empty == sw::nullopt );

    empty = 4;
    SW_REQUIRE_TRUE( empty.has_value() );
    SW_EXPECT_EQUAL( *empty, 4 );
    empty.reset();
    SW_EXPECT_FALSE( empty.has_value() );
    empty.emplace( 6 );
    SW_EXPECT_EQUAL( *empty, 6 );
    empty = sw::nullopt;
    SW_EXPECT_FALSE( empty.has_value() );

    SW_EXPECT_TRUE( findEven( 3 ) == sw::nullopt );
    SW_EXPECT_TRUE( findEven( 8 ) == 8 );
    SW_EXPECT_EQUAL( findEven( 5 ).value_or( 0 ), 0 );
}

/** @brief [ExpectedTest] `value( pSubject )` 는 값이 있으면 그 값이고, 없으면 모든 구성에서 계약 위반으로 멈춘다(호출자 글이 보고에 든다) */
SW_TEST_CASE( ExpectedTest, ValueWithSubjectStopsWhenEmpty )
{
    sw::optional<int32> present = 5;
    SW_EXPECT_EQUAL( present.value( SW_FUNCTION_SIGNATURE ), 5 );
    present.value( SW_FUNCTION_SIGNATURE ) = 6;
    SW_EXPECT_EQUAL( *present, 6 );
    const int32 even = findEven( 8 ).value( SW_FUNCTION_SIGNATURE ); // 임시의 값을 참조로 매달지 않게 값으로 먼저 받는다
    SW_EXPECT_EQUAL( even, 8 );

    if constexpr ( sw::test::ScopedAssertCapture::kAssertsAreActive == false )
        return; // 가로채기가 없는 구성에서는 reportFatal 이 프로세스를 끝낸다
    const sw::optional<int32>          empty;
    const sw::test::ScopedAssertCapture capture;
    SW_EXPECT_LOG( SW_ASSERT_LOG_ID );
    (void)empty.value( SW_FUNCTION_SIGNATURE ); // 반환 뒤의 값은 읽지 않는다
    SW_EXPECT_EQUAL( 1u, capture.getCount() );
}

SW_TEST_CASE( ExpectedTest, VoidSpecialization )
{
    SW_EXPECT_TRUE( requirePositive( 3 ).has_value() );
    const sw::expected<void> failed = requirePositive( 0 );
    SW_REQUIRE_FALSE( failed.has_value() );
    SW_EXPECT_TRUE( failed.error().message() == "not positive" );

    sw::expected<void> copy = failed;
    SW_EXPECT_FALSE( copy.has_value() );
    copy.emplace();
    SW_EXPECT_TRUE( copy.has_value() );
}

SW_TEST_CASE( ExpectedTest, Chaining )
{
    const sw::expected<int32> doubled = parseDigit( '4' ).transform( []( int32 value )
    { return value * 2; } );
    SW_REQUIRE_TRUE( doubled.has_value() );
    SW_EXPECT_EQUAL( *doubled, 8 );

    const sw::expected<int32> chained = parseDigit( '3' ).and_then( []( int32 value ) -> sw::expected<int32>
    {
        if ( value < 5 )
            return sw::unexpected( sw::Error{ sw::Error::Type::InvalidArgument, "too small" } );
        return value;
    } );
    SW_REQUIRE_FALSE( chained.has_value() );
    SW_EXPECT_TRUE( chained.error().message() == "too small" );

    const sw::expected<int32> passedError = parseDigit( 'q' ).transform( []( int32 value )
    { return value + 1; } );
    SW_EXPECT_TRUE( passedError.error().message() == "not a digit" );

    const sw::expected<int32> recovered = parseDigit( 'q' ).or_else( []( const sw::Error& ) -> sw::expected<int32>
    { return 0; } );
    SW_EXPECT_TRUE( recovered == 0 );

    const sw::expected<void> afterVoid = requirePositive( 1 ).and_then( []()
    { return requirePositive( -1 ); } );
    SW_EXPECT_FALSE( afterVoid.has_value() );
}

/** @brief [ExpectedTest] `transformWith` 는 값이 있을 때만 객체의 getter 를 부르고, 값이 없으면 없음(오류)을 그대로 넘긴다 */
SW_TEST_CASE( ExpectedTest, TransformWithCallsTheGetterOnlyWhenTheValueIsPresent )
{
    const StepCounter         counter{ 3 };
    const sw::optional<int32> opened = 1;
    SW_EXPECT_TRUE( opened.transformWith( counter, &StepCounter::getStep ) == 3 );
    SW_EXPECT_TRUE( opened.transformWith( counter, &StepCounter::isStarted ) == true );

    const sw::optional<int32> closed;
    SW_EXPECT_TRUE( closed.transformWith( counter, &StepCounter::getStep ) == sw::nullopt );

    const sw::expected<int32> failed = parseDigit( 'x' );
    SW_EXPECT_TRUE( failed.transformWith( counter, &StepCounter::getStep ).error().message() == "not a digit" );
}

SW_TEST_CASE( ExpectedTest, FindValueGivesTheAddressOnlyWhenTheValueIsPresent )
{
    sw::optional<int32> opened = 5;
    SW_EXPECT_TRUE( opened.findValue() == &*opened );
    *opened.findValue() = 6;
    SW_EXPECT_TRUE( *opened == 6 );

    const sw::optional<int32> closed;
    SW_EXPECT_TRUE( closed.findValue() == nullptr );

    const sw::expected<int32> failed = parseDigit( 'x' );
    SW_EXPECT_TRUE( failed.findValue() == nullptr );
}

SW_TEST_CASE( ExpectedTest, CopyMoveKeepsNonTrivialValue )
{
    sw::optional<sw::string> name = sw::string( "alpha" );
    sw::optional<sw::string> copy = name;
    SW_EXPECT_TRUE( copy == sw::string( "alpha" ) );

    sw::optional<sw::string> moved = std::move( copy );
    SW_EXPECT_TRUE( *moved == "alpha" );

    moved = sw::nullopt; // 값 → 없음
    SW_EXPECT_FALSE( moved.has_value() );
    moved = name; // 없음 → 값
    SW_EXPECT_TRUE( *moved == "alpha" );
    SW_EXPECT_EQUAL( moved->size(), static_cast<size_t>( 5 ) );
}

// 값과 오류가 모두 자명 복사면 결과도 자명 복사다(`std::optional` · `std::expected` 와 같다). 손으로 쓴 복사 생성자가 돌아오면 여기서 컴파일이 멈춘다.
static_assert( std::is_trivially_copyable_v<sw::optional<int32>> && std::is_trivially_destructible_v<sw::optional<int32>> );
static_assert( std::is_trivially_copyable_v<sw::expected<int32>> );
static_assert( std::is_trivially_copyable_v<sw::expected<int32, sw::Error::Type>> );
static_assert( std::is_trivially_copyable_v<sw::optional<sw::string>> == false && std::is_copy_constructible_v<sw::optional<sw::string>> );
static_assert( std::is_trivially_copyable_v<sw::expected<sw::string>> == false && std::is_move_assignable_v<sw::expected<sw::string>> );
static_assert( sizeof( sw::optional<int32> ) == 2 * sizeof( int32 ) );

SW_TEST_CASE( ExpectedTest, CopyMoveKeepsTrivialValueAndState )
{
    sw::optional<int32> value = 7;
    sw::optional<int32> copy  = value;
    SW_EXPECT_TRUE( copy == 7 );

    copy = sw::nullopt; // 값 → 없음
    SW_EXPECT_FALSE( copy.has_value() );
    value = copy; // 없음을 대입하면 없음이다(바이트 복사가 상태 깃발까지 옮긴다)
    SW_EXPECT_FALSE( value.has_value() );
    value = 9; // 없음 → 값
    SW_EXPECT_EQUAL( *value, 9 );
    copy = std::move( value );
    SW_EXPECT_EQUAL( copy.value_or( -1 ), 9 );

    sw::expected<int32> failed = parseDigit( 'x' );
    sw::expected<int32> digit  = parseDigit( '4' );
    failed                     = digit; // 오류 → 값
    SW_EXPECT_TRUE( failed == 4 );
    digit = parseDigit( 'y' ); // 값 → 오류
    SW_REQUIRE_FALSE( digit.has_value() );
    SW_EXPECT_TRUE( digit.error().detail() == "y" );
}

SW_TEST_FILE_END()
