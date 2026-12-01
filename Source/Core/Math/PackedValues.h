/**
 * @file PackedValues.h
 * @brief 저장 전용 압축 타입의 정의입니다 — `half`(IEEE 754 binary16), `unorm` · `snorm`(정규화 정수), `OctahedralNormal`(팔면체 단위 벡터), `RGB10A2`.
 * @details 넷 모두 GPU 정점 · 텍스처 형식과 같은 비트로 담는 값 형식이고 함께 쓰인다(리플렉션 표 · 직렬화 · 정점 스트림). 성분 규칙(`PackedValueTraits`)과
 *          각(`Radians`)까지 한 번에 필요하면 `PackedValueTraits.h`, 이름만 필요하면 `PackedTypesFwd.h` 를 쓴다.
 */
#pragma once
#include "Core/Foundation/StdHeaders.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/BitUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedTypesFwd.h"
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
            return OctahedralNormal{ snorm16::fromFloat( u ), snorm16::fromFloat( v ) };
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
