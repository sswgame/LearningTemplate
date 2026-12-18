/**
 * @file PackedValues.h
 * @brief 저장 전용 압축 타입과 그 풀이를 한 헤더에 둡니다. 정의는 `half`(IEEE 754 binary16), `unorm` · `snorm`(정규화 정수), `OctahedralNormal`(팔면체 단위 벡터),
 *        `RGB10A2` 이고, 실수 성분 규칙 `PackedValueTraits` 와 32 비트 단어 패킹 `PackUtil` 이 함께 있습니다.
 * @details 모두 GPU 정점 · 텍스처 형식과 같은 비트로 담는 값 형식이고 함께 쓰인다(리플렉션 표 · 직렬화 · 정점 스트림). 압축 형식을 한 헤더에 모으는 것은
 *          언리얼 `PackedVector.h` 와 같은 꼴이다. `unorm8` 같은 별칭도 여기 한 곳에서 정의해 `ReflectBuiltins.xxx` 의 C++ 타입 칸과 어긋나지 않는다.
 */
#pragma once
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/BitUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/Radians.h"
#include "Core/Math/VectorMath.h"

namespace sw
{
    /**
     * @struct half
     * @brief IEEE 754 binary16(부호 1 · 지수 5 · 가수 10 비트) 값 하나입니다. 비트 패턴 `_bits` 만 담습니다.
     */
    struct half final
    {
        /** @brief 담을 수 있는 가장 큰 유한값(65504)입니다. */
        static constexpr float32 kMaxValue = 65504.0f;
        /** @brief 가장 작은 정규수(2^-14)입니다. 이보다 작으면 비정규수라 상대 오차가 커집니다. */
        static constexpr float32 kMinNormalValue = 6.103515625e-5f;
        /** @brief 가장 작은 양수(비정규수 2^-24)입니다. */
        static constexpr float32 kMinSubnormalValue = 5.9604644775390625e-8f;

        uint16 _bits{ 0 };

        /** @brief 비트 패턴을 그대로 담은 값입니다(파일 · GPU 에서 읽은 값을 감쌀 때). */
        [[nodiscard]] static constexpr half fromBits( const uint16 bits ) noexcept
        {
            half result{};
            result._bits = bits;
            return result;
        }

        /**
         * @brief @p value 를 가장 가까운 half 로 반올림합니다(가운데는 짝수 쪽). 범위를 넘으면 무한대, 너무 작으면 0, NaN 은 NaN 입니다.
         */
        [[nodiscard]] static constexpr half fromFloat( const float32 value ) noexcept
        {
            const uint32 floatBits    = BitUtil::floatToBits( value );
            const uint32 absoluteBits = floatBits & kFloatAbsoluteMask;
            const uint32 signBits     = ( floatBits >> kSignShift ) & kSignMask;
            uint32       resultBits   = 0;
            if ( absoluteBits > kFloatInfinityBits )
            {
                resultBits = kExponentMask | kQuietNaNBit | ( ( absoluteBits >> kMantissaShift ) & kMantissaMask );
            }
            else if ( absoluteBits >= kFloatOverflowBits )
            {
                resultBits = kExponentMask;
            }
            else if ( absoluteBits >= kFloatMinNormalBits )
            {
                resultBits = shiftRightRoundEven( absoluteBits - kFloatRebiasBits, kMantissaShift );
            }
            else if ( absoluteBits > kFloatUnderflowBits )
            {
                const uint32 mantissa = ( absoluteBits & kFloatMantissaMask ) | kFloatImplicitOne;
                const uint32 exponent = absoluteBits >> kFloatMantissaBits;
                resultBits            = shiftRightRoundEven( mantissa, kSubnormalShiftBase - exponent );
            }
            return fromBits( static_cast<uint16>( signBits | resultBits ) );
        }

        /** @brief float32 로 풉니다. 모든 half 값(비정규수 · 무한대 · NaN 포함)이 정확히 표현됩니다. */
        [[nodiscard]] constexpr float32 toFloat() const noexcept
        {
            const uint32 bits     = _bits;
            const uint32 signBits = ( bits & kSignMask ) << kSignShift;
            const uint32 exponent = ( bits & kExponentMask ) >> kMantissaBits;
            const uint32 mantissa = bits & kMantissaMask;
            uint32       resultBits{ 0 };
            if ( exponent == kExponentAllOnes )
            {
                resultBits = kFloatInfinityBits | ( mantissa << kMantissaShift );
            }
            else if ( exponent != 0 )
            {
                resultBits = ( ( exponent + kExponentRebias ) << kFloatMantissaBits ) | ( mantissa << kMantissaShift );
            }
            else
            {
                // 0 또는 비정규수: 가수 × 2^-24 가 정확히 나온다.
                resultBits = BitUtil::floatToBits( static_cast<float32>( mantissa ) * kMinSubnormalValue );
            }
            return BitUtil::bitsToFloat( signBits | resultBits );
        }

        /**
         * @brief 유한값은 `toFloat` 와 같고, 무한대 · NaN 은 부호 있는 float32 최대값으로 풉니다.
         * @details 무한대 · NaN 이 거르기 · 합산으로 퍼지면 한 픽셀이 화면 전체를 오염시킨다 — 그런 곳(반사 프로브 캡처 읽기)이 쓴다. NaN 의 부호는 부호 비트를 따른다.
         */
        [[nodiscard]] constexpr float32 toFiniteFloat() const noexcept
        {
            if ( isFinite() )
                return toFloat();
            return ( _bits & kSignMask ) != 0u ? -std::numeric_limits<float32>::max() : std::numeric_limits<float32>::max();
        }

        /** @brief 비트 패턴입니다. */
        [[nodiscard]] constexpr uint16 getBits() const noexcept { return _bits; }
        /** @brief NaN 인가(지수가 모두 1 이고 가수가 0 이 아님). */
        [[nodiscard]] constexpr bool isNaN() const noexcept
        {
            const uint32 bits = _bits;
            return ( bits & kExponentMask ) == kExponentMask && ( bits & kMantissaMask ) != 0;
        }
        /** @brief ±무한대인가. */
        [[nodiscard]] constexpr bool isInfinity() const noexcept
        {
            const uint32 bits = _bits;
            return ( bits & ~kSignMask ) == kExponentMask;
        }
        /** @brief 유한한 값인가(NaN 도 무한대도 아님). */
        [[nodiscard]] constexpr bool isFinite() const noexcept
        {
            const uint32 bits = _bits;
            return ( bits & kExponentMask ) != kExponentMask;
        }

    private:
        // half 쪽 비트 배치
        static constexpr uint32 kSignMask        = 0x8000u;
        static constexpr uint32 kExponentMask    = 0x7C00u;
        static constexpr uint32 kMantissaMask    = 0x03FFu;
        static constexpr uint32 kQuietNaNBit     = 0x0200u;
        static constexpr uint32 kMantissaBits    = 10u;
        static constexpr uint32 kExponentAllOnes = 31u;
        static constexpr uint32 kExponentRebias  = 112u; ///< float32 지수 편향 127 - half 지수 편향 15
        // float32 쪽 비트 배치와 경계
        static constexpr uint32 kSignShift          = 16u; ///< float32 부호 비트(31)를 half 부호 비트(15)로 옮기는 거리
        static constexpr uint32 kMantissaShift      = 13u; ///< 가수 23 비트 - 10 비트
        static constexpr uint32 kFloatMantissaBits  = 23u;
        static constexpr uint32 kFloatMantissaMask  = 0x007FFFFFu;
        static constexpr uint32 kFloatImplicitOne   = 0x00800000u;
        static constexpr uint32 kFloatAbsoluteMask  = 0x7FFFFFFFu;
        static constexpr uint32 kFloatInfinityBits  = 0x7F800000u;
        static constexpr uint32 kFloatOverflowBits  = 0x477FF000u; ///< 65520: 65504 와 65536(무한대) 의 한가운데 — 이상이면 짝수 쪽인 무한대로 간다.
        static constexpr uint32 kFloatMinNormalBits = 0x38800000u; ///< 2^-14: 이상이면 half 정규수
        static constexpr uint32 kFloatUnderflowBits = 0x33000000u; ///< 2^-25: 가장 작은 비정규수의 절반 — 이하이면 0 (가운데는 짝수인 0)
        static constexpr uint32 kFloatRebiasBits    = 0x38000000u; ///< kExponentRebias << 23
        static constexpr uint32 kSubnormalShiftBase = 126u;        ///< 비정규수 가수 오른쪽 이동 = 126 - float32 지수

        /** @brief @p value 를 오른쪽으로 @p shift 칸 밀고, 버려진 부분이 절반을 넘으면(가운데면 짝수 쪽으로) 올립니다. 올림이 지수로 넘어가는 것은 의도한 동작입니다. */
        [[nodiscard]] static constexpr uint32 shiftRightRoundEven( const uint32 value, const uint32 shift ) noexcept
        {
            const uint32 truncated = value >> shift;
            const uint32 remainder = value & ( ( 1u << shift ) - 1u );
            const uint32 halfway   = 1u << ( shift - 1u );
            const bool   bTie      = remainder == halfway;
            const bool   bOdd      = ( truncated & 1u ) != 0u;
            const bool   bRoundUp  = remainder > halfway || ( bTie && bOdd );
            return bRoundUp ? truncated + 1u : truncated;
        }
    };
} // namespace sw

namespace sw
{
    /** @brief half 두 개(x, y)입니다. 저장 전용 — 계산은 `toFloat2` 로 풀어서 합니다. */
    struct half2 final
    {
        half _x{};
        half _y{};

        [[nodiscard]] static constexpr half2 fromFloat2( const float2& value ) noexcept { return half2{ half::fromFloat( value._x ), half::fromFloat( value._y ) }; }
        [[nodiscard]] constexpr float2       toFloat2() const noexcept { return float2{ _x.toFloat(), _y.toFloat() }; }
    };
} // namespace sw

namespace sw
{
    /** @brief half 세 개(x, y, z)입니다. 6 바이트라 배열 원소 사이에 패딩이 없습니다(정렬은 2). 저장 전용입니다. */
    struct half3 final
    {
        half _x{};
        half _y{};
        half _z{};

        [[nodiscard]] static constexpr half3 fromFloat3( const float3& value ) noexcept
        {
            return half3{ half::fromFloat( value._x ), half::fromFloat( value._y ), half::fromFloat( value._z ) };
        }
        [[nodiscard]] constexpr float3 toFloat3() const noexcept { return float3{ _x.toFloat(), _y.toFloat(), _z.toFloat() }; }
    };
} // namespace sw

namespace sw
{
    /** @brief half 네 개(x, y, z, w)입니다. 저장 전용입니다. */
    struct half4 final
    {
        half _x{};
        half _y{};
        half _z{};
        half _w{};

        [[nodiscard]] static constexpr half4 fromFloat4( const float4& value ) noexcept
        {
            return half4{ half::fromFloat( value._x ), half::fromFloat( value._y ), half::fromFloat( value._z ), half::fromFloat( value._w ) };
        }
        [[nodiscard]] constexpr float4 toFloat4() const noexcept { return float4{ _x.toFloat(), _y.toFloat(), _z.toFloat(), _w.toFloat() }; }
    };

    // CPU · GPU 구조체 미러에 쓰이므로 크기 · 정렬을 못 박는다(패딩 없음, 비트 복사 가능).
    static_assert( sizeof( half ) == 2 && alignof( half ) == 2, "half 는 2 바이트다" );
    static_assert( sizeof( half2 ) == 4 && alignof( half2 ) == 2, "half2 는 4 바이트다" );
    static_assert( sizeof( half3 ) == 6 && alignof( half3 ) == 2, "half3 는 6 바이트다" );
    static_assert( sizeof( half4 ) == 8 && alignof( half4 ) == 2, "half4 는 8 바이트다" );
    static_assert( std::is_trivially_copyable_v<half> && std::is_standard_layout_v<half>, "half 는 비트 복사가 가능해야 한다" );
    static_assert( std::is_trivially_copyable_v<half4> && std::is_standard_layout_v<half4>, "half4 는 비트 복사가 가능해야 한다" );
} // namespace sw

namespace sw
{
    /**
     * @struct NormalizedMath
     * @brief 정규화 정수의 양자화 한 걸음입니다. `unorm` · `snorm` · `RGB10A2` 가 같은 반올림을 쓰도록 한 곳에 둡니다.
     */
    struct NormalizedMath
    {
        /** @brief [0, 1] 을 0..@p maxValue 로 양자화합니다. 범위 밖은 자르고 NaN 은 0 입니다. */
        [[nodiscard]] static constexpr uint32 quantizeUnorm( const float32 value, const uint32 maxValue ) noexcept
        {
            if ( value >= 1.0f )
                return maxValue;
            if ( value > 0.0f )
            {
                const float32 scaled  = value * static_cast<float32>( maxValue );
                const float32 rounded = scaled + 0.5f;
                return static_cast<uint32>( rounded );
            }
            return 0u;
        }

        /** @brief [-1, 1] 을 -@p maxValue..@p maxValue 로 양자화합니다. 범위 밖은 자르고 NaN 은 0 입니다. */
        [[nodiscard]] static constexpr int32 quantizeSnorm( const float32 value, const int32 maxValue ) noexcept
        {
            if ( value >= 1.0f )
                return maxValue;
            if ( value <= -1.0f )
                return -maxValue;
            if ( value > 0.0f )
                return static_cast<int32>( quantizeUnorm( value, static_cast<uint32>( maxValue ) ) );
            if ( value < 0.0f )
                return -static_cast<int32>( quantizeUnorm( -value, static_cast<uint32>( maxValue ) ) );
            return 0;
        }
    };
} // namespace sw

namespace sw
{
    /**
     * @struct unorm
     * @brief 부호 없는 정수 @p TStorage 에 [0, 1] 을 담는 값입니다(`unorm8` · `unorm16`).
     */
    template <typename TStorage>
    struct unorm final
    {
        static_assert( std::is_unsigned_v<TStorage>, "unorm 의 저장 정수는 부호 없는 정수다" );

        /** @brief 1.0 을 나타내는 정수입니다(255 · 65535). */
        static constexpr TStorage kMaxRaw = std::numeric_limits<TStorage>::max();

        TStorage _value{ 0 };

        /** @brief 정수 값을 그대로 담습니다(파일 · GPU 에서 읽은 값을 감쌀 때). */
        [[nodiscard]] static constexpr unorm fromRaw( const TStorage raw ) noexcept
        {
            unorm result{};
            result._value = raw;
            return result;
        }
        /** @brief @p value 를 [0, 1] 로 잘라 가장 가까운 단계로 담습니다. NaN 은 0 입니다. */
        [[nodiscard]] static constexpr unorm fromFloat( const float32 value ) noexcept
        {
            return fromRaw( static_cast<TStorage>( NormalizedMath::quantizeUnorm( value, kMaxRaw ) ) );
        }
        /** @brief [0, 1] 실수로 풉니다. 0 → 0.0, 최대 정수 → 정확히 1.0 입니다. */
        [[nodiscard]] constexpr float32 toFloat() const noexcept { return static_cast<float32>( _value ) / static_cast<float32>( kMaxRaw ); }
        /** @brief 정수 값입니다. */
        [[nodiscard]] constexpr TStorage getRaw() const noexcept { return _value; }
    };
} // namespace sw

namespace sw
{
    /**
     * @struct snorm
     * @brief 부호 있는 정수 @p TStorage 에 [-1, 1] 을 담는 값입니다(`snorm8` · `snorm16`). 0 이 정확히 0 입니다.
     */
    template <typename TStorage>
    struct snorm final
    {
        static_assert( std::is_signed_v<TStorage> && std::is_integral_v<TStorage>, "snorm 의 저장 정수는 부호 있는 정수다" );

        /** @brief 1.0 을 나타내는 정수입니다(127 · 32767). */
        static constexpr TStorage kMaxRaw = std::numeric_limits<TStorage>::max();

        TStorage _value{ 0 };

        /** @brief 정수 값을 그대로 담습니다. 정수 최솟값은 풀 때 -1.0 이 됩니다(-최대 와 같은 값). */
        [[nodiscard]] static constexpr snorm fromRaw( const TStorage raw ) noexcept
        {
            snorm result{};
            result._value = raw;
            return result;
        }
        /** @brief @p value 를 [-1, 1] 로 잘라 가장 가까운 단계로 담습니다. NaN 은 0 이고 정수 최솟값은 만들지 않습니다. */
        [[nodiscard]] static constexpr snorm fromFloat( const float32 value ) noexcept
        {
            return fromRaw( static_cast<TStorage>( NormalizedMath::quantizeSnorm( value, static_cast<int32>( kMaxRaw ) ) ) );
        }
        /** @brief [-1, 1] 실수로 풉니다. 최대 정수 → 정확히 1.0, 정수 최솟값 → -1.0 입니다. */
        [[nodiscard]] constexpr float32 toFloat() const noexcept
        {
            const float32 unclamped = static_cast<float32>( _value ) / static_cast<float32>( kMaxRaw );
            return unclamped < -1.0f ? -1.0f : unclamped;
        }
        /** @brief 정수 값입니다. */
        [[nodiscard]] constexpr TStorage getRaw() const noexcept { return _value; }
    };
} // namespace sw

namespace sw
{
    /**
     * @struct NormalizedVector
     * @brief 같은 정규화 정수 @p kCount 개의 묶음입니다(`unorm8x4` 등). 성분 순서는 x, y, z, w(색이면 r, g, b, a)이고 메모리에 그 순서로 놓입니다.
     */
    template <typename TScalar, uint32 kCount>
    struct NormalizedVector final
    {
        static_assert( 2 <= kCount && kCount <= 4, "묶음은 2 ~ 4 개다" );

        TScalar _arrValue[kCount]{};

        /** @brief 실수 @p kCount 개를 성분마다 양자화합니다. */
        [[nodiscard]] static constexpr NormalizedVector fromFloats( const float32 ( &arrValue )[kCount] ) noexcept
        {
            NormalizedVector result{};
            for ( uint32 index = 0; index < kCount; ++index )
            {
                result._arrValue[index] = TScalar::fromFloat( arrValue[index] );
            }
            return result;
        }
        /** @brief 성분마다 실수로 풉니다. */
        constexpr void toFloats( float32 ( &outArrValue )[kCount] ) const noexcept
        {
            for ( uint32 index = 0; index < kCount; ++index )
            {
                outArrValue[index] = _arrValue[index].toFloat();
            }
        }

        /** @brief `float2` 에서 만듭니다(두 개짜리 묶음만). */
        [[nodiscard]] static constexpr NormalizedVector fromFloat2( const float2& value ) noexcept
        {
            static_assert( kCount == 2, "fromFloat2 는 두 개짜리 묶음의 것이다" );
            const float32 arrValue[2]{ value._x, value._y };
            return fromFloats( arrValue );
        }
        /** @brief `float4`(x, y, z, w)에서 만듭니다(네 개짜리 묶음만). */
        [[nodiscard]] static constexpr NormalizedVector fromFloat4( const float4& value ) noexcept
        {
            static_assert( kCount == 4, "fromFloat4 는 네 개짜리 묶음의 것이다" );
            const float32 arrValue[4]{ value._x, value._y, value._z, value._w };
            return fromFloats( arrValue );
        }
        /** @brief `float2` 로 풉니다(두 개짜리 묶음만). */
        [[nodiscard]] constexpr float2 toFloat2() const noexcept
        {
            static_assert( kCount == 2, "toFloat2 는 두 개짜리 묶음의 것이다" );
            return float2{ _arrValue[0].toFloat(), _arrValue[1].toFloat() };
        }
        /** @brief `float4` 로 풉니다(네 개짜리 묶음만). */
        [[nodiscard]] constexpr float4 toFloat4() const noexcept
        {
            static_assert( kCount == 4, "toFloat4 는 네 개짜리 묶음의 것이다" );
            return float4{ _arrValue[0].toFloat(), _arrValue[1].toFloat(), _arrValue[2].toFloat(), _arrValue[3].toFloat() };
        }
    };

    using unorm8  = unorm<uint8>;
    using unorm16 = unorm<uint16>;
    using snorm8  = snorm<int8>;
    using snorm16 = snorm<int16>;

    using unorm8x4  = NormalizedVector<unorm8, 4>;
    using snorm8x4  = NormalizedVector<snorm8, 4>;
    using unorm16x2 = NormalizedVector<unorm16, 2>;
    using snorm16x2 = NormalizedVector<snorm16, 2>;
    using snorm16x4 = NormalizedVector<snorm16, 4>;

    // CPU · GPU 구조체 미러에 쓰이므로 크기 · 정렬을 못 박는다(패딩 없음, 비트 복사 가능).
    static_assert( sizeof( unorm8 ) == 1 && alignof( unorm8 ) == 1, "unorm8 은 1 바이트다" );
    static_assert( sizeof( snorm8 ) == 1 && alignof( snorm8 ) == 1, "snorm8 은 1 바이트다" );
    static_assert( sizeof( unorm16 ) == 2 && alignof( unorm16 ) == 2, "unorm16 은 2 바이트다" );
    static_assert( sizeof( snorm16 ) == 2 && alignof( snorm16 ) == 2, "snorm16 은 2 바이트다" );
    static_assert( sizeof( unorm8x4 ) == 4 && alignof( unorm8x4 ) == 1, "unorm8x4 는 4 바이트다" );
    static_assert( sizeof( snorm8x4 ) == 4 && alignof( snorm8x4 ) == 1, "snorm8x4 는 4 바이트다" );
    static_assert( sizeof( unorm16x2 ) == 4 && alignof( unorm16x2 ) == 2, "unorm16x2 는 4 바이트다" );
    static_assert( sizeof( snorm16x2 ) == 4 && alignof( snorm16x2 ) == 2, "snorm16x2 는 4 바이트다" );
    static_assert( sizeof( snorm16x4 ) == 8 && alignof( snorm16x4 ) == 2, "snorm16x4 는 8 바이트다" );
    static_assert( std::is_trivially_copyable_v<unorm8x4> && std::is_standard_layout_v<unorm8x4>, "unorm8x4 는 비트 복사가 가능해야 한다" );
    static_assert( std::is_trivially_copyable_v<snorm16x4> && std::is_standard_layout_v<snorm16x4>, "snorm16x4 는 비트 복사가 가능해야 한다" );
} // namespace sw

namespace sw
{
    /**
     * @struct OctahedralNormal
     * @brief 옥타헤드럴 좌표 둘(`_u`, `_v`)입니다. 메모리에서 `snorm16x2`(DXGI `R16G16_SNORM`)와 같은 배치라 GPU 가 그대로 `float2` 로 풉니다.
     */
    struct OctahedralNormal final
    {
        snorm16 _u{};
        snorm16 _v{};

        /** @brief 단위 길이가 아니어도 되는 방향 @p direction 을 인코딩합니다. 영벡터 · NaN 은 +z 입니다. */
        [[nodiscard]] static OctahedralNormal fromNormal( const float3& direction ) noexcept
        {
            const float2 octant = encodeOctant( direction );
            return OctahedralNormal{ snorm16::fromFloat( octant._x ), snorm16::fromFloat( octant._y ) };
        }

        /**
         * @brief 단위 길이가 아니어도 되는 방향 @p direction 을 옥타헤드럴 좌표 [-1, 1]^2 로 접습니다(z 가 극, z < 0 은 네 귀퉁이로). 영벡터 · NaN 은 (0, 0) 입니다.
         * @details `decodeOctant` 의 짝이다. 다른 축을 극으로 쓰는 곳(y 가 위인 반사 프로브)은 성분을 바꿔 넘긴다(셰이더 `Octahedral::encode( direction.xzy )`).
         */
        [[nodiscard]] static float2 encodeOctant( const float3& direction ) noexcept
        {
            const float32 sum = MathUtil::abs( direction._x ) + MathUtil::abs( direction._y ) + MathUtil::abs( direction._z );
            float32       u   = 0.0f;
            float32       v   = 0.0f;
            if ( sum > 0.0f )
            {
                u = direction._x / sum;
                v = direction._y / sum;
            }
            if ( direction._z < 0.0f )
            {
                const float32 foldedU = ( 1.0f - MathUtil::abs( v ) ) * getSignNotZero( u );
                const float32 foldedV = ( 1.0f - MathUtil::abs( u ) ) * getSignNotZero( v );
                u                     = foldedU;
                v                     = foldedV;
            }
            return float2{ u, v };
        }

        /** @brief 단위 벡터로 풉니다. */
        [[nodiscard]] float3 toNormal() const noexcept { return decodeOctant( _u.toFloat(), _v.toFloat() ); }

        /**
         * @brief 옥타헤드럴 좌표 (@p u, @p v) ∈ [-1, 1]^2 를 단위 벡터로 풉니다. 셰이더 `Octahedral::decode` 의 식과 같습니다.
         */
        [[nodiscard]] static float3 decodeOctant( const float32 u, const float32 v ) noexcept
        {
            float3 normal{ u, v, 1.0f - MathUtil::abs( u ) - MathUtil::abs( v ) };
            if ( normal._z < 0.0f )
            {
                const float32 foldedX = ( 1.0f - MathUtil::abs( normal._y ) ) * getSignNotZero( normal._x );
                const float32 foldedY = ( 1.0f - MathUtil::abs( normal._x ) ) * getSignNotZero( normal._y );
                normal._x             = foldedX;
                normal._y             = foldedY;
            }
            return normal.normalize();
        }

    private:
        /** @brief 0 을 양수로 보는 부호(+1 / -1)입니다. 셰이더의 `x >= 0 ? 1 : -1` 과 같습니다. */
        [[nodiscard]] static constexpr float32 getSignNotZero( const float32 value ) noexcept { return value >= 0.0f ? 1.0f : -1.0f; }
    };

    // CPU · GPU 구조체 미러에 쓰이므로 크기 · 정렬을 못 박는다(`R16G16_SNORM` 과 같은 4 바이트, 패딩 없음).
    static_assert( sizeof( OctahedralNormal ) == 4 && alignof( OctahedralNormal ) == 2, "OctahedralNormal 은 snorm16 두 개, 4 바이트다" );
    static_assert( sizeof( OctahedralNormal ) == sizeof( snorm16x2 ), "R16G16_SNORM 과 같은 크기다" );
    static_assert( std::is_trivially_copyable_v<OctahedralNormal> && std::is_standard_layout_v<OctahedralNormal>, "OctahedralNormal 은 비트 복사가 가능해야 한다" );
} // namespace sw

namespace sw
{
    /**
     * @struct RGB10A2
     * @brief R · G · B 각 10 비트와 A 2 비트의 unorm 묶음입니다.
     */
    struct SW_API RGB10A2 final
    {
        /** @brief 색 채널 하나의 1.0 정수(1023)입니다. */
        static constexpr uint32 kColorMaxRaw = 1023u;
        /** @brief 알파의 1.0 정수(3)입니다. */
        static constexpr uint32 kAlphaMaxRaw = 3u;

        uint32 _packed{ 0 };

        /** @brief 담긴 `uint32` 를 그대로 감쌉니다(파일 · GPU 에서 읽은 값). */
        [[nodiscard]] static constexpr RGB10A2 fromPacked( const uint32 packed ) noexcept
        {
            RGB10A2 result{};
            result._packed = packed;
            return result;
        }

        /** @brief 정수 채널(R, G, B 는 0..1023, A 는 0..3)로 만듭니다. 범위를 넘은 정수는 비트를 침범하지 않게 자릅니다. */
        [[nodiscard]] static constexpr RGB10A2 fromRaw( const uint32 red, const uint32 green, const uint32 blue, const uint32 alpha ) noexcept
        {
            const uint32 redBits   = red & kColorMaxRaw;
            const uint32 greenBits = green & kColorMaxRaw;
            const uint32 blueBits  = blue & kColorMaxRaw;
            const uint32 alphaBits = alpha & kAlphaMaxRaw;
            return fromPacked( redBits | ( greenBits << kGreenShift ) | ( blueBits << kBlueShift ) | ( alphaBits << kAlphaShift ) );
        }

        /** @brief 실수 채널(x = R, y = G, z = B, w = A)을 0..1 로 잘라 가장 가까운 단계로 담습니다. */
        [[nodiscard]] static constexpr RGB10A2 fromFloat4( const float4& rgba ) noexcept
        {
            return fromRaw( NormalizedMath::quantizeUnorm( rgba._x, kColorMaxRaw ), NormalizedMath::quantizeUnorm( rgba._y, kColorMaxRaw ),
                            NormalizedMath::quantizeUnorm( rgba._z, kColorMaxRaw ), NormalizedMath::quantizeUnorm( rgba._w, kAlphaMaxRaw ) );
        }

        /** @brief 0..1 실수 채널(x = R, y = G, z = B, w = A)로 풉니다. 최대 정수는 정확히 1.0 입니다. */
        [[nodiscard]] constexpr float4 toFloat4() const noexcept
        {
            return float4{ static_cast<float32>( getRed() ) / static_cast<float32>( kColorMaxRaw ), static_cast<float32>( getGreen() ) / static_cast<float32>( kColorMaxRaw ),
                           static_cast<float32>( getBlue() ) / static_cast<float32>( kColorMaxRaw ), static_cast<float32>( getAlpha() ) / static_cast<float32>( kAlphaMaxRaw ) };
        }

        /** @brief 담긴 `uint32` 입니다. */
        [[nodiscard]] constexpr uint32 getPacked() const noexcept { return _packed; }
        /** @brief R 정수(0..1023)입니다. */
        [[nodiscard]] constexpr uint32 getRed() const noexcept { return _packed & kColorMaxRaw; }
        /** @brief G 정수(0..1023)입니다. */
        [[nodiscard]] constexpr uint32 getGreen() const noexcept { return ( _packed >> kGreenShift ) & kColorMaxRaw; }
        /** @brief B 정수(0..1023)입니다. */
        [[nodiscard]] constexpr uint32 getBlue() const noexcept { return ( _packed >> kBlueShift ) & kColorMaxRaw; }
        /** @brief A 정수(0..3)입니다. */
        [[nodiscard]] constexpr uint32 getAlpha() const noexcept { return ( _packed >> kAlphaShift ) & kAlphaMaxRaw; }

    private:
        static constexpr uint32 kGreenShift = 10u;
        static constexpr uint32 kBlueShift  = 20u;
        static constexpr uint32 kAlphaShift = 30u;
    };

    // CPU · GPU 구조체 미러에 쓰이므로 크기 · 정렬을 못 박는다(`R10G10B10A2_UNORM` 과 같은 4 바이트, 패딩 없음).
    static_assert( sizeof( RGB10A2 ) == 4 && alignof( RGB10A2 ) == 4, "RGB10A2 는 uint32 하나, 4 바이트다" );
    static_assert( std::is_trivially_copyable_v<RGB10A2> && std::is_standard_layout_v<RGB10A2>, "RGB10A2 는 비트 복사가 가능해야 한다" );
} // namespace sw

namespace sw
{
    /**
     * @struct PackUtil
     * @brief 32 비트 단어 하나와 실수 묶음 사이의 패킹입니다(셰이더 `pack.hlsli` 의 `PackUtil` 짝). GPU 구조체 · 버퍼 단어를 CPU 에서 만들고 읽을 때 씁니다.
     * @details 셰이더 `Content/engine/shaders/pack.hlsli` 의 `PackUtil` 과 이름 · 인자 순서 · 비트 배치가 같습니다. 한쪽을 고치면 다른 쪽도 고칩니다.
     *          단어 안 순서는 모두 x(첫 성분)가 아래 비트입니다(DXGI R8G8B8A8 · R16G16 · R10G10B10A2 · R9G9B9E5 와 같은 배치, 리틀 엔디언 메모리의 바이트 순서).
     *          성분 하나의 양자화는 위의 저장 타입(`unorm` · `snorm` · `half` · `RGB10A2`)이 정본이고, 이 도우미는 그것을 단어로 묶기만 합니다.
     *          상용 엔진의 대응: 언리얼 `BitPacking.ush` · `PackUnitVector` 와 C++ `FPackedNormal` 짝, DirectXMath `XMConvertFloatToHalf`.
     *          - unorm(8 · 16 · RGB10A2): [0, 1] 로 자르고 가장 가까운 단계, 가운데는 위로(0 에서 먼 쪽). NaN 은 0, 음의 0 은 0.
     *          - snorm(8 · 16): [-1, 1] 로 자르고 가장 가까운 단계, 가운데는 0 에서 먼 쪽. NaN 은 0, 음의 0 은 0. 정수 최솟값은 만들지 않고 풀면 -1.
     *          - half: IEEE 754 binary16, 가장 가까운 값이고 가운데는 짝수 쪽. 65520 이상은 무한대, 2^-25 이하는 0(부호 유지, 음의 0 은 0x8000),
     *            그 사이는 비정규수, NaN 은 조용한 NaN(위의 `half`). 셰이더도 f32tof16 대신 같은 비트 연산을 써서 비트까지 같습니다.
     *          - RGB9E5: 음수는 0, 65408 위는 65408 로 자릅니다. NaN 입력은 정의하지 않습니다(부르는 쪽이 거릅니다). 담기는 CPU 만, 풀기는 양쪽입니다.
     *          - 담기(실수 → 정수)는 같은 입력이면 셰이더와 비트까지 같고, 풀기(정수 → 실수)는 같은 식(정수 / 최댓값)이지만 GPU 나눗셈은 2.5 ulp 까지 허용되어
     *            ulp 안에서 다를 수 있습니다.
     *          - `extractBits` · `insertBits` 의 count 는 1..32, offset + count <= 32 입니다(셰이더에서 시프트 32 를 피하는 꼴과 같게).
     */
    struct PackUtil
    {
        /** @brief @p value 의 @p offset 비트부터 @p count 비트를 꺼냅니다. */
        [[nodiscard]] static constexpr uint32 extractBits( const uint32 value, const uint32 offset, const uint32 count ) noexcept
        {
            return ( value >> offset ) & computeFieldMask( count );
        }
        /** @brief @p value 의 @p offset 비트부터 @p count 비트를 @p field 로 바꿉니다(넘치는 위쪽 비트는 버립니다). */
        [[nodiscard]] static constexpr uint32 insertBits( const uint32 value, const uint32 field, const uint32 offset, const uint32 count ) noexcept
        {
            const uint32 mask = computeFieldMask( count ) << offset;
            return ( value & ~mask ) | ( ( field << offset ) & mask );
        }

        /** @brief 네 성분을 unorm8 넷으로 묶습니다(x 가 아래 바이트 — R8G8B8A8_UNORM). */
        [[nodiscard]] static constexpr uint32 packUnorm8x4( const float4& value ) noexcept
        {
            return NormalizedMath::quantizeUnorm( value._x, unorm8::kMaxRaw ) | ( NormalizedMath::quantizeUnorm( value._y, unorm8::kMaxRaw ) << 8 ) |
                   ( NormalizedMath::quantizeUnorm( value._z, unorm8::kMaxRaw ) << 16 ) | ( NormalizedMath::quantizeUnorm( value._w, unorm8::kMaxRaw ) << 24 );
        }
        /** @brief `packUnorm8x4` 의 역입니다. */
        [[nodiscard]] static constexpr float4 unpackUnorm8x4( const uint32 packed ) noexcept
        {
            return float4{ toUnorm8( packed ), toUnorm8( packed >> 8 ), toUnorm8( packed >> 16 ), toUnorm8( packed >> 24 ) };
        }

        /** @brief 네 성분을 snorm8 넷으로 묶습니다(x 가 아래 바이트 — R8G8B8A8_SNORM). */
        [[nodiscard]] static constexpr uint32 packSnorm8x4( const float4& value ) noexcept
        {
            return toSnorm8Bits( value._x ) | ( toSnorm8Bits( value._y ) << 8 ) | ( toSnorm8Bits( value._z ) << 16 ) | ( toSnorm8Bits( value._w ) << 24 );
        }
        /** @brief `packSnorm8x4` 의 역입니다. */
        [[nodiscard]] static constexpr float4 unpackSnorm8x4( const uint32 packed ) noexcept
        {
            return float4{ toSnorm8( packed ), toSnorm8( packed >> 8 ), toSnorm8( packed >> 16 ), toSnorm8( packed >> 24 ) };
        }

        /** @brief 두 성분을 unorm16 둘로 묶습니다(x 가 아래 16 비트 — R16G16_UNORM). */
        [[nodiscard]] static constexpr uint32 packUnorm16x2( const float2& value ) noexcept
        {
            return NormalizedMath::quantizeUnorm( value._x, unorm16::kMaxRaw ) | ( NormalizedMath::quantizeUnorm( value._y, unorm16::kMaxRaw ) << 16 );
        }
        /** @brief `packUnorm16x2` 의 역입니다. */
        [[nodiscard]] static constexpr float2 unpackUnorm16x2( const uint32 packed ) noexcept
        {
            return float2{ unorm16::fromRaw( static_cast<uint16>( packed ) ).toFloat(), unorm16::fromRaw( static_cast<uint16>( packed >> 16 ) ).toFloat() };
        }

        /** @brief 두 성분을 snorm16 둘로 묶습니다(x 가 아래 16 비트 — R16G16_SNORM). */
        [[nodiscard]] static constexpr uint32 packSnorm16x2( const float2& value ) noexcept
        {
            return toSnorm16Bits( value._x ) | ( toSnorm16Bits( value._y ) << 16 );
        }
        /** @brief `packSnorm16x2` 의 역입니다. */
        [[nodiscard]] static constexpr float2 unpackSnorm16x2( const uint32 packed ) noexcept
        {
            return float2{ snorm16::fromRaw( static_cast<int16>( static_cast<uint16>( packed ) ) ).toFloat(),
                           snorm16::fromRaw( static_cast<int16>( static_cast<uint16>( packed >> 16 ) ) ).toFloat() };
        }

        /** @brief RGB 10 비트 셋 + A 2 비트로 묶습니다(R 이 아래 비트 — R10G10B10A2_UNORM). */
        [[nodiscard]] static constexpr uint32 packRGB10A2( const float4& value ) noexcept { return RGB10A2::fromFloat4( value ).getPacked(); }
        /** @brief `packRGB10A2` 의 역입니다. */
        [[nodiscard]] static constexpr float4 unpackRGB10A2( const uint32 packed ) noexcept { return RGB10A2::fromPacked( packed ).toFloat4(); }

        /** @brief float32 → half 비트(아래 16 비트)입니다. 셰이더 `PackUtil::packHalf` 의 짝입니다. */
        [[nodiscard]] static constexpr uint32 packHalf( const float32 value ) noexcept { return half::fromFloat( value ).getBits(); }
        /** @brief half 비트(아래 16 비트) → float32 입니다. 위쪽 16 비트는 무시합니다. */
        [[nodiscard]] static constexpr float32 unpackHalf( const uint32 bits ) noexcept { return half::fromBits( static_cast<uint16>( bits ) ).toFloat(); }
        /** @brief 두 성분을 half 둘로 묶습니다(x 가 아래 16 비트 — R16G16_FLOAT). */
        [[nodiscard]] static constexpr uint32 packHalf2x16( const float2& value ) noexcept { return packHalf( value._x ) | ( packHalf( value._y ) << 16 ); }
        /** @brief `packHalf2x16` 의 역입니다. */
        [[nodiscard]] static constexpr float2 unpackHalf2x16( const uint32 packed ) noexcept { return float2{ unpackHalf( packed ), unpackHalf( packed >> 16 ) }; }

        /** @brief RGB(음수 아님)를 공유 지수 32 비트(R9G9B9E5_SHAREDEXP — 가수 9 비트 셋, 위 5 비트 지수 · 편향 15)로 접습니다. 음수는 0, 65408 위는 65408 입니다. */
        [[nodiscard]] static uint32 packRGB9E5( const float3& value ) noexcept
        {
            const float32 red        = MathUtil::clamp( value._x, 0.0f, kRGB9E5MaxValue );
            const float32 green      = MathUtil::clamp( value._y, 0.0f, kRGB9E5MaxValue );
            const float32 blue       = MathUtil::clamp( value._z, 0.0f, kRGB9E5MaxValue );
            const float32 maxChannel = MathUtil::max( red, MathUtil::max( green, blue ) );
            if ( maxChannel <= 0.0f )
                return 0u;
            // 채널이 kRGB9E5MaxValue 아래라 log2 는 15 를 넘지 않는다. NaN 채널은 아래 끝으로 간다.
            int32 sharedExponent = MathUtil::floorToIntClamped<int32>( MathUtil::log2( maxChannel ), -kRGB9E5ExponentBias - 1, kRGB9E5ExponentBias ) + 1 + kRGB9E5ExponentBias;
            if ( MathUtil::floor( maxChannel / computeRGB9E5Scale( sharedExponent ) + 0.5f ) > static_cast<float32>( kRGB9E5MantissaMask ) )
                ++sharedExponent;
            const float32 scale = computeRGB9E5Scale( sharedExponent );
            return quantizeRGB9E5Mantissa( red, scale ) | ( quantizeRGB9E5Mantissa( green, scale ) << kRGB9E5MantissaBits ) |
                   ( quantizeRGB9E5Mantissa( blue, scale ) << ( kRGB9E5MantissaBits * 2u ) ) | ( static_cast<uint32>( sharedExponent ) << kRGB9E5ExponentShift );
        }
        /** @brief `packRGB9E5` 의 역입니다(셰이더 `PackUtil::unpackRGB9E5` 와 같은 식). */
        [[nodiscard]] static float3 unpackRGB9E5( const uint32 packed ) noexcept
        {
            const float32 scale = computeRGB9E5Scale( static_cast<int32>( packed >> kRGB9E5ExponentShift ) );
            return float3{ static_cast<float32>( extractBits( packed, 0u, kRGB9E5MantissaBits ) ) * scale,
                           static_cast<float32>( extractBits( packed, kRGB9E5MantissaBits, kRGB9E5MantissaBits ) ) * scale,
                           static_cast<float32>( extractBits( packed, kRGB9E5MantissaBits * 2u, kRGB9E5MantissaBits ) ) * scale };
        }

    private:
        static constexpr uint32  kRGB9E5MantissaBits  = 9u;
        static constexpr uint32  kRGB9E5MantissaMask  = ( 1u << kRGB9E5MantissaBits ) - 1u;
        static constexpr uint32  kRGB9E5ExponentShift = kRGB9E5MantissaBits * 3u;
        static constexpr int32   kRGB9E5ExponentBias  = 15;
        static constexpr float32 kRGB9E5MaxValue      = 65408.0f; ///< (2^9 - 1) / 2^9 × 2^(31 - 15)

        static constexpr uint32 kWordBits = 32u;

        /** @brief 아래 @p count 비트가 켜진 마스크입니다(count 32 도 시프트 32 없이 — 셰이더와 같은 꼴). */
        [[nodiscard]] static constexpr uint32 computeFieldMask( const uint32 count ) noexcept { return 0xFFFFFFFFu >> ( kWordBits - count ); }
        /** @brief 아래 바이트 하나를 unorm8 로 풉니다. */
        [[nodiscard]] static constexpr float32 toUnorm8( const uint32 packed ) noexcept { return unorm8::fromRaw( static_cast<uint8>( packed ) ).toFloat(); }
        /** @brief 아래 바이트 하나를 snorm8 로 풉니다. */
        [[nodiscard]] static constexpr float32 toSnorm8( const uint32 packed ) noexcept
        {
            return snorm8::fromRaw( static_cast<int8>( static_cast<uint8>( packed ) ) ).toFloat();
        }
        /** @brief snorm8 양자화 정수를 2 의 보수 그대로 아래 8 비트에 놓습니다. */
        [[nodiscard]] static constexpr uint32 toSnorm8Bits( const float32 value ) noexcept
        {
            return static_cast<uint8>( snorm8::fromFloat( value ).getRaw() );
        }
        /** @brief snorm16 양자화 정수를 2 의 보수 그대로 아래 16 비트에 놓습니다. */
        [[nodiscard]] static constexpr uint32 toSnorm16Bits( const float32 value ) noexcept
        {
            return static_cast<uint16>( snorm16::fromFloat( value ).getRaw() );
        }
        /** @brief 공유 지수 @p sharedExponent 의 가수 한 눈금입니다(2^(지수 - 치우침 - 가수 비트)). */
        [[nodiscard]] static float32 computeRGB9E5Scale( const int32 sharedExponent ) noexcept
        {
            return MathUtil::pow( 2.0f, static_cast<float32>( sharedExponent - kRGB9E5ExponentBias - static_cast<int32>( kRGB9E5MantissaBits ) ) );
        }
        /** @brief 채널 하나를 눈금 @p scale 의 가수로 둥글립니다(마스크 위는 자릅니다). */
        [[nodiscard]] static uint32 quantizeRGB9E5Mantissa( const float32 value, const float32 scale ) noexcept
        {
            return MathUtil::floorToIntClamped<uint32>( value / scale + 0.5f, 0u, kRGB9E5MantissaMask );
        }
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 압축 타입 값 하나의 실수 성분입니다. 쓰는 성분은 앞쪽 `kComponentCount` 개이고 나머지는 0 입니다.
     * @details 압축 타입을 실수 성분 묶음으로 푸는 정의는 `PackedValueTraits<T>` 한 곳입니다. 리플렉션 · 직렬화 · 에디터 인스펙터가 압축 타입을 값으로 다루는
     *          길은 모두 이 특성을 지납니다. 글(`0.5,1,0.25`), 인자 변환(`ReflectedValue`), 인스펙터 위젯은 타입마다 분기를 두지 않고 `toFloats` · `fromFloats` 만
     *          부릅니다. 압축 타입을 `ReflectBuiltins.xxx` 에 더하고 특수화를 빠뜨리면 글 처리기 등록(`SerializeContext::makeDefault`)이 컴파일되지 않습니다.
     *          - 성분 규칙: `toFloats` 는 저장된 값을 정확히 나타내는 실수를 성분 순서대로 돌려주고, `fromFloats` 는 그 실수를 다시 같은 비트로 담습니다
     *            (`fromFloats( toFloats( v ) )` 가 비트까지 같습니다. 예외 둘: `snorm` 의 정수 최솟값은 `-최대` 로, `half` NaN 은 페이로드 위쪽 10 비트만 남는 NaN 으로 갑니다).
     *            그래서 글 왕복이 자릿수를 잃지 않습니다. `OctahedralNormal` 의 성분은 저장된 좌표 (u, v) 입니다. 방향 xyz 로 풀고 다시 담으면
     *            양자화 한 칸 안에서 비트가 흔들릴 수 있어 글 왕복이 같은 비트를 지키지 못합니다.
     *            `Radians` 의 성분은 도입니다(데이터 · 인스펙터의 단위). 도 `float32` 로 반올림하므로 왕복이 라디안 한 ulp 안에서 흔들릴 수 있고,
     *            `toFloats` 는 같은 라디안으로 돌아오는 도 중 가장 짧은 십진수를 고른다(손으로 쓴 `2.5` 가 다시 저장해도 `2.5` 다).
     *          - 범위: `kRangeMin` · `kRangeMax` 는 `fromFloats` 가 조용히 자르거나 무한대로 보내지 않는 성분 범위입니다. 읽는 쪽이 범위 밖 입력을 거절할 때 씁니다
     *            (정수 필드가 범위를 넘는 글을 거절하는 것과 같은 규칙). NaN 은 범위 밖입니다.
     *          - 압축 타입이 아닌 `T` 의 `PackedValueTraits<T>` 는 비어 있어 `kIsPackedValue<T>` 가 false 입니다.
     */
    struct PackedFloats
    {
        static constexpr uint32 kMaxCount = 4;

        float32 _arrValue[kMaxCount]{};

        /**
         * @brief 앞쪽 `kComponentCount` 개 성분이 모두 `T` 의 범위 안(경계 포함)인지입니다. NaN 과 무한대는 범위 밖입니다.
         * @details 읽는 쪽(글 · 인자 변환)이 `fromFloats` 에 넘기기 전에 부릅니다. `fromFloats` 는 범위 밖을 자르거나(`unorm`) 무한대로 보내므로(`half`),
         *          그대로 두면 "5" 를 받은 `unorm8` 이 말없이 1 이 됩니다. 몸통은 성분 규칙(`PackedValueTraits`) 뒤에 둔다.
         */
        template <typename T>
        [[nodiscard]] constexpr bool isInRange() const noexcept;
    };
} // namespace sw

namespace sw
{
    /** @brief 압축 타입 @p T 의 성분 규칙입니다. 압축 타입마다 특수화하고, 아닌 타입은 비어 있습니다. */
    template <typename T>
    struct PackedValueTraits
    {
    };
} // namespace sw

namespace sw
{
    template <typename T, typename = void>
    struct IsPackedValue : std::false_type
    {
    };

    template <typename T>
    struct IsPackedValue<T, std::void_t<decltype( PackedValueTraits<T>::kComponentCount )>> : std::true_type
    {
    };

    /** @brief @p T 가 `PackedValueTraits` 특수화를 가진 압축 타입인지입니다. */
    template <typename T>
    inline constexpr bool kIsPackedValue = IsPackedValue<T>::value;
} // namespace sw

namespace sw
{
    /** @brief 성분이 하나인 압축 타입(`half` · `unorm` · `snorm`)의 공통 풀이입니다. 범위는 특수화가 채웁니다. */
    template <typename T>
    struct PackedScalarTraits
    {
        static constexpr uint32 kComponentCount = 1;

        [[nodiscard]] static constexpr PackedFloats toFloats( const T& value ) noexcept
        {
            PackedFloats result{};
            result._arrValue[0] = value.toFloat();
            return result;
        }
        [[nodiscard]] static constexpr T fromFloats( const PackedFloats& floats ) noexcept { return T::fromFloat( floats._arrValue[0] ); }
    };

    template <>
    struct PackedValueTraits<half> : PackedScalarTraits<half>
    {
        static constexpr float32 kRangeMin  = -half::kMaxValue;
        static constexpr float32 kRangeMax  = half::kMaxValue;
        static constexpr float32 kDragSpeed = 0.01f;
    };

    template <typename TStorage>
    struct PackedValueTraits<unorm<TStorage>> : PackedScalarTraits<unorm<TStorage>>
    {
        static constexpr float32 kRangeMin  = 0.0f;
        static constexpr float32 kRangeMax  = 1.0f;
        static constexpr float32 kDragSpeed = 0.005f;
    };

    template <typename TStorage>
    struct PackedValueTraits<snorm<TStorage>> : PackedScalarTraits<snorm<TStorage>>
    {
        static constexpr float32 kRangeMin  = -1.0f;
        static constexpr float32 kRangeMax  = 1.0f;
        static constexpr float32 kDragSpeed = 0.005f;
    };
} // namespace sw

namespace sw
{
    /** @brief 정규화 정수 묶음(`unorm8x4` · `snorm16x2` …)입니다. 성분은 메모리 순서이고 범위는 성분 하나의 범위입니다. */
    template <typename TScalar, uint32 kCount>
    struct PackedValueTraits<NormalizedVector<TScalar, kCount>>
    {
        static_assert( kCount <= PackedFloats::kMaxCount, "PackedFloats 가 담는 성분 수를 넘는다" );

        using Value = NormalizedVector<TScalar, kCount>;

        static constexpr uint32  kComponentCount = kCount;
        static constexpr float32 kRangeMin       = PackedValueTraits<TScalar>::kRangeMin;
        static constexpr float32 kRangeMax       = PackedValueTraits<TScalar>::kRangeMax;
        static constexpr float32 kDragSpeed      = PackedValueTraits<TScalar>::kDragSpeed;

        [[nodiscard]] static constexpr PackedFloats toFloats( const Value& value ) noexcept
        {
            PackedFloats result{};
            for ( uint32 index = 0; index < kCount; ++index )
            {
                result._arrValue[index] = value._arrValue[index].toFloat();
            }
            return result;
        }
        [[nodiscard]] static constexpr Value fromFloats( const PackedFloats& floats ) noexcept
        {
            Value result{};
            for ( uint32 index = 0; index < kCount; ++index )
            {
                result._arrValue[index] = TScalar::fromFloat( floats._arrValue[index] );
            }
            return result;
        }
    };

    template <>
    struct PackedValueTraits<half2>
    {
        static constexpr uint32  kComponentCount = 2;
        static constexpr float32 kRangeMin       = PackedValueTraits<half>::kRangeMin;
        static constexpr float32 kRangeMax       = PackedValueTraits<half>::kRangeMax;
        static constexpr float32 kDragSpeed      = PackedValueTraits<half>::kDragSpeed;

        [[nodiscard]] static constexpr PackedFloats toFloats( const half2& value ) noexcept
        {
            PackedFloats result{};
            result._arrValue[0] = value._x.toFloat();
            result._arrValue[1] = value._y.toFloat();
            return result;
        }
        [[nodiscard]] static constexpr half2 fromFloats( const PackedFloats& floats ) noexcept
        {
            return half2{ half::fromFloat( floats._arrValue[0] ), half::fromFloat( floats._arrValue[1] ) };
        }
    };

    template <>
    struct PackedValueTraits<half3>
    {
        static constexpr uint32  kComponentCount = 3;
        static constexpr float32 kRangeMin       = PackedValueTraits<half>::kRangeMin;
        static constexpr float32 kRangeMax       = PackedValueTraits<half>::kRangeMax;
        static constexpr float32 kDragSpeed      = PackedValueTraits<half>::kDragSpeed;

        [[nodiscard]] static constexpr PackedFloats toFloats( const half3& value ) noexcept
        {
            PackedFloats result{};
            result._arrValue[0] = value._x.toFloat();
            result._arrValue[1] = value._y.toFloat();
            result._arrValue[2] = value._z.toFloat();
            return result;
        }
        [[nodiscard]] static constexpr half3 fromFloats( const PackedFloats& floats ) noexcept
        {
            return half3{ half::fromFloat( floats._arrValue[0] ), half::fromFloat( floats._arrValue[1] ), half::fromFloat( floats._arrValue[2] ) };
        }
    };

    template <>
    struct PackedValueTraits<half4>
    {
        static constexpr uint32  kComponentCount = 4;
        static constexpr float32 kRangeMin       = PackedValueTraits<half>::kRangeMin;
        static constexpr float32 kRangeMax       = PackedValueTraits<half>::kRangeMax;
        static constexpr float32 kDragSpeed      = PackedValueTraits<half>::kDragSpeed;

        [[nodiscard]] static constexpr PackedFloats toFloats( const half4& value ) noexcept
        {
            PackedFloats result{};
            result._arrValue[0] = value._x.toFloat();
            result._arrValue[1] = value._y.toFloat();
            result._arrValue[2] = value._z.toFloat();
            result._arrValue[3] = value._w.toFloat();
            return result;
        }
        [[nodiscard]] static constexpr half4 fromFloats( const PackedFloats& floats ) noexcept
        {
            return half4{ half::fromFloat( floats._arrValue[0] ), half::fromFloat( floats._arrValue[1] ), half::fromFloat( floats._arrValue[2] ),
                          half::fromFloat( floats._arrValue[3] ) };
        }
    };

    /** @brief 옥타헤드럴 좌표 (u, v) 입니다 — 방향 xyz 가 아니라 저장된 값 그대로라 글 왕복이 같은 비트를 지킵니다. */
    template <>
    struct PackedValueTraits<OctahedralNormal>
    {
        static constexpr uint32  kComponentCount = 2;
        static constexpr float32 kRangeMin       = -1.0f;
        static constexpr float32 kRangeMax       = 1.0f;
        static constexpr float32 kDragSpeed      = 0.005f;

        [[nodiscard]] static constexpr PackedFloats toFloats( const OctahedralNormal& value ) noexcept
        {
            PackedFloats result{};
            result._arrValue[0] = value._u.toFloat();
            result._arrValue[1] = value._v.toFloat();
            return result;
        }
        [[nodiscard]] static constexpr OctahedralNormal fromFloats( const PackedFloats& floats ) noexcept
        {
            return OctahedralNormal{ snorm16::fromFloat( floats._arrValue[0] ), snorm16::fromFloat( floats._arrValue[1] ) };
        }
    };

    /** @brief R, G, B, A 의 0..1 실수입니다(알파는 네 단계: 0, 1/3, 2/3, 1). */
    template <>
    struct PackedValueTraits<RGB10A2>
    {
        static constexpr uint32  kComponentCount = 4;
        static constexpr float32 kRangeMin       = 0.0f;
        static constexpr float32 kRangeMax       = 1.0f;
        static constexpr float32 kDragSpeed      = 0.005f;

        [[nodiscard]] static constexpr PackedFloats toFloats( const RGB10A2& value ) noexcept
        {
            const float4 rgba = value.toFloat4();
            PackedFloats result{};
            result._arrValue[0] = rgba._x;
            result._arrValue[1] = rgba._y;
            result._arrValue[2] = rgba._z;
            result._arrValue[3] = rgba._w;
            return result;
        }
        [[nodiscard]] static constexpr RGB10A2 fromFloats( const PackedFloats& floats ) noexcept
        {
            return RGB10A2::fromFloat4( float4{ floats._arrValue[0], floats._arrValue[1], floats._arrValue[2], floats._arrValue[3] } );
        }
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 라디안 각의 바깥 표현은 도 하나입니다(`Radians.h`). 범위는 데이터 오타(라디안을 도 칸에 적음 등)가 아니라 float32 를 지키는 넉넉한 경계입니다.
     * @details `toFloats` 는 1 자리부터 `kMaxDecimalDigits` 자리까지 늘려 가며 같은 라디안으로 돌아오는 첫 십진수를 고른다 — 단순히 float32 로 자르면 `2.5` 도가 `2.4999998` 로 저장됐다.
     */
    template <>
    struct PackedValueTraits<Radians>
    {
        static constexpr uint32  kComponentCount = 1;
        static constexpr float32 kRangeMin       = -1.0e6f;
        static constexpr float32 kRangeMax       = 1.0e6f;
        static constexpr float32 kDragSpeed      = 0.5f;
        /** @brief 도 성분을 고를 때 늘려 보는 유효 숫자의 끝입니다 — float32 를 정확히 나타내는 십진 자릿수(`FLT_DECIMAL_DIG`)다. */
        static constexpr int32   kMaxDecimalDigits = 9;
        static constexpr float64 kDecimalBase      = 10.0;

        [[nodiscard]] static PackedFloats toFloats( const Radians& value ) noexcept
        {
            const float64 degrees = static_cast<float64>( value.radians() ) * Radians::kDegreesPerRadian;
            PackedFloats  result{};
            result._arrValue[0]     = static_cast<float32>( degrees );
            const bool bSearchShort = std::isfinite( degrees ) && degrees != 0.0;
            if ( bSearchShort == false )
                return result;
            const float64 magnitude = std::floor( std::log10( std::fabs( degrees ) ) );
            for ( int32 digits = 1; digits <= kMaxDecimalDigits; ++digits )
            {
                const float64 scale     = std::pow( kDecimalBase, static_cast<float64>( digits - 1 ) - magnitude );
                const float32 candidate = static_cast<float32>( std::round( degrees * scale ) / scale );
                if ( Radians::fromDegrees( candidate ) == value )
                {
                    result._arrValue[0] = candidate;
                    break;
                }
            }
            return result;
        }
        [[nodiscard]] static constexpr Radians fromFloats( const PackedFloats& floats ) noexcept { return Radians::fromDegrees( floats._arrValue[0] ); }
    };

    /** @brief 오일러 회전의 바깥 표현은 도 셋(피치, 요, 롤)입니다(`Radians.h`). 성분마다 `PackedValueTraits<Radians>` 와 같은 규칙이다. */
    template <>
    struct PackedValueTraits<EulerAngles>
    {
        using AngleTraits = PackedValueTraits<Radians>;

        static constexpr uint32  kComponentCount = 3;
        static constexpr float32 kRangeMin       = AngleTraits::kRangeMin;
        static constexpr float32 kRangeMax       = AngleTraits::kRangeMax;
        static constexpr float32 kDragSpeed      = AngleTraits::kDragSpeed;

        [[nodiscard]] static PackedFloats toFloats( const EulerAngles& value ) noexcept
        {
            PackedFloats result{};
            result._arrValue[0] = AngleTraits::toFloats( value.getPitch() )._arrValue[0];
            result._arrValue[1] = AngleTraits::toFloats( value.getYaw() )._arrValue[0];
            result._arrValue[2] = AngleTraits::toFloats( value.getRoll() )._arrValue[0];
            return result;
        }
        [[nodiscard]] static EulerAngles fromFloats( const PackedFloats& floats ) noexcept
        {
            return EulerAngles::fromDegrees( float3{ floats._arrValue[0], floats._arrValue[1], floats._arrValue[2] } );
        }
    };
    /**
     * @brief 정수 좌표 `int2` 의 성분은 정수 둘입니다(언리얼 `FIntPoint` 의 X · Y). 범위는 float32 가 정수를 정확히 나타내는 ±(2^24 - 1) 라 왕복이 비트까지 같고,
     *        `kIntegerComponents` 가 소수 성분(`2.5`)을 범위 밖처럼 거절하게 한다(`PackedFloats::isInRange`) — 말없이 반올림하지 않는다.
     */
    template <>
    struct PackedValueTraits<int2>
    {
        static constexpr uint32  kComponentCount    = 2;
        static constexpr float32 kRangeMin          = -16777215.0f; // 2^24 - 1 — 글의 16777217 은 float32 로 읽으면 2^24 가 되므로 2^24 부터 거절해야 잡힌다
        static constexpr float32 kRangeMax          = 16777215.0f;
        static constexpr float32 kDragSpeed         = 1.0f;
        static constexpr bool    kIntegerComponents = true;

        [[nodiscard]] static constexpr PackedFloats toFloats( const int2& value ) noexcept
        {
            PackedFloats result{};
            result._arrValue[0] = static_cast<float32>( value._x );
            result._arrValue[1] = static_cast<float32>( value._y );
            return result;
        }
        [[nodiscard]] static constexpr int2 fromFloats( const PackedFloats& floats ) noexcept
        {
            return int2{ static_cast<int32>( floats._arrValue[0] ), static_cast<int32>( floats._arrValue[1] ) };
        }
    };
} // namespace sw

namespace sw
{
    template <typename T, typename = void>
    struct HasIntegerPackedComponents : std::false_type
    {
    };
    template <typename T>
    struct HasIntegerPackedComponents<T, std::void_t<decltype( PackedValueTraits<T>::kIntegerComponents )>> : std::bool_constant<PackedValueTraits<T>::kIntegerComponents>
    {
    };
} // namespace sw

namespace sw
{
    template <typename T>
    constexpr bool PackedFloats::isInRange() const noexcept
    {
        using Traits = PackedValueTraits<T>;
        for ( uint32 index = 0; index < Traits::kComponentCount; ++index )
        {
            const float32 value = _arrValue[index];
            if ( ( Traits::kRangeMin <= value && value <= Traits::kRangeMax ) == false )
                return false;
            if constexpr ( HasIntegerPackedComponents<T>::value )
            {
                if ( static_cast<float32>( static_cast<int32>( value ) ) != value )
                    return false;
            }
        }
        return true;
    }
} // namespace sw
