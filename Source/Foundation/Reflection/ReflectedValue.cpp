#include "pch.h"

#include "Foundation/Reflection/ReflectedValue.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/atomic.h"
#include "Core/Container/SlotHandle.h"
#include "Core/Math/Color.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/PackedValues.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/FormatString.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/TagRegistry.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimePoint.h"

#include "Foundation/Base/ComponentHandle.h"
#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/EnumInfo.h"
#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectValueOps.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeLookupCache.h"
#include "Foundation/Reflection/TypeRegistry.h"

#include <cstddef>

// -----------------------------------------------------------------------------
// `ReflectBuiltins.xxx` 의 Layout 칸을 C++ 선언과 대조한다 — 멤버 이름 오타 · 형식 · 순서 · 빈틈 · 성분 표시가 어긋나면 Engine 컴파일이 멈춘다.
// 파서는 같은 칸의 멤버 이름으로 레이아웃 스키마의 `offsetof` 를 내므로, 여기서 맞으면 생성 코드도 맞는다(UHT 가 `UScriptStruct` 의 멤버를 컴파일러에 맡기는 것과 같은 자리).
// -----------------------------------------------------------------------------
#define SW_BUILTIN_PP_EXPAND( x )                                                                                 x
#define SW_BUILTIN_PP_COUNT_IMPL( _1, _2, _3, _4, _5, _6, _7, _8, _9, _10, _11, _12, _13, _14, _15, _16, N, ... ) N
#define SW_BUILTIN_PP_COUNT( ... )                                                                                SW_BUILTIN_PP_EXPAND( SW_BUILTIN_PP_COUNT_IMPL( __VA_ARGS__, 16, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1 ) )

// 멤버 하나 — 형식이 성분 형식이고 오프셋이 (자리 × 성분 크기)다. `T` 는 부르는 쪽 구조체의 별칭이다.
#define SW_BUILTIN_MEMBER_CHECK( ElementType, Index, Member )                                                                                 \
    static_assert( std::is_same_v<decltype( T::Member ), ElementType>, "ReflectBuiltins.xxx Layout: member '" #Member "' has another type" ); \
    static_assert( offsetof( T, Member ) == ( Index ) * sizeof( ElementType ), "ReflectBuiltins.xxx Layout: member '" #Member "' is not at its declared slot" );
#define SW_BUILTIN_MEMBER_CHECK_1( E, I, M )       SW_BUILTIN_MEMBER_CHECK( E, I, M )
#define SW_BUILTIN_MEMBER_CHECK_2( E, I, M, ... )  SW_BUILTIN_MEMBER_CHECK( E, I, M ) SW_BUILTIN_PP_EXPAND( SW_BUILTIN_MEMBER_CHECK_1( E, I + 1, __VA_ARGS__ ) )
#define SW_BUILTIN_MEMBER_CHECK_3( E, I, M, ... )  SW_BUILTIN_MEMBER_CHECK( E, I, M ) SW_BUILTIN_PP_EXPAND( SW_BUILTIN_MEMBER_CHECK_2( E, I + 1, __VA_ARGS__ ) )
#define SW_BUILTIN_MEMBER_CHECK_4( E, I, M, ... )  SW_BUILTIN_MEMBER_CHECK( E, I, M ) SW_BUILTIN_PP_EXPAND( SW_BUILTIN_MEMBER_CHECK_3( E, I + 1, __VA_ARGS__ ) )
#define SW_BUILTIN_MEMBER_CHECK_5( E, I, M, ... )  SW_BUILTIN_MEMBER_CHECK( E, I, M ) SW_BUILTIN_PP_EXPAND( SW_BUILTIN_MEMBER_CHECK_4( E, I + 1, __VA_ARGS__ ) )
#define SW_BUILTIN_MEMBER_CHECK_6( E, I, M, ... )  SW_BUILTIN_MEMBER_CHECK( E, I, M ) SW_BUILTIN_PP_EXPAND( SW_BUILTIN_MEMBER_CHECK_5( E, I + 1, __VA_ARGS__ ) )
#define SW_BUILTIN_MEMBER_CHECK_7( E, I, M, ... )  SW_BUILTIN_MEMBER_CHECK( E, I, M ) SW_BUILTIN_PP_EXPAND( SW_BUILTIN_MEMBER_CHECK_6( E, I + 1, __VA_ARGS__ ) )
#define SW_BUILTIN_MEMBER_CHECK_8( E, I, M, ... )  SW_BUILTIN_MEMBER_CHECK( E, I, M ) SW_BUILTIN_PP_EXPAND( SW_BUILTIN_MEMBER_CHECK_7( E, I + 1, __VA_ARGS__ ) )
#define SW_BUILTIN_MEMBER_CHECK_9( E, I, M, ... )  SW_BUILTIN_MEMBER_CHECK( E, I, M ) SW_BUILTIN_PP_EXPAND( SW_BUILTIN_MEMBER_CHECK_8( E, I + 1, __VA_ARGS__ ) )
#define SW_BUILTIN_MEMBER_CHECK_10( E, I, M, ... ) SW_BUILTIN_MEMBER_CHECK( E, I, M ) SW_BUILTIN_PP_EXPAND( SW_BUILTIN_MEMBER_CHECK_9( E, I + 1, __VA_ARGS__ ) )
#define SW_BUILTIN_MEMBER_CHECK_11( E, I, M, ... ) SW_BUILTIN_MEMBER_CHECK( E, I, M ) SW_BUILTIN_PP_EXPAND( SW_BUILTIN_MEMBER_CHECK_10( E, I + 1, __VA_ARGS__ ) )
#define SW_BUILTIN_MEMBER_CHECK_12( E, I, M, ... ) SW_BUILTIN_MEMBER_CHECK( E, I, M ) SW_BUILTIN_PP_EXPAND( SW_BUILTIN_MEMBER_CHECK_11( E, I + 1, __VA_ARGS__ ) )
#define SW_BUILTIN_MEMBER_CHECK_13( E, I, M, ... ) SW_BUILTIN_MEMBER_CHECK( E, I, M ) SW_BUILTIN_PP_EXPAND( SW_BUILTIN_MEMBER_CHECK_12( E, I + 1, __VA_ARGS__ ) )
#define SW_BUILTIN_MEMBER_CHECK_14( E, I, M, ... ) SW_BUILTIN_MEMBER_CHECK( E, I, M ) SW_BUILTIN_PP_EXPAND( SW_BUILTIN_MEMBER_CHECK_13( E, I + 1, __VA_ARGS__ ) )
#define SW_BUILTIN_MEMBER_CHECK_15( E, I, M, ... ) SW_BUILTIN_MEMBER_CHECK( E, I, M ) SW_BUILTIN_PP_EXPAND( SW_BUILTIN_MEMBER_CHECK_14( E, I + 1, __VA_ARGS__ ) )
#define SW_BUILTIN_MEMBER_CHECK_16( E, I, M, ... ) SW_BUILTIN_MEMBER_CHECK( E, I, M ) SW_BUILTIN_PP_EXPAND( SW_BUILTIN_MEMBER_CHECK_15( E, I + 1, __VA_ARGS__ ) )
#define SW_BUILTIN_MEMBERS_CHECK( ElementType, ... )                                                                                                                \
    static_assert( sizeof( T ) == SW_BUILTIN_PP_COUNT( __VA_ARGS__ ) * sizeof( ElementType ), "ReflectBuiltins.xxx Layout: member count does not cover the type" ); \
    SW_BUILTIN_PP_EXPAND( SW_CONCAT( SW_BUILTIN_MEMBER_CHECK_, SW_BUILTIN_PP_COUNT( __VA_ARGS__ ) )( ElementType, 0, __VA_ARGS__ ) )                                \
    static_assert( sw::ReflectBuiltinLayoutCheck::matchesPackedTraits<T, std::is_same_v<ElementType, int32>, SW_BUILTIN_PP_COUNT( __VA_ARGS__ )>(),                 \
                   "ReflectBuiltins.xxx Layout: PackedValueTraits component count or kIntegerComponents disagrees with the layout" );

// Layout 칸 철자마다 — 구조체 `BuiltinLayoutCheck_<정규 이름>` 안에서 그 줄의 Members 칸(`()` · `(_x,_y)`)을 인자로 펼친다(`T` 가 그 타입이다).
// 모양을 더하면(`SW_REFLECT_BUILTIN_LAYOUT_LIST`) 그 철자의 검사를 여기에 적는다 — 없으면 표가 컴파일되지 않는다.
#define SW_BUILTIN_LAYOUT_CHECK_none( ... )
#define SW_BUILTIN_LAYOUT_CHECK_num( ... )                                                                                                        \
    static_assert( std::is_arithmetic_v<T> && std::is_same_v<T, bool> == false, "ReflectBuiltins.xxx Layout: num must be an arithmetic scalar" ); \
    static_assert( ReflectBuiltinInfo::getReflectBuiltinType<T>() == ReflectBuiltinType::Number, "ReflectBuiltins.xxx Layout: num must be the Number class (UI binding · readNumber)" );
#define SW_BUILTIN_LAYOUT_CHECK_f32( ... )   SW_BUILTIN_MEMBERS_CHECK( float32, __VA_ARGS__ )
#define SW_BUILTIN_LAYOUT_CHECK_i32( ... )   SW_BUILTIN_MEMBERS_CHECK( int32, __VA_ARGS__ )
#define SW_BUILTIN_LAYOUT_CHECK_angle( ... ) static_assert( std::is_same_v<T, Radians> && sizeof( T ) == sizeof( float32 ), "ReflectBuiltins.xxx Layout: angle is Radians (one float32)" );
#define SW_BUILTIN_LAYOUT_CHECK_ticks( ... )                                                                                                             \
    static_assert( kIsTimePoint<T> && std::is_same_v<typename T::TickCount, int64> && sizeof( T ) == sizeof( int64 ) && std::is_trivially_copyable_v<T>, \
                   "ReflectBuiltins.xxx Layout: ticks is a TimePoint (one int64 tick count)" );

namespace sw
{
    /** @brief Layout 칸 대조의 도우미입니다. 압축 타입이면 `PackedValueTraits` 의 성분 수 · 정수 표시가 Layout 과 같아야 한다(i32 ↔ `kIntegerComponents`). */
    struct ReflectBuiltinLayoutCheck
    {
        template <typename T, bool bInteger, uint32 kCount>
        static constexpr bool matchesPackedTraits()
        {
            if constexpr ( kIsPackedValue<T> )
                return PackedValueTraits<T>::kComponentCount == kCount && HasIntegerPackedComponents<T>::value == bInteger;
            else
                return true;
        }
    };

    namespace
    {
        // 역할과 모양의 짝 — Interp 는 섞는 길이 있는 모양(`ReflectBuiltinTraits::isInterpLayout`)에만. 파서도 시작할 때 같은 판정으로 멈춘다.
#define SW_REFLECT_BUILTIN_TYPE( CanonicalName, CppType, TextConv, Ns, Widget, Layout, Members, ... )                                                                                       \
    struct BuiltinLayoutCheck_##CanonicalName                                                                                                                                               \
    {                                                                                                                                                                                       \
        using T = CppType;                                                                                                                                                                  \
        SW_BUILTIN_LAYOUT_CHECK_##Layout Members static_assert( ReflectBuiltinTraitTable::get( ReflectBuiltinIndex::k##CanonicalName ).hasRole( ReflectBuiltinRole::Interp ) == false ||    \
                                                                    ReflectBuiltinTraits::isInterpLayout( ReflectBuiltinTraitTable::get( ReflectBuiltinIndex::k##CanonicalName )._layout ), \
                                                                "ReflectBuiltins.xxx: Interp needs a num, f32 or angle layout" );                                                           \
        static_assert( ReflectBuiltinTraitTable::isStateCarried( ReflectBuiltinIndex::k##CanonicalName ),                                                                                   \
                       "ReflectBuiltins.xxx: a State row needs a num, f32, i32 or angle layout or a hand handler (ReflectBuiltinTraitTable::hasStateHandHandler)" );                        \
    };
#include "Core/ReflectionSchema/ReflectBuiltins.xxx"
#undef SW_REFLECT_BUILTIN_TYPE

        /**
         * @brief 정수 @p value 가 정수 형식 T 에 담기면 true 입니다. NaN 은 두 비교가 모두 거짓이라 거절됩니다.
         * @details 위쪽은 열린 상한(`< max + 1`)이다. int64 · uint64 의 max 는 float64 로 바꾸면 2^63 · 2^64 로 올라가서, 닫힌 상한이면 그 경계값이 통과해 `INT64_MIN` 으로 접힌다.
         */
        template <typename T>
        [[nodiscard]] bool isInIntegerRange( const float64 value )
        {
            return static_cast<float64>( std::numeric_limits<T>::lowest() ) <= value && value < static_cast<float64>( std::numeric_limits<T>::max() ) + 1.0;
        }

        /**
         * @brief 성분 하나인 압축 형식 T 의 값 @p value 가 그 형식의 범위(`PackedValueTraits::kRangeMin` ~ `kRangeMax`)에 들면 true 입니다. NaN 은 거절됩니다.
         * @details float32 로 줄이기 전에 float64 에서 거른다(범위를 넘는 float64 를 float32 로 바꾸면 값이 정의되지 않는다).
         */
        template <typename T>
        [[nodiscard]] bool isInPackedRange( const float64 value )
        {
            return static_cast<float64>( PackedValueTraits<T>::kRangeMin ) <= value && value <= static_cast<float64>( PackedValueTraits<T>::kRangeMax );
        }

        /**
         * @brief 정수 값이 정수 형식 T 에 담기면 true 입니다. 정수끼리 견준다(float64 로 견주면 2^53 위의 경계 · int64 max · uint64 의 위쪽 절반이 틀린다).
         * @param bAboveInt64 값이 int64 상한을 넘는 uint64 이고 그 비트가 @p value 에 담겼으면 true 입니다.
         */
        template <typename T>
        [[nodiscard]] bool isInIntegerRange( const int64 value, const bool bAboveInt64 )
        {
            if ( bAboveInt64 )
                return std::is_unsigned_v<T> && sizeof( T ) == sizeof( uint64 );
            if constexpr ( std::is_signed_v<T> )
                return static_cast<int64>( std::numeric_limits<T>::lowest() ) <= value && value <= static_cast<int64>( std::numeric_limits<T>::max() );
            else
                return 0 <= value && static_cast<uint64>( value ) <= static_cast<uint64>( std::numeric_limits<T>::max() );
        }

        /** @brief 바꾸기 전에 원본 값을 한 꼴로 읽어 둔 것입니다 — 숫자거나 글이거나 둘 다 아니거나. 읽기(`read` · `readBuiltin`)와 바꾸기(`convertToBuiltin` · `readEnum`)가 이 타입의 일이다. */
        class ReflectSourceValue
        {
        public:
            ReflectSourceValue()
                : _text{}
                , _floatValue{ 0.0 }
                , _intValue{ 0 }
                , _bNumber{ SW_FALSE }
                , _bInteger{ SW_FALSE }
                , _bAboveInt64{ SW_FALSE }
                , _bText{ SW_FALSE }
            {
            }

            /** @brief 담긴 값을 숫자 · 글로 읽습니다. 내장 타입 · 열거형(이름 글)만 읽힙니다. */
            [[nodiscard]] bool read( const ReflectedValue& in );

            /** @brief 열거형 @p target 의 값으로 읽습니다 — 이름이든 숫자든 `tryParseText` 한 길로, 알려진 값만 받는다(모르는 이름 · 숫자는 false). */
            [[nodiscard]] bool readEnum( const EnumInfo& target, int64& outValue ) const
            {
                if ( _bText )
                    return target.tryParseText( _text, outValue );
                return _bInteger && target.tryParseText( formatInteger(), outValue );
            }

            /** @brief 내장 타입 값 하나를 숫자 · 글로 읽습니다. 숫자도 글도 아닌 타입(벡터 · 핸들 · 행렬)은 글로만 씁니다. */
            template <typename T>
            static void readBuiltin( const void* pValue, ReflectSourceValue& outValue )
            {
                const T& value = *static_cast<const T*>( pValue );
                if constexpr ( std::is_same_v<T, bool> )
                {
                    outValue.setNumber( value ? 1.0 : 0.0, true, value ? 1 : 0 );
                }
                else if constexpr ( std::is_same_v<T, reflected_atomic<bool>> )
                {
                    const bool bValue = value.load( std::memory_order_relaxed );
                    outValue.setNumber( bValue ? 1.0 : 0.0, true, bValue ? 1 : 0 );
                }
                else if constexpr ( std::is_integral_v<T> )
                {
                    if constexpr ( std::is_unsigned_v<T> )
                        outValue.setUnsignedNumber( static_cast<uint64>( value ) );
                    else
                        outValue.setNumber( static_cast<float64>( value ), true, static_cast<int64>( value ) );
                }
                else if constexpr ( std::is_floating_point_v<T> )
                {
                    outValue.setFloatNumber( static_cast<float64>( value ) );
                }
                else if constexpr ( std::is_same_v<T, string> )
                {
                    outValue._text  = value;
                    outValue._bText = SW_TRUE;
                }
                else if constexpr ( std::is_same_v<T, hashed_string> )
                {
                    outValue._text  = string( value.c_str() );
                    outValue._bText = SW_TRUE;
                }
                else if constexpr ( std::is_same_v<T, TagID> )
                {
                    outValue._text  = value.isValid() ? string( value.getString() ) : string();
                    outValue._bText = SW_TRUE;
                }
                else if constexpr ( kIsPackedValue<T> )
                {
                    // 성분이 하나인 압축 타입(half · unorm · snorm)만 숫자로 읽힌다. 무한대 · NaN 은 정수 변환이 정의되지 않으므로 숫자로 읽지 않는다(인자 변환이 거절).
                    if constexpr ( PackedValueTraits<T>::kComponentCount == 1 )
                    {
                        const float32 asFloat = PackedValueTraits<T>::toFloats( value )._arrValue[0];
                        if ( PackedFloats{ { asFloat } }.isInRange<T>() )
                            outValue.setFloatNumber( static_cast<float64>( asFloat ) );
                    }
                }
            }

            /** @brief 원본 값을 내장 타입 T 로 바꿉니다. 숫자 범위를 넘거나 소수를 정수로 바꾸는 것은 거절합니다(조용히 깎지 않게). */
            template <typename T>
            [[nodiscard]] static bool convertToBuiltin( [[maybe_unused]] const ReflectSourceValue& source, [[maybe_unused]] TaskValue& outValue )
            {
                if constexpr ( std::is_same_v<T, bool> || std::is_same_v<T, reflected_atomic<bool>> )
                {
                    bool bValue = false;
                    if ( source._bNumber )
                        bValue = source._floatValue != 0.0;
                    else if ( source._bText == SW_FALSE || StringUtil::tryParseBool( source._text, bValue ) == false )
                        return false;
                    outValue = TaskValue{ T( bValue ) };
                    return true;
                }
                else if constexpr ( std::is_integral_v<T> )
                {
                    const bool bIntegerNumber = source._bNumber != SW_FALSE && source._bInteger != SW_FALSE;
                    if ( bIntegerNumber == false || isInIntegerRange<T>( source._intValue, source._bAboveInt64 == SW_TRUE ) == false )
                        return false;
                    outValue = TaskValue{ static_cast<T>( source._intValue ) };
                    return true;
                }
                else if constexpr ( std::is_floating_point_v<T> )
                {
                    if ( source._bNumber == SW_FALSE )
                        return false;
                    outValue = TaskValue{ static_cast<T>( source._floatValue ) };
                    return true;
                }
                else if constexpr ( std::is_same_v<T, string> )
                {
                    if ( source._bText )
                        outValue = TaskValue{ string( source._text ) };
                    else if ( source._bNumber )
                        outValue = TaskValue{ source._bInteger ? source.formatInteger() : to_string( source._floatValue ) };
                    else
                        return false;
                    return true;
                }
                else if constexpr ( std::is_same_v<T, hashed_string> )
                {
                    if ( source._bText == SW_FALSE )
                        return false;
                    outValue = TaskValue{ hashed_string( source._text.c_str() ) };
                    return true;
                }
                else if constexpr ( std::is_same_v<T, TagID> )
                {
                    if ( source._bText == SW_FALSE )
                        return false;
                    if ( source._text.empty() )
                    {
                        outValue = TaskValue{ TagID{} };
                        return true;
                    }
                    const expected<TagID> tag = TagRegistry::resolve( source._text, "reflected value" );
                    if ( tag.has_value() == false )
                        return false;
                    outValue = TaskValue{ *tag };
                    return true;
                }
                else if constexpr ( kIsFloatVector<T> )
                {
                    constexpr uint32 kCount = sizeof( T ) / sizeof( float32 );
                    float32          arrValue[4]{};
                    if ( source._bText == SW_FALSE || StringUtil::parseExactFloats( source._text, kVectorSeparators, arrValue, kCount ) == false )
                        return false;
                    outValue = TaskValue{ T( arrValue ) };
                    return true;
                }
                else if constexpr ( std::is_same_v<T, quaternion> )
                {
                    float32 arrValue[4]{};
                    if ( source._bText == SW_FALSE || StringUtil::parseExactFloats( source._text, kVectorSeparators, arrValue, 4 ) == false )
                        return false;
                    outValue = TaskValue{ quaternion( arrValue[0], arrValue[1], arrValue[2], arrValue[3] ) };
                    return true;
                }
                else if constexpr ( kIsPackedValue<T> )
                {
                    // 압축 타입은 성분 실수로 받는다. 성분이 하나면 숫자도 받고, 여럿이면 벡터처럼 글(`0.5, 1, 0.25`)만 받는다.
                    // 범위를 넘으면 거절한다 — `fromFloats` 는 자르거나(unorm) 무한대로 보내므로(half) 조용히 다른 값이 되지 않게 한다.
                    using Traits = PackedValueTraits<T>;
                    PackedFloats floats{};
                    if ( Traits::kComponentCount == 1 && source._bNumber )
                    {
                        if ( isInPackedRange<T>( source._floatValue ) == false )
                            return false;
                        floats._arrValue[0] = static_cast<float32>( source._floatValue );
                    }
                    else if ( source._bText == SW_FALSE || StringUtil::parseExactFloats( source._text, kVectorSeparators, floats._arrValue, Traits::kComponentCount ) == false )
                    {
                        return false;
                    }
                    if ( floats.isInRange<T>() == false )
                        return false;
                    outValue = TaskValue{ Traits::fromFloats( floats ) };
                    return true;
                }
                else if constexpr ( kIsTimePoint<T> )
                {
                    // 시각은 틱 수 정수로 받는다(글 처리기와 같은 꼴). 소수는 받지 않는다.
                    int64 count{ 0 };
                    if ( source._bNumber )
                    {
                        if ( source._bInteger == SW_FALSE || source._bAboveInt64 == SW_TRUE )
                            return false;
                        count = source._intValue;
                    }
                    else if ( source._bText == SW_FALSE || StringUtil::parseInt64( StringUtil::trim( source._text ), count ) == false )
                    {
                        return false;
                    }
                    outValue = TaskValue{ T{ count } };
                    return true;
                }
                else if constexpr ( std::is_same_v<T, Duration> )
                {
                    // 시간 길이는 단위를 붙인 정수 나노초 글(`200000000ns`)만 받는다. `formatBuiltin` 과 SerializeContext 글 처리기의 꼴이고, 단위 없는 수는 몇 단위인지 짐작하지 않고 거절한다.
                    string_view text = source._bText ? StringUtil::trim( source._text ) : string_view{};
                    int64       nanoseconds{ 0 };
                    if ( StringUtil::endsWith( text, "ns" ) == false )
                        return false;
                    text.remove_suffix( 2 );
                    if ( StringUtil::parseInt64( text, nanoseconds ) == false )
                        return false;
                    outValue = TaskValue{ Duration::fromNanoseconds( nanoseconds ) };
                    return true;
                }
                else
                {
                    // 행렬 · 핸들은 같은 타입으로만 받는다(같은 타입은 부르는 쪽이 이미 그대로 넘겼다).
                    return false;
                }
            }

        private:
            /** @brief 벡터 · 사원수 글(`1, 2, 3` · `(1 2 3)`)의 구분자입니다. */
            static constexpr string_view kVectorSeparators = " ,()\t";

            /** @brief T 가 float2 · float3 · float4 중 하나인지입니다. */
            template <typename T>
            static constexpr bool kIsFloatVector = std::is_same_v<T, float2> || std::is_same_v<T, float3> || std::is_same_v<T, float4>;

            void setNumber( const float64 value, const bool bInteger, const int64 intValue )
            {
                _bNumber     = SW_TRUE;
                _floatValue  = value;
                _intValue    = intValue;
                _bInteger    = bInteger ? SW_TRUE : SW_FALSE;
                _bAboveInt64 = SW_FALSE;
            }

            /** @brief uint64 정수를 읽어 둡니다. int64 상한을 넘으면 비트를 `_intValue` 에 담고 `_bAboveInt64` 로 표시한다. */
            void setUnsignedNumber( const uint64 value )
            {
                setNumber( static_cast<float64>( value ), true, static_cast<int64>( value ) );
                _bAboveInt64 = value > static_cast<uint64>( std::numeric_limits<int64>::max() ) ? SW_TRUE : SW_FALSE;
            }

            /** @brief 정수 값의 10 진 글입니다. int64 상한을 넘는 uint64 는 부호 없이 쓴다. */
            string formatInteger() const { return _bAboveInt64 == SW_TRUE ? to_string( static_cast<uint64>( _intValue ) ) : to_string( _intValue ); }

            /**
             * @brief 실수 하나를 숫자로 읽어 둡니다. 무한대 · NaN 은 숫자로 읽지 않고(정수 변환이 정의되지 않는다), int64 범위 밖의 유한값은 정수가 아닌 숫자로만 둡니다.
             * @details `static_cast<int64>` 는 범위 밖 · NaN 에서 정의되지 않으므로 변환은 항상 범위 검사(`isInIntegerRange`) 뒤에만 한다.
             */
            void setFloatNumber( const float64 value )
            {
                if ( MathUtil::isFinite( value ) == false )
                    return;
                if ( isInIntegerRange<int64>( value ) )
                {
                    const int64 intValue = static_cast<int64>( value );
                    setNumber( value, value == static_cast<float64>( intValue ), intValue );
                }
                else if ( isInIntegerRange<uint64>( value ) )
                {
                    setUnsignedNumber( static_cast<uint64>( value ) ); // 2^63 위의 float64 는 모두 정수다
                }
                else
                {
                    setNumber( value, false, 0 );
                }
            }

            /** @brief 글을 숫자로도 읽어 둡니다 — 숫자 인자에 글을 넘기는 길(콘솔 · 기본 인자). */
            void parseTextAsNumber()
            {
                const string_view trimmed = StringUtil::trim( _text );
                int64             intValue{ 0 };
                uint64            unsignedValue{ 0 };
                float64           floatValue{ 0.0 };
                bool              bBoolValue{ false };
                if ( StringUtil::parseInt64( trimmed, intValue ) )
                    setNumber( static_cast<float64>( intValue ), true, intValue );
                else if ( StringUtil::parseUint64( trimmed, unsignedValue ) )
                    setUnsignedNumber( unsignedValue );
                else if ( StringUtil::parseDouble( trimmed, floatValue ) )
                    setFloatNumber( floatValue );
                else if ( StringUtil::tryParseBool( trimmed, bBoolValue ) )
                    setNumber( bBoolValue ? 1.0 : 0.0, true, bBoolValue ? 1 : 0 );
            }

        private:
            string  _text;
            float64 _floatValue;
            int64   _intValue;
            uint8   _bNumber     : 1;
            uint8   _bInteger    : 1; ///< 정수 타입에서 왔다(또는 소수부가 없다) — 정수 타입으로 바꿀 수 있다
            uint8   _bAboveInt64 : 1; ///< 정수가 int64 상한을 넘는 uint64 다(비트는 `_intValue` 에 담긴다)
            uint8   _bText       : 1;
        };

        struct ReflectedValueInternal
        {
            static constexpr size_t kBuiltinTypeCount = static_cast<size_t>( ReflectBuiltinIndex::kCount );

            /**
             * @brief 기본 타입 이름 표입니다(`ReflectBuiltins.xxx` 순서).
             * @details 힙을 쓰지 않는 고정 배열이다 — 처음 부르는 쪽(기준선 뒤의 에디터 · UI 바인딩)이 프로세스 끝까지 남는 블록을 만들지 않는다. 글자는 이름 풀이 든다.
             */
            static const array<hashed_string, kBuiltinTypeCount>& getNameTable()
            {
                static const array<hashed_string, kBuiltinTypeCount> s_arrName{ {
#define SW_REFLECT_BUILTIN_TYPE( CanonicalName, ... ) hashed_string( #CanonicalName ),
#include "Core/ReflectionSchema/ReflectBuiltins.xxx"
#undef SW_REFLECT_BUILTIN_TYPE
                } };
                return s_arrName;
            }

            /** @brief 내장 타입 값 하나를 사람이 읽는 글로 씁니다. */
            template <typename T>
            static string formatBuiltin( const void* pValue )
            {
                const T&                                value = *static_cast<const T*>( pValue );
                fixed_string<constant::buffer::kMax512> textBuffer;
                if constexpr ( std::is_same_v<T, bool> )
                {
                    return value ? "true" : "false";
                }
                else if constexpr ( std::is_same_v<T, reflected_atomic<bool>> )
                {
                    return value.load( std::memory_order_relaxed ) ? "true" : "false";
                }
                else if constexpr ( std::is_arithmetic_v<T> )
                {
                    formatstring( textBuffer, "%#", value );
                }
                else if constexpr ( std::is_same_v<T, string> )
                {
                    return value;
                }
                else if constexpr ( std::is_same_v<T, hashed_string> )
                {
                    return string( value.c_str() );
                }
                else if constexpr ( std::is_same_v<T, TagID> )
                {
                    return value.isValid() ? string( value.getString() ) : string();
                }
                else if constexpr ( std::is_same_v<T, float2> )
                {
                    formatstring( textBuffer, "%#, %#", value._x, value._y );
                }
                else if constexpr ( std::is_same_v<T, float3> )
                {
                    formatstring( textBuffer, "%#, %#, %#", value._x, value._y, value._z );
                }
                else if constexpr ( std::is_same_v<T, float4> || std::is_same_v<T, quaternion> )
                {
                    formatstring( textBuffer, "%#, %#, %#, %#", value._x, value._y, value._z, value._w );
                }
                else if constexpr ( std::is_same_v<T, SlotHandle> )
                {
                    formatstring( textBuffer, "%#/%#", value.index(), value.generation() );
                }
                else if constexpr ( std::is_same_v<T, ComponentHandle> )
                {
                    formatstring( textBuffer, "%#/%#", value.objectID(), value.getComponentID() );
                }
                else if constexpr ( std::is_same_v<T, GameObjectHandle> )
                {
                    formatstring( textBuffer, "%#", value.objectID() );
                }
                else if constexpr ( std::is_same_v<T, Duration> )
                {
                    formatstring( textBuffer, "%#ns", value.toNanoseconds() ); // 칸 이름이 없는 글은 단위를 붙인다(SerializeContext 글 처리기와 같은 꼴)
                }
                else if constexpr ( kIsTimePoint<T> )
                {
                    formatstring( textBuffer, "%#", value.count() ); // 틱 수(SerializeContext 글 처리기와 같은 꼴). 단위는 형식이 든다
                }
                else if constexpr ( kIsPackedValue<T> )
                {
                    // 저장된 값을 정확히 나타내는 성분 실수입니다(`PackedValueTraits`). 옥타헤드럴 법선은 방향이 아니라 저장된 좌표 (u, v) 입니다.
                    const PackedFloats floats = PackedValueTraits<T>::toFloats( value );
                    if constexpr ( PackedValueTraits<T>::kComponentCount == 1 )
                        formatstring( textBuffer, "%#", floats._arrValue[0] );
                    else if constexpr ( PackedValueTraits<T>::kComponentCount == 2 )
                        formatstring( textBuffer, "%#, %#", floats._arrValue[0], floats._arrValue[1] );
                    else if constexpr ( PackedValueTraits<T>::kComponentCount == 3 )
                        formatstring( textBuffer, "%#, %#, %#", floats._arrValue[0], floats._arrValue[1], floats._arrValue[2] );
                    else
                        formatstring( textBuffer, "%#, %#, %#, %#", floats._arrValue[0], floats._arrValue[1], floats._arrValue[2], floats._arrValue[3] );
                }
                else
                {
                    static_assert( std::is_same_v<T, float4x4>, "ReflectedValue: 이 내장 타입의 글 서식이 없다 - formatBuiltin 에 분기를 더한다" );
                    formatstring( textBuffer, "<%#>", "float4x4" );
                }
                return textBuffer.toString();
            }

            /** @brief Number 갈래 값 하나를 float64 로 읽습니다. 갈래는 `ReflectBuiltinInfo::getReflectBuiltinType` 하나가 정하므로 숫자 목록을 따로 두지 않습니다. */
            template <typename T>
            [[nodiscard]] static bool readNumberAs( [[maybe_unused]] const void* pValue, [[maybe_unused]] float64& outValue )
            {
                if constexpr ( ReflectBuiltinInfo::getReflectBuiltinType<T>() != ReflectBuiltinType::Number )
                {
                    return false;
                }
                else if constexpr ( kIsPackedValue<T> )
                {
                    static_assert( PackedValueTraits<T>::kComponentCount == 1, "ReflectedValue: Number packed type must have one component" );
                    outValue = static_cast<float64>( PackedValueTraits<T>::toFloats( *static_cast<const T*>( pValue ) )._arrValue[0] );
                    return true;
                }
                else
                {
                    outValue = static_cast<float64>( *static_cast<const T*>( pValue ) );
                    return true;
                }
            }

            /**
             * @brief Number 갈래 값 하나에 float64 를 씁니다. 정수는 가장 가까운 정수로 반올림하고, 그 타입이 담지 못하는 값은 쓰지 않고 거절합니다.
             * @details 조용히 깎거나(정수 · unorm) 무한대로 보내지(half) 않는다. float64 → float32 의 범위 밖 변환은 정의되지 않으므로 먼저 거른다.
             */
            template <typename T>
            [[nodiscard]] static bool writeNumberAs( [[maybe_unused]] void* pValue, [[maybe_unused]] const float64 value )
            {
                if constexpr ( ReflectBuiltinInfo::getReflectBuiltinType<T>() != ReflectBuiltinType::Number )
                {
                    return false;
                }
                else if constexpr ( kIsPackedValue<T> )
                {
                    if ( isInPackedRange<T>( value ) == false )
                        return false;
                    const PackedFloats floats{ { static_cast<float32>( value ) } };
                    if ( floats.isInRange<T>() == false )
                        return false;
                    *static_cast<T*>( pValue ) = PackedValueTraits<T>::fromFloats( floats );
                    return true;
                }
                else if constexpr ( std::is_integral_v<T> )
                {
                    const float64 rounded = MathUtil::round( value );
                    if ( isInIntegerRange<T>( rounded ) == false )
                        return false;
                    *static_cast<T*>( pValue ) = static_cast<T>( rounded );
                    return true;
                }
                else
                {
                    const bool bOutOfRange = MathUtil::isFinite( value ) && MathUtil::abs( value ) > static_cast<float64>( std::numeric_limits<T>::max() );
                    if ( bOutOfRange )
                        return false;
                    *static_cast<T*>( pValue ) = static_cast<T>( value );
                    return true;
                }
            }

            /**
             * @brief Number 갈래 값 하나에 유한한 float64 를 그 타입이 담는 범위로 잘라 씁니다. 정수는 반올림한 뒤 자릅니다. NaN · 무한대 · Number 갈래가 아니면 쓰지 않고 false 입니다.
             * @details 범위 밖 float64 를 그대로 캐스트하면 정의되지 않은 동작이다. int64 · uint64 의 max 는 float64 로 바꾸면 2^63 · 2^64 로 올라가므로 상한은 `>=` 로 비교하고 max 를 직접 넣는다.
             */
            template <typename T>
            [[nodiscard]] static bool writeNumberClampedAs( [[maybe_unused]] void* pValue, [[maybe_unused]] const float64 value )
            {
                if constexpr ( ReflectBuiltinInfo::getReflectBuiltinType<T>() != ReflectBuiltinType::Number )
                {
                    return false;
                }
                else
                {
                    if ( MathUtil::isFinite( value ) == false )
                        return false;
                    T& field = *static_cast<T*>( pValue );
                    if constexpr ( kIsPackedValue<T> )
                    {
                        using Traits = PackedValueTraits<T>;
                        PackedFloats floats{};
                        floats._arrValue[0] = static_cast<float32>( MathUtil::clamp( value, static_cast<float64>( Traits::kRangeMin ), static_cast<float64>( Traits::kRangeMax ) ) );
                        field               = Traits::fromFloats( floats );
                    }
                    else if constexpr ( std::is_integral_v<T> )
                    {
                        const float64 rounded = MathUtil::round( value );
                        if ( rounded >= static_cast<float64>( std::numeric_limits<T>::max() ) )
                            field = std::numeric_limits<T>::max();
                        else if ( rounded <= static_cast<float64>( std::numeric_limits<T>::lowest() ) )
                            field = std::numeric_limits<T>::lowest();
                        else
                            field = static_cast<T>( rounded );
                    }
                    else
                    {
                        const float64 limit = static_cast<float64>( std::numeric_limits<T>::max() );
                        field               = static_cast<T>( MathUtil::clamp( value, -limit, limit ) );
                    }
                    return true;
                }
            }

            /** @brief 정수 · bool 값 하나를 int64 로 읽습니다. 실수 · 압축 타입은 읽지 않습니다(소수부를 조용히 버리지 않게). */
            template <typename T>
            [[nodiscard]] static bool readIntegerAs( [[maybe_unused]] const void* pValue, [[maybe_unused]] int64& outValue )
            {
                if constexpr ( std::is_integral_v<T> )
                {
                    // NOLINTNEXTLINE(bugprone-signed-char-misuse): int8 칸은 글자가 아니라 수다 — 부호 확장이 맞다
                    outValue = static_cast<int64>( *static_cast<const T*>( pValue ) );
                    return true;
                }
                else
                {
                    return false;
                }
            }

            using ReadSourceFunction    = void ( * )( const void* pValue, ReflectSourceValue& out );
            using ConvertSourceFunction = bool ( * )( const ReflectSourceValue& source, TaskValue& outValue );
            using FormatFunction        = string ( * )( const void* pValue );
            using ReadNumberFunction    = bool ( * )( const void* pValue, float64& outValue );
            using ReadIntegerFunction   = bool ( * )( const void* pValue, int64& outValue );
            using WriteNumberFunction   = bool ( * )( void* pValue, float64 value );

            /** @brief 내장 타입 줄마다 읽기 · 바꾸기 · 쓰기입니다. 순서는 `ReflectBuiltinIndex` 와 같습니다(같은 파일을 같은 순서로 include). */
            struct BuiltinRow
            {
                ReadSourceFunction    _pReadSource;
                ConvertSourceFunction _pConvertSource;
                FormatFunction        _pFormat;
                ReadNumberFunction    _pReadNumber;
                ReadIntegerFunction   _pReadInteger;
                WriteNumberFunction   _pWriteNumber;
                WriteNumberFunction   _pWriteNumberClamped;
                ReflectBuiltinType    _class;
                uint8                 _componentCount; ///< `ReflectBuiltinInfo::getBuiltinComponentCount`
                uint8                 _bInteger : 1;   ///< `ReflectBuiltinInfo::isBuiltinInteger`
            };

            static constexpr BuiltinRow kArrBuiltinRow[] = {
#define SW_REFLECT_BUILTIN_TYPE( CanonicalName, CppType, ... )                                   \
    { &ReflectSourceValue::readBuiltin<CppType>, &ReflectSourceValue::convertToBuiltin<CppType>, \
      &formatBuiltin<CppType>, &readNumberAs<CppType>,                                           \
      &readIntegerAs<CppType>, &writeNumberAs<CppType>, &writeNumberClampedAs<CppType>,          \
      ReflectBuiltinInfo::getReflectBuiltinType<CppType>(), ReflectBuiltinTraitTable::get( ReflectBuiltinIndex::k##CanonicalName ).getComponentCount( sizeof( CppType ) ), static_cast<uint8>( std::is_integral_v<CppType> ? SW_TRUE : SW_FALSE ) },
#include "Core/ReflectionSchema/ReflectBuiltins.xxx"
#undef SW_REFLECT_BUILTIN_TYPE
            };

            /** @brief @p builtinIndex 의 줄입니다. 표 밖(`kNone`)이면 nullptr 입니다 — 열거형을 표 번호로 바꾸는 곳은 여기 하나다. */
            [[nodiscard]] static const BuiltinRow* findRow( const ReflectBuiltinIndex builtinIndex )
            {
                if ( ReflectBuiltinIndex::kCount <= builtinIndex )
                    return nullptr;
                return &kArrBuiltinRow[static_cast<size_t>( builtinIndex )];
            }

            /** @brief @p builtinIndex 가 표 안 자리이고 @p pValue 가 있으면 그 줄, 아니면 nullptr 입니다(값 하나를 읽는 공개 함수의 입구). */
            [[nodiscard]] static const BuiltinRow* findReadableRow( const ReflectBuiltinIndex builtinIndex, const void* pValue )
            {
                return pValue != nullptr ? findRow( builtinIndex ) : nullptr;
            }
        };

        bool ReflectSourceValue::read( const ReflectedValue& in )
        {
            const ReflectedValueInternal::BuiltinRow* pRow = ReflectedValueInternal::findRow( ReflectBuiltinInfo::findCanonicalBuiltinIndex( in._typeName ) );
            if ( pRow != nullptr )
            {
                pRow->_pReadSource( in._value.getRawPointer(), *this );
                if ( _bText && _bNumber == SW_FALSE )
                    parseTextAsNumber();
                return _bText || _bNumber;
            }
            const EnumInfo* const pEnumInfo = in.findStoredEnum();
            if ( pEnumInfo == nullptr )
                return false;
            const int64 raw = pEnumInfo->readValueFromMemory( in._value.getRawPointer() );
            setNumber( static_cast<float64>( raw ), true, raw );
            return true;
        }
    } // namespace

    ReflectedValue::ReflectedValue( const hashed_string& typeName, TaskValue value )
        : _typeName{ typeName }
        , _value{ std::move( value ) }
    {
    }

    ReflectedValue ReflectedValue::makeText( string_view text )
    {
        return ReflectedValue( ReflectBuiltinInfo::getBuiltinTypeName( ReflectBuiltinIndex::kstring ), TaskValue{ string( text ) } );
    }

    const hashed_string& ReflectBuiltinInfo::getBuiltinTypeName( const ReflectBuiltinIndex builtinIndex )
    {
        const array<hashed_string, ReflectedValueInternal::kBuiltinTypeCount>& arrListName = ReflectedValueInternal::getNameTable();
        SW_ASSERT( builtinIndex < ReflectBuiltinIndex::kCount );
        return arrListName[static_cast<size_t>( builtinIndex )];
    }

    ReflectBuiltinType ReflectBuiltinInfo::getBuiltinType( const ReflectBuiltinIndex builtinIndex )
    {
        const ReflectedValueInternal::BuiltinRow* pRow = ReflectedValueInternal::findRow( builtinIndex );
        return pRow != nullptr ? pRow->_class : ReflectBuiltinType::Other;
    }

    uint8 ReflectBuiltinInfo::getBuiltinComponentCount( const ReflectBuiltinIndex builtinIndex )
    {
        const ReflectedValueInternal::BuiltinRow* pRow = ReflectedValueInternal::findRow( builtinIndex );
        return pRow != nullptr ? pRow->_componentCount : 0;
    }

    bool ReflectBuiltinInfo::isBuiltinInteger( const ReflectBuiltinIndex builtinIndex )
    {
        const ReflectedValueInternal::BuiltinRow* pRow = ReflectedValueInternal::findRow( builtinIndex );
        return pRow != nullptr && pRow->_bInteger == SW_TRUE;
    }

    bool ReflectBuiltinInfo::readNumber( const ReflectBuiltinIndex builtinIndex, const void* pValue, float64& outValue )
    {
        const ReflectedValueInternal::BuiltinRow* pRow = ReflectedValueInternal::findReadableRow( builtinIndex, pValue );
        return pRow != nullptr && pRow->_pReadNumber( pValue, outValue );
    }

    bool ReflectBuiltinInfo::readInteger( const ReflectBuiltinIndex builtinIndex, const void* pValue, int64& outValue )
    {
        const ReflectedValueInternal::BuiltinRow* pRow = ReflectedValueInternal::findReadableRow( builtinIndex, pValue );
        return pRow != nullptr && pRow->_pReadInteger( pValue, outValue );
    }

    bool ReflectBuiltinInfo::writeNumber( const ReflectBuiltinIndex builtinIndex, void* pValue, const float64 value )
    {
        const ReflectedValueInternal::BuiltinRow* pRow = ReflectedValueInternal::findReadableRow( builtinIndex, pValue );
        return pRow != nullptr && pRow->_pWriteNumber( pValue, value );
    }

    bool ReflectBuiltinInfo::writeNumberClamped( const ReflectBuiltinIndex builtinIndex, void* pValue, const float64 value )
    {
        const ReflectedValueInternal::BuiltinRow* pRow = ReflectedValueInternal::findReadableRow( builtinIndex, pValue );
        return pRow != nullptr && pRow->_pWriteNumberClamped( pValue, value );
    }

    string ReflectBuiltinInfo::formatBuiltin( const ReflectBuiltinIndex builtinIndex, const void* pValue )
    {
        const ReflectedValueInternal::BuiltinRow* pRow = ReflectedValueInternal::findReadableRow( builtinIndex, pValue );
        return pRow != nullptr ? pRow->_pFormat( pValue ) : string();
    }

    ReflectBuiltinIndex ReflectBuiltinInfo::findBuiltinIndex( const hashed_string& typeName, const TypeRegistry& registry )
    {
        const ReflectBuiltinIndex index = findCanonicalBuiltinIndex( typeName );
        if ( index != ReflectBuiltinIndex::kNone || typeName.empty() )
            return index;
        // 별칭(`int` · `sw::string` …)은 레지스트리의 정규 이름으로 다시 찾는다.
        const hashed_string canonical = registry.canonicalTypeName( typeName );
        return canonical == typeName ? ReflectBuiltinIndex::kNone : findCanonicalBuiltinIndex( canonical );
    }

    ReflectBuiltinIndex ReflectBuiltinInfo::findCanonicalBuiltinIndex( const hashed_string& typeName )
    {
        if ( typeName.empty() )
            return ReflectBuiltinIndex::kNone;
        return VectorUtil::findIndex<ReflectBuiltinIndex>( ReflectedValueInternal::getNameTable(), typeName ).value_or( ReflectBuiltinIndex::kNone );
    }

    bool ReflectBuiltinInfo::convertToBuiltin( const ReflectedValue& in, const ReflectBuiltinIndex builtinIndex, TaskValue& outValue )
    {
        const ReflectedValueInternal::BuiltinRow* pRow = ReflectedValueInternal::findRow( builtinIndex );
        if ( pRow == nullptr )
            return false;
        ReflectSourceValue source;
        if ( source.read( in ) == false )
            return false;
        return pRow->_pConvertSource( source, outValue );
    }

    const EnumInfo* ReflectedValue::findStoredEnum() const
    {
        const EnumInfo* const pEnumInfo = EnumNameCache{}.find( _typeName );
        return pEnumInfo != nullptr && _value.getStoredSize() == pEnumInfo->_size ? pEnumInfo : nullptr;
    }

    bool ReflectedValue::readEnumValue( const hashed_string& enumTypeName, int64& outValue ) const
    {
        const EnumInfo* pTarget = EnumNameCache{}.find( enumTypeName );
        if ( pTarget == nullptr )
            return false;
        // 다른 열거형의 값은 받지 않는다 — 숫자가 같아도 뜻이 다르다.
        if ( ReflectBuiltinInfo::findCanonicalBuiltinIndex( _typeName ) == ReflectBuiltinIndex::kNone )
        {
            if ( findStoredEnum() != pTarget )
                return false;
            outValue = pTarget->readValueFromMemory( _value.getRawPointer() );
            return true;
        }
        ReflectSourceValue source;
        return source.read( *this ) && source.readEnum( *pTarget, outValue );
    }

    string ReflectedValue::toText() const
    {
        if ( isEmpty() )
            return string();
        const ReflectedValueInternal::BuiltinRow* pRow = ReflectedValueInternal::findRow( ReflectBuiltinInfo::findCanonicalBuiltinIndex( _typeName ) );
        if ( pRow != nullptr )
            return pRow->_pFormat( _value.getRawPointer() );
        const EnumInfo* const pEnumInfo = findStoredEnum();
        if ( pEnumInfo != nullptr )
        {
            const int64 raw   = pEnumInfo->readValueFromMemory( _value.getRawPointer() );
            const utf8* pName = pEnumInfo->getCStringByValue( raw );
            return pName != nullptr ? string( pName ) : to_string( raw );
        }
        const TypeInfo* const pType = TypeLookupCache{}.find( _typeName ); // 형식을 실행 중에만 알아 남겨 둘 칸이 없다(`EnumNameCache::findEnumName` 과 같다)
        if ( pType != nullptr && pType->_pValueOps != nullptr )
            return pType->_pValueOps->_pToString( _value.getRawPointer() );
        string text = "<";
        text += _typeName.c_str();
        text += ">";
        return text;
    }
} // namespace sw

// 통합 빌드(unity)에서 다음 TU 로 새지 않게 Layout 칸 도우미를 거둔다.
#undef SW_BUILTIN_LAYOUT_CHECK_none
#undef SW_BUILTIN_LAYOUT_CHECK_num
#undef SW_BUILTIN_LAYOUT_CHECK_f32
#undef SW_BUILTIN_LAYOUT_CHECK_i32
#undef SW_BUILTIN_LAYOUT_CHECK_angle
#undef SW_BUILTIN_LAYOUT_CHECK_ticks
#undef SW_BUILTIN_MEMBERS_CHECK
#undef SW_BUILTIN_MEMBER_CHECK
#undef SW_BUILTIN_MEMBER_CHECK_1
#undef SW_BUILTIN_MEMBER_CHECK_2
#undef SW_BUILTIN_MEMBER_CHECK_3
#undef SW_BUILTIN_MEMBER_CHECK_4
#undef SW_BUILTIN_MEMBER_CHECK_5
#undef SW_BUILTIN_MEMBER_CHECK_6
#undef SW_BUILTIN_MEMBER_CHECK_7
#undef SW_BUILTIN_MEMBER_CHECK_8
#undef SW_BUILTIN_MEMBER_CHECK_9
#undef SW_BUILTIN_MEMBER_CHECK_10
#undef SW_BUILTIN_MEMBER_CHECK_11
#undef SW_BUILTIN_MEMBER_CHECK_12
#undef SW_BUILTIN_MEMBER_CHECK_13
#undef SW_BUILTIN_MEMBER_CHECK_14
#undef SW_BUILTIN_MEMBER_CHECK_15
#undef SW_BUILTIN_MEMBER_CHECK_16
#undef SW_BUILTIN_PP_COUNT
#undef SW_BUILTIN_PP_COUNT_IMPL
#undef SW_BUILTIN_PP_EXPAND
