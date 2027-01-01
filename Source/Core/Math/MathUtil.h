/**
 * @file MathUtil.h
 * @brief 각도 · 보간 · 클램프 · 난수 같은 스칼라 수학 도우미입니다(전부 static). float32 삼각함수는 결정적 구현이라 줄 밖(MathUtil.cpp)에 있다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/CoreFwd.h"

namespace sw
{
    // ------------------------------------------------------------------------------
    // 1) MathUtil — 상수 · 각도 · 비교 · min/max/clamp
    //    벡터 · 행렬은 VectorMath · MatrixMath 에 있다
    // ------------------------------------------------------------------------------
    /**
     * @struct MathUtil
     * @brief 엔진 곳곳에서 쓰는 스칼라 수학 계산을 모은 static 구조체입니다.
     */
    struct MathUtil
    {
        static constexpr float32 kPi             = 3.1415926535f;
        static constexpr float32 kHalfPi         = kPi * 0.5f;
        static constexpr float32 kDegreeToRadian = kPi / 180.f;
        static constexpr float32 kRadianToDegree = 180.f / kPi;
        static constexpr float32 kTwoPi          = kPi * 2.0f;
        static constexpr float64 kPi64           = 3.14159265358979323846;
        /** @brief 구 전체의 입체각 4π 스테라디안입니다(구면 적분, 구 표본 하나의 가중치 4π / N). */
        static constexpr float32 kSphereSolidAngle   = kPi * 4.0f;
        static constexpr float64 kSphereSolidAngle64 = kPi64 * 4.0;
        /** @brief 0 과 1 에서 0, ½ 에서 1 이 되는 포물선 k·t·(1 − t) 의 k 입니다(솟았다 내려오는 호의 높이 비). */
        static constexpr float32 kUnitArcScale = 4.0f;
        /** @brief √2 입니다. 격자 대각선 한 칸의 길이입니다. */
        static constexpr float32 kSqrt2 = 1.41421356f;
        /** @brief 1/√2 입니다(45 도의 사인 · 코사인, 단위 정사각형 반대각선). */
        static constexpr float32 kInvSqrt2 = 0.70710678f;
        /** @brief 자연로그의 밑 e 입니다. */
        static constexpr float32 kEuler = 2.718281828f;
        /** @brief float32 를 "거의 같다" 고 볼 때 쓰는 허용치(1e-6)입니다. 머신 엡실론(FLT_EPSILON)보다 넉넉합니다. */
        static constexpr float32 kEpsilon = 1e-6f;
        /**
         * @brief 제곱 거리 · 제곱 길이를 `kEpsilon` 과 같은 뜻으로 비교할 때 쓰는 허용치입니다.
         * @details `getDistanceSquared(...) <= kEpsilon` 은 실제 거리로 `1e-3` 까지를 같다고 봅니다. 제곱한 값을 제곱하지 않은
         *          허용치와 비교하기 때문입니다. 같은 허용치를 뜻하려면 `kEpsilon` 도 제곱해야 하고, 그 한 걸음을 잊기 쉬워서
         *          이름을 따로 두었습니다.
         * @note 정규화하기 직전의 퇴화 벡터 검사에는 쓰지 마십시오. 그쪽은 "같은가" 가 아니라 "0 으로 나눌 만큼 짧은가" 를
         *       묻는 것이라 넉넉한 `kEpsilon` 이 오히려 맞습니다.
         */
        static constexpr float32 kEpsilonSquared = kEpsilon * kEpsilon;
        /**
         * @brief `kEpsilon` 보다 넉넉한 허용치(1e-4)입니다. 언리얼 `UE_KINDA_SMALL_NUMBER` 와 같은 값입니다.
         * @details 오차가 쌓인 값(시간 누적 · 끌기 · 여러 단계를 거친 길이)을 비교하거나 0 나누기를 막는 하한에 쓴다. 예전에는 같은 `1e-4f` 가
         *          이름 없이 쉰 곳 넘게 적혀 있었다. 뜻이 다른 값(패딩 · 바이어스 · 최소 크기)은 그 자리의 이름 붙은 상수로 둔다.
         */
        static constexpr float32 kLooseEpsilon = 1e-4f;
        /**
         * @brief 화면 · 배치 · 각도처럼 눈에 보이는 단위의 값이 "같다" 고 볼 허용치(1e-3)입니다. Godot `UNIT_EPSILON` 과 같은 값입니다.
         * @details 허용치는 `kEpsilon`(1e-6) · `kLooseEpsilon`(1e-4) · `kCoarseEpsilon`(1e-3) 세 단계로 고른다. 자리마다 같은 값을 다른 이름으로 두지 않는다.
         */
        static constexpr float32 kCoarseEpsilon = 1e-3f;
        /** @brief float64 비교용 머신 엡실론(DBL_EPSILON)입니다. */
        static constexpr float64 kEpsilon64 = std::numeric_limits<float64>::epsilon();

        static constexpr float32 kMaxFloat   = std::numeric_limits<float32>::max();
        static constexpr float32 kMinFloat   = std::numeric_limits<float32>::lowest();
        static constexpr float64 kMaxFloat64 = std::numeric_limits<float64>::max();
        static constexpr float64 kMinFloat64 = std::numeric_limits<float64>::lowest();
        static constexpr int8    kMaxInt8    = static_cast<int8>( constant::InvalidIndex::kUint8 >> 1 );
        static constexpr int8    kMinInt8    = -kMaxInt8 + constant::InvalidIndex::kInt8;
        static constexpr int16   kMaxInt16   = static_cast<int16>( constant::InvalidIndex::kUint16 >> 1 );
        static constexpr int16   kMinInt16   = -kMaxInt16 + constant::InvalidIndex::kInt16;
        static constexpr int32   kMaxInt32   = static_cast<int32>( constant::InvalidIndex::kUint32 >> 1 );
        static constexpr int32   kMinInt32   = -kMaxInt32 + constant::InvalidIndex::kInt32;
        static constexpr int64   kMaxInt64   = static_cast<int64>( constant::InvalidIndex::kUint64 >> 1 );
        static constexpr int64   kMinInt64   = -kMaxInt64 + constant::InvalidIndex::kInt64;
        static constexpr uint8   kMaxUInt8   = constant::InvalidIndex::kUint8;
        static constexpr uint16  kMaxUInt16  = constant::InvalidIndex::kUint16;
        static constexpr uint32  kMaxUInt32  = constant::InvalidIndex::kUint32;
        static constexpr uint64  kMaxUInt64  = constant::InvalidIndex::kUint64;

        /** @brief 최솟값을 반환합니다(`a < b ? a : b`). 같으면 @p b, 비교가 거짓인 NaN 이 끼면 @p b 입니다(`min( x, kMax )` 는 NaN 을 `kMax` 로 바꾼다). */
        template <typename T>
        [[nodiscard]] static SW_INLINE constexpr T min( T a, T b ) noexcept { return ( a < b ) ? a : b; }

        /** @brief 최댓값을 반환합니다(`a > b ? a : b`). 같으면 @p b, NaN 이 끼면 @p b 입니다(`max( x, 0.0f )` 는 NaN 을 0 으로, `max( 0.0f, x )` 는 NaN 을 그대로 둔다). */
        template <typename T>
        [[nodiscard]] static SW_INLINE constexpr T max( T a, T b ) noexcept { return ( a > b ) ? a : b; }

        /**
         * @brief 절댓값을 반환합니다.
         * @details 부호 있는 정수의 최솟값은 같은 형식으로 나타낼 수 없다(`-INT32_MIN` 은 UB). 단언하고 배포에서는 최댓값으로 묶는다. 정확한 크기가 필요하면 `absAsUnsigned` 를 쓴다.
         */
        template <typename T>
        [[nodiscard]] static SW_INLINE constexpr T abs( T a ) noexcept
        {
            if constexpr ( std::is_integral_v<T> && std::is_signed_v<T> )
            {
                SW_ASSERT( a != std::numeric_limits<T>::min() );
                if ( a == std::numeric_limits<T>::min() )
                    return std::numeric_limits<T>::max();
            }
            return ( a < T( 0 ) ) ? -a : a;
        }

        /** @brief 부호 있는 정수의 절댓값을 같은 너비의 부호 없는 정수로 반환합니다. `abs` 의 `-a` 는 최솟값(`INT64_MIN`)에서 UB 라 정수 크기가 필요한 곳은 이것을 쓴다. */
        template <typename T>
        [[nodiscard]] static SW_INLINE constexpr std::make_unsigned_t<T> absAsUnsigned( T a ) noexcept
        {
            static_assert( std::is_integral_v<T> && std::is_signed_v<T>, "T should be a signed integer" );
            using TUnsigned = std::make_unsigned_t<T>;
            return a < T( 0 ) ? static_cast<TUnsigned>( TUnsigned( 0 ) - static_cast<TUnsigned>( a ) ) : static_cast<TUnsigned>( a );
        }

        /**
         * @brief 값을 [minValue, maxValue] 범위로 자릅니다(clamp). 경계 값은 그대로 둡니다.
         * @details 하한을 먼저 본다. NaN 은 두 비교가 모두 거짓이라 그대로 나온다(NaN 을 0 으로 내리려면 `saturate`). @p minValue 가 @p maxValue 보다 크면
         *          하한보다 작은 값은 하한, 나머지는 상한이 된다 — 빈 목록의 `clamp( index, 0, count - 1 )` 은 부르는 쪽이 먼저 걸러야 한다.
         */
        template <typename T>
        [[nodiscard]] static SW_INLINE constexpr T clamp( const T value, const T minValue, const T maxValue ) noexcept
        {
            static_assert( std::is_arithmetic_v<T>, "T should be arithmetic" );
            return ( value < minValue ) ? minValue : ( ( value > maxValue ) ? maxValue : value );
        }

        /**
         * @brief 2D 점 @p origin → @p a → @p b 가 반시계면 양수, 한 줄이면 0 인 부호 있는 넓이 × 2(2D 외적)입니다.
         * @details `_x` · `_y` 를 가진 점 형식이면 받는다(`float2`, 정수 격자 점). 정수 점이면 결과가 정확해 들로네 판정이 흔들리지 않는다.
         */
        template <typename TPoint>
        [[nodiscard]] static SW_INLINE constexpr auto computeOrientation2D( const TPoint& origin, const TPoint& a, const TPoint& b ) noexcept
        {
            return ( a._x - origin._x ) * ( b._y - origin._y ) - ( a._y - origin._y ) * ( b._x - origin._x );
        }

        /**
         * @brief 0 이 아닌 값에서 켜진 비트 중 가장 낮은 비트의 번호(0 ~ 63)를 구합니다. @p value 가 0 이면 결과가 정의되지 않습니다.
         * @details 비트셋에서 켜진 비트만 골라 도는 코드(`TaskSubsystem` 의 유휴 워커 마스크 · `PrimitiveRegistry` 의 더티 워드)가 씁니다.
         *          C++17 이라 `std::countr_zero` 가 없어 컴파일러 내장 함수를 씁니다(이 저장소의 컴파일러는 전부 clang).
         */
        [[nodiscard]] static SW_INLINE uint32 countTrailingZeros( uint64 value ) noexcept
        {
#if defined( SW_COMPILER_CLANG ) || defined( SW_COMPILER_GCC )
            return static_cast<uint32>( __builtin_ctzll( value ) );
#else
            uint32 index = 0;
            while ( ( ( value >> index ) & 1u ) == 0 )
            {
                ++index;
            }
            return index;
#endif
        }

        /** @brief @p value 에서 켜진 비트 수입니다(`std::popcount` 자리). */
        [[nodiscard]] static SW_INLINE uint32 countSetBits( uint64 value ) noexcept
        {
#if defined( SW_COMPILER_CLANG ) || defined( SW_COMPILER_GCC )
            return static_cast<uint32>( __builtin_popcountll( value ) );
#else
            uint32 count = 0;
            for ( ; value != 0; value &= value - 1u )
            {
                ++count;
            }
            return count;
#endif
        }

        /**
         * @brief @p mask 에서 켜진 비트의 번호(0 ~ 63)마다 낮은 비트부터 @p function 을 부릅니다(언리얼 `TConstSetBitIterator` 를 한 워드에 쓴 꼴).
         * @details `countTrailingZeros` + `bits &= bits - 1` 반복과 `bound >>= 1` 로 한 비트씩 훑는 반복을 손으로 적지 않습니다. @p mask 는 값으로 받아
         *          부르는 동안 원래 워드를 고쳐도 순회가 바뀌지 않습니다. 비어 있으면 한 번도 부르지 않습니다.
         */
        template <typename TFunction>
        static SW_INLINE void forEachSetBit( uint64 mask, TFunction&& function )
        {
            for ( ; mask != 0; mask &= mask - 1u )
            {
                function( countTrailingZeros( mask ) );
            }
        }

        /**
         * @brief 밉 @p mip 단계의 한 축 크기 `max( extent >> mip, 1 )` 입니다(D3D · Vulkan 의 밉 크기 규칙, 내림).
         * @details 0 크기 축도 1 로 셉니다. @p mip 이 32 이상이면 시프트가 정의되지 않으므로 1 을 돌려준다. 올림 크기(HZB 의 `ceil( extent / 2^mip )`)와는 다르다.
         */
        [[nodiscard]] static SW_INLINE constexpr uint32 getMipExtent( const uint32 extent, const uint32 mip ) noexcept
        {
            if ( mip >= static_cast<uint32>( std::numeric_limits<uint32>::digits ) )
                return 1u;
            const uint32 shifted = extent >> mip;
            return shifted > 0u ? shifted : 1u;
        }

        /** @brief 2의 거듭제곱인지 확인합니다. */
        template <typename T>
        [[nodiscard]] static SW_INLINE constexpr bool isPowerOfTwo( T value ) noexcept
        {
            static_assert( std::is_integral_v<T>, "T should be integral" );
            return value > T( 0 ) && ( value & ( value - T( 1 ) ) ) == 0;
        }

        /**
         * @brief @p value 이상인 가장 작은 2의 거듭제곱입니다(0 · 1 이면 1). 링 버퍼 · 버킷 표처럼 마스크로 자르는 크기가 씁니다.
         * @details 답이 @p T 에 담기지 않으면(최상위 비트보다 크다) 0 입니다. 하한이 있으면 `max( 하한, roundUpToPowerOfTwo( x ) )` 로 쓴다(하한도 2의 거듭제곱일 때).
         */
        template <typename T>
        [[nodiscard]] static SW_INLINE constexpr T roundUpToPowerOfTwo( T value ) noexcept
        {
            static_assert( std::is_integral_v<T> && std::is_unsigned_v<T>, "T should be an unsigned integer" );
            if ( value <= T( 1 ) )
                return T( 1 );
            T bits = static_cast<T>( value - T( 1 ) );
            for ( uint32 shift = 1; shift < sizeof( T ) * 8u; shift <<= 1u )
            {
                bits = static_cast<T>( bits | ( bits >> shift ) );
            }
            return static_cast<T>( bits + T( 1 ) );
        }

        /** @brief 값의 제곱(x^2)을 계산합니다. */
        template <typename T>
        static SW_INLINE constexpr T square( T x ) noexcept
        {
            static_assert( std::is_arithmetic_v<T>, "T should be arithmetic" );
            return x * x;
        }

        /** @brief 이차 방정식 a·x² + b·x + c = 0 의 판별식 b² − 4ac 입니다(음수면 실근이 없다). */
        [[nodiscard]] static SW_INLINE constexpr float32 computeDiscriminant( const float32 a, const float32 b, const float32 c ) noexcept
        {
            constexpr float32 kProductScale = 4.0f; // 4ac 의 4
            return b * b - kProductScale * a * c;
        }

        /** @brief 도(degree) 단위 각도를 라디안으로 바꿉니다. */
        [[nodiscard]] static SW_INLINE constexpr float32 toRadian( const float32 degree ) noexcept { return degree * kDegreeToRadian; }

        /** @brief 라디안 단위 각도를 도(degree)로 바꿉니다. */
        [[nodiscard]] static SW_INLINE constexpr float32 toDegree( const float32 radian ) noexcept { return radian * kRadianToDegree; }

        /** @brief 값을 0.0 ~ 1.0 범위로 자릅니다. NaN 은 0 입니다(HLSL `saturate` 와 같다. `clamp` 는 NaN 을 그대로 넘긴다). */
        [[nodiscard]] static SW_INLINE constexpr float32 saturate( const float32 value ) noexcept { return ( value > 0.f ) ? ( ( value < 1.f ) ? value : 1.f ) : 0.f; }

        /**
         * @brief |@p a - @p b| 가 @p epsilon 보다 작으면 true 입니다(언리얼 `FMath::IsNearlyEqual`).
         * @details 엄격한 `<` 라 차이가 꼭 @p epsilon 이면 false 이고, @p epsilon 이 0 이면 언제나 false 입니다. NaN 이 끼면 false, 같은 부호의 무한대끼리도
         *          차이가 NaN 이라 false 입니다. 차이가 허용치와 같을 때도 같다고 봐야 하면(`<=`) 이것을 쓰지 말고 비교를 그대로 적는다.
         */
        [[nodiscard]] static SW_INLINE bool isNearlyEqual( const float32 a, const float32 b, const float32 epsilon = kEpsilon ) noexcept { return abs( a - b ) < epsilon; }
        /** @brief float64 판입니다. 경계는 float32 판과 같습니다. */
        [[nodiscard]] static SW_INLINE bool isNearlyEqual( const float64 a, const float64 b, const float64 epsilon = kEpsilon64 ) noexcept { return abs( a - b ) < epsilon; }

        /** @brief 무한대(Infinity)인지 확인합니다. */
        [[nodiscard]] static SW_INLINE bool isInfinite( const float32 value ) noexcept { return std::isinf( value ); }
        [[nodiscard]] static SW_INLINE bool isInfinite( const float64 value ) noexcept { return std::isinf( value ); }

        /** @brief NaN(Not a Number)인지 확인합니다. */
        [[nodiscard]] static SW_INLINE bool isNan( const float32 value ) noexcept { return std::isnan( value ); }
        [[nodiscard]] static SW_INLINE bool isNan( const float64 value ) noexcept { return std::isnan( value ); }
        /**
         * @brief 무한대도 NaN 도 아닌 수이면 true 입니다. 읽은 실수 · 시간 길이처럼 상태로 번지기 전에 거르는 곳이 모두 이것을 쓴다.
         * @details 상수 평가(`TimeSeconds` 생성자)에서도 부르도록 `std::isfinite` 대신 `x - x == 0` 으로 잰다. NaN · 무한대에서만 차가 NaN 이다.
         */
        [[nodiscard]] static SW_INLINE constexpr bool isFinite( const float32 value ) noexcept { return ( value - value ) == 0.0f; } // NOLINT(misc-redundant-expression): 무한 · NaN 이면 `x - x` 가 NaN 이라 0 과 같지 않다
        [[nodiscard]] static SW_INLINE constexpr bool isFinite( const float64 value ) noexcept { return ( value - value ) == 0.0; }  // NOLINT(misc-redundant-expression): 위와 같다

        /** @brief 부호입니다 — 음수 -1, 0 은 0, 양수 1(언리얼 `FMath::Sign`). */
        template <typename T>
        [[nodiscard]] static SW_INLINE constexpr T sign( T value ) noexcept
        {
            static_assert( std::is_arithmetic_v<T>, "T should be arithmetic" );
            return static_cast<T>( static_cast<int32>( T( 0 ) < value ) - static_cast<int32>( value < T( 0 ) ) );
        }

        /** @brief 정수 나눗셈을 올림합니다(언리얼 `FMath::DivideAndRoundUp`). @p divisor 는 0 보다 커야 합니다. 타입 최댓값 근처의 @p numerator 도 넘치지 않는다. */
        template <typename T>
        [[nodiscard]] static SW_INLINE constexpr T divideAndRoundUp( T numerator, T divisor ) noexcept
        {
            static_assert( std::is_integral_v<T>, "T should be integral" );
            // `( numerator + divisor - 1 ) / divisor` 는 합이 먼저 넘친다. 음수 분자는 `/` 가 이미 올림이라 양의 나머지만 올린다.
            return static_cast<T>( numerator / divisor + ( numerator % divisor > T( 0 ) ? T( 1 ) : T( 0 ) ) );
        }

        /** @brief 내림 나눗셈입니다(C++ 의 `/` 는 0 쪽으로 자른다). 음수 좌표를 칸으로, 1970 앞의 초를 일로 가를 때 쓴다. @p divisor 는 0 이 아니어야 한다. */
        [[nodiscard]] static SW_INLINE constexpr int64 floorDivide( const int64 value, const int64 divisor ) noexcept
        {
            const int64 quotient   = value / divisor;
            const bool  bRemainder = value % divisor != 0;
            const bool  bNegative  = ( value < 0 ) != ( divisor < 0 );
            return bRemainder && bNegative ? quotient - 1 : quotient;
        }

        /** @brief 정수 둘을 사전 키 하나로 묶습니다(@p high 가 높은 32비트). 칸 · 청크 좌표 키가 쓴다. 풀기는 `unpackHighInt32` · `unpackLowInt32`. */
        [[nodiscard]] static SW_INLINE constexpr uint64 packInt32Pair( const int32 high, const int32 low ) noexcept
        {
            return ( static_cast<uint64>( static_cast<uint32>( high ) ) << 32 ) | static_cast<uint64>( static_cast<uint32>( low ) );
        }
        [[nodiscard]] static SW_INLINE constexpr int32 unpackHighInt32( const uint64 packed ) noexcept { return static_cast<int32>( static_cast<uint32>( packed >> 32 ) ); }
        [[nodiscard]] static SW_INLINE constexpr int32 unpackLowInt32( const uint64 packed ) noexcept { return static_cast<int32>( static_cast<uint32>( packed ) ); }

        /**
         * @brief 정수들을 `size_t` 로 넓힌 뒤 곱합니다. 바이트 수 · 원소 수 · 버퍼 오프셋(가로 × 세로 × 픽셀 바이트)을 셀 때 씁니다.
         * @details `uint32 * uint32` 는 32 비트에서 넘친 뒤에야 `size_t` 로 넓혀진다(bugprone-implicit-widening-of-multiplication-result).
         *          인자마다 먼저 넓혀 그 순서를 지킨다. 음수 인자는 `static_cast<size_t>` 처럼 감긴다.
         */
        template <typename... TInts>
        [[nodiscard]] static SW_INLINE constexpr size_t multiplySize( const TInts... values ) noexcept
        {
            static_assert( sizeof...( TInts ) >= 2, "multiplySize needs two or more operands" );
            static_assert( ( std::is_integral_v<TInts> && ... ), "multiplySize operands should be integral" );
            return ( static_cast<size_t>( values ) * ... );
        }

        /** @brief 역제곱근(1 / sqrt(x))을 계산합니다. */
        [[nodiscard]] static SW_INLINE float32 invSqrt( const float32 x ) noexcept
        {
            if ( x <= 0.f )
                return 0.f;
            return 1.0f / sqrtf( x );
        }

        /** @brief 제곱근을 계산합니다. */
        [[nodiscard]] static SW_INLINE float32 sqrt( const float32 x ) noexcept { return ::sqrtf( x ); }
        [[nodiscard]] static SW_INLINE float64 sqrt( const float64 x ) noexcept { return ::sqrt( x ); }

        /** @brief 거듭제곱(x^y)을 계산합니다. */
        [[nodiscard]] static SW_INLINE float32 pow( const float32 base, const float32 exp ) noexcept { return ::powf( base, exp ); }
        [[nodiscard]] static SW_INLINE float64 pow( const float64 base, const float64 exp ) noexcept { return ::pow( base, exp ); }

        /** @brief 지수 e^x 를 계산합니다. */
        [[nodiscard]] static SW_INLINE float32 exp( const float32 x ) noexcept { return ::expf( x ); }
        [[nodiscard]] static SW_INLINE float64 exp( const float64 x ) noexcept { return ::exp( x ); }

        /** @brief 지수 감쇠의 이번 스텝 비율(1 - e^(-dt/τ))입니다. 시간 상수가 0 이하면 1(바로 따라붙음)이고, 시간이 0 이하면 0 입니다. 나눠 걸어도 결과가 같아 프레임률에 닿지 않는다. */
        [[nodiscard]] SW_API static float32 computeDampingAlpha( Duration timeConstant, float32 deltaSeconds ) noexcept;

        /** @brief 자연로그 ln(x)를 계산합니다. */
        [[nodiscard]] static SW_INLINE float32 log( const float32 x ) noexcept { return ::logf( x ); }
        [[nodiscard]] static SW_INLINE float64 log( const float64 x ) noexcept { return ::log( x ); }

        /** @brief 밑이 2 인 로그 log2(x)를 계산합니다(셰이더 `log2` 와 같은 함수 — 클러스터 깊이 조각이 쓴다). */
        [[nodiscard]] static SW_INLINE float32 log2( const float32 x ) noexcept { return ::log2f( x ); }

        // 삼각함수. float32 판은 같은 입력이면 구성(Debug · Release · Shipping)과 컴파일러 옵션을 넘어 같은 비트를 내는 결정적 구현이다(MathUtil.cpp, 줄 밖).
        // libm(`::sinf`)은 CRT 판 · 벡터화 판 · 상수 접기에 따라 끝 비트가 달라져 롤백 · 결정적 시뮬레이션이 어긋난다. 렌더 · 애니메이션도 같은 함수를 써서
        // 시뮬레이션이 libm 판을 실수로 부를 길을 없앤다(유니티 Burst `FloatMode.Deterministic` 도 새 함수를 두지 않고 수학 함수를 바꾼다). 범위는 같은 플랫폼 안의
        // 구성 간 결정성이고(언리얼 Chaos 도 같다) 정확도는 libm 과 1 ulp 안이다. 무한대 · NaN 입력의 결과는 libm 과 같다.
        // float64 판은 libm 이다. 오디오 · 립싱크 분석 · MSDF 처럼 정밀도가 필요한 곳이 쓰고, 시뮬레이션은 float32 만 쓴다.

        /** @brief 삼각함수 sin 입니다. 무한대 · NaN 이면 NaN 입니다. */
        [[nodiscard]] SW_API static float32    sin( float32 radian ) noexcept;
        [[nodiscard]] static SW_INLINE float64 sin( const float64 radian ) noexcept { return ::sin( radian ); }

        /** @brief 삼각함수 cos 입니다. 무한대 · NaN 이면 NaN 입니다. */
        [[nodiscard]] SW_API static float32    cos( float32 radian ) noexcept;
        [[nodiscard]] static SW_INLINE float64 cos( const float64 radian ) noexcept { return ::cos( radian ); }

        /** @brief 삼각함수 tan 입니다. 무한대 · NaN 이면 NaN 입니다. */
        [[nodiscard]] SW_API static float32    tan( float32 radian ) noexcept;
        [[nodiscard]] static SW_INLINE float64 tan( const float64 radian ) noexcept { return ::tan( radian ); }

        /**
         * @brief 아크사인 asin(x)입니다(라디안, [-π/2, π/2]). 입력을 [-1, 1] 로 자릅니다. 정규화한 두 벡터의 내적이 반올림으로 1 을 살짝 넘어도 NaN 이 되지 않는다(NaN 입력은 NaN).
         */
        [[nodiscard]] SW_API static float32    asin( float32 x ) noexcept;
        [[nodiscard]] static SW_INLINE float64 asin( const float64 x ) noexcept { return ::asin( clamp( x, -1.0, 1.0 ) ); }

        /** @brief 아크코사인 acos(x)입니다(라디안, [0, π]). 입력을 [-1, 1] 로 자릅니다(`asin` 과 같은 까닭). */
        [[nodiscard]] SW_API static float32    acos( float32 x ) noexcept;
        [[nodiscard]] static SW_INLINE float64 acos( const float64 x ) noexcept { return ::acos( clamp( x, -1.0, 1.0 ) ); }

        /** @brief 아크탄젠트 atan2(y, x)입니다(라디안, [-π, π]). 0 의 부호 · 무한대 규칙은 libm 과 같다. */
        [[nodiscard]] SW_API static float32    atan2( float32 y, float32 x ) noexcept;
        [[nodiscard]] static SW_INLINE float64 atan2( const float64 y, const float64 x ) noexcept { return ::atan2( y, x ); }

        /** @brief 부동소수점 나머지(fmod)를 계산합니다. */
        [[nodiscard]] static SW_INLINE float32 fmod( const float32 x, const float32 y ) noexcept { return ::fmodf( x, y ); }
        [[nodiscard]] static SW_INLINE float64 fmod( const float64 x, const float64 y ) noexcept { return ::fmod( x, y ); }

        /** @brief 반올림(round)을 계산합니다. */
        [[nodiscard]] static SW_INLINE float32 round( const float32 x ) noexcept { return ::roundf( x ); }
        [[nodiscard]] static SW_INLINE float64 round( const float64 x ) noexcept { return ::round( x ); }

        /** @brief @p value 를 @p step 의 가장 가까운 배수로 맞춥니다(반쯤 값은 `round` 처럼 0 에서 먼 쪽). @p step 이 0 이하면 그대로입니다(언리얼 `FMath::GridSnap`). */
        [[nodiscard]] static SW_INLINE float32 snapToStep( const float32 value, const float32 step ) noexcept { return step > 0.0f ? round( value / step ) * step : value; }
        /** @brief float64 판입니다. */
        [[nodiscard]] static SW_INLINE float64 snapToStep( const float64 value, const float64 step ) noexcept { return step > 0.0 ? round( value / step ) * step : value; }

        /**
         * @brief @p value 를 1 / @p stepsPerUnit 의 가장 가까운 배수로 맞춥니다(100 이면 소수 둘째 자리, 화면 배율이면 물리 픽셀). @p stepsPerUnit 은 0 보다 커야 합니다.
         * @details 곱하고 반올림해 나누므로 십진 값에 가장 가까운 실수가 나온다. `snapToStep( value, 0.001 )` 은 0.001 의 표현 오차가 곱으로 남아 끝 비트가 다르다.
         */
        [[nodiscard]] static SW_INLINE float32 roundToFraction( const float32 value, const float32 stepsPerUnit ) noexcept { return round( value * stepsPerUnit ) / stepsPerUnit; }
        /** @brief float64 판입니다. */
        [[nodiscard]] static SW_INLINE float64 roundToFraction( const float64 value, const float64 stepsPerUnit ) noexcept { return round( value * stepsPerUnit ) / stepsPerUnit; }

        /**
         * @brief 반올림한 값을 정수 @p TInt 로 돌려줍니다(반쯤 값은 0 에서 먼 쪽, 언리얼 `FMath::RoundToInt` · 유니티 `Mathf.RoundToInt`).
         * @details `static_cast<int32>( x + 0.5f )` 는 음수를 0 쪽으로 자르고, 반올림과 캐스트를 따로 적으면 둘 중 하나를 빠뜨리기 쉬워 한 함수로 묶었다.
         *          @p TInt 범위 밖의 값은 정의되지 않는다(캐스트와 같다).
         */
        template <typename TInt, typename TFloat>
        [[nodiscard]] static SW_INLINE TInt roundToInt( const TFloat x ) noexcept
        {
            static_assert( std::is_integral_v<TInt>, "TInt should be integral" );
            static_assert( std::is_floating_point_v<TFloat>, "TFloat should be floating point" );
            return static_cast<TInt>( round( x ) );
        }

        /**
         * @brief 반올림한 값을 [@p minValue, @p maxValue] 로 자른 정수입니다. 자르기를 실수에서 먼저 해 범위 밖 실수의 정수 변환(정의되지 않은 동작)을 하지 않는다.
         * @details 바깥에서 온 실수(데이터 배수 · 입력 축 · 각)를 정수 칸으로 바꾸는 자리가 쓴다(`roundToInt` 뒤의 `clamp` 는 이미 늦다). NaN 은 두 비교가 거짓이라 @p minValue 다.
         */
        template <typename TInt, typename TFloat>
        [[nodiscard]] static SW_INLINE TInt roundToIntClamped( const TFloat x, const TInt minValue, const TInt maxValue ) noexcept
        {
            static_assert( std::is_integral_v<TInt>, "TInt should be integral" );
            static_assert( std::is_floating_point_v<TFloat>, "TFloat should be floating point" );
            if ( ( x > static_cast<TFloat>( minValue ) ) == false )
                return minValue;
            if ( x >= static_cast<TFloat>( maxValue ) )
                return maxValue;
            return static_cast<TInt>( round( x ) );
        }

        /**
         * @brief 반올림한 값을 @p TInt 전체 범위로 자릅니다. 데이터 · 피해 · 통계처럼 크기를 믿을 수 없는 값을 셀 때 씁니다.
         * @details NaN 은 받지 않습니다(단언). 아래 끝으로 접으면 개수 · 피해가 가장 작은 값이 됩니다.
         */
        template <typename TInt, typename TFloat>
        [[nodiscard]] static SW_INLINE TInt roundToIntClamped( const TFloat x ) noexcept
        {
            SW_ASSERT( isNan( x ) == false );
            return roundToIntClamped<TInt>( x, std::numeric_limits<TInt>::min(), std::numeric_limits<TInt>::max() );
        }

        /** @brief 내림(floor)을 계산합니다. */
        [[nodiscard]] static SW_INLINE float32 floor( const float32 x ) noexcept { return ::floorf( x ); }
        [[nodiscard]] static SW_INLINE float64 floor( const float64 x ) noexcept { return ::floor( x ); }

        /**
         * @brief 내림한 값을 [@p minValue, @p maxValue] 로 자른 정수입니다(`roundToIntClamped` 의 내림 판). NaN 은 두 비교가 거짓이라 @p minValue 다.
         * @details 실수 좌표에서 격자 칸 · 텍셀 번호를 셀 때 쓴다. 범위 밖 · NaN 실수의 정수 변환은 정의되지 않은 동작이라 같은 입력이 플랫폼마다 다른 칸이 된다.
         *          칸 번호에 1 을 더하는 쪽(이웃 칸)은 @p maxValue 를 형식 끝보다 안쪽으로 잡는다.
         */
        template <typename TInt, typename TFloat>
        [[nodiscard]] static SW_INLINE TInt floorToIntClamped( const TFloat x, const TInt minValue, const TInt maxValue ) noexcept
        {
            static_assert( std::is_integral_v<TInt>, "TInt should be integral" );
            static_assert( std::is_floating_point_v<TFloat>, "TFloat should be floating point" );
            const TFloat roundedDown = floor( x );
            if ( ( roundedDown > static_cast<TFloat>( minValue ) ) == false )
                return minValue;
            if ( roundedDown >= static_cast<TFloat>( maxValue ) )
                return maxValue;
            return static_cast<TInt>( roundedDown );
        }

        /** @brief 올림(ceil)을 계산합니다. */
        [[nodiscard]] static SW_INLINE float32 ceil( const float32 x ) noexcept { return ::ceilf( x ); }
        [[nodiscard]] static SW_INLINE float64 ceil( const float64 x ) noexcept { return ::ceil( x ); }

        /**
         * @brief 각(라디안)을 [−π, π] 로 감습니다. 범위 안의 값(경계 π · −π 포함)은 그대로입니다 — 언리얼 `FMath::UnwindRadians` 와 같은 형태.
         * @details 범위 밖은 IEEE 나머지(`remainderf`) 한 번이다. 2π 를 빼고 더하는 반복은 무한대 · 큰 값(1e10 — 2π 를 빼도 같은 값)에서 끝나지 않았다.
         *          유한하지 않은 값(무한대 · NaN)은 NaN 이 된다 — 부르는 쪽의 유한 검사가 잡는다.
         */
        [[nodiscard]] static SW_INLINE float32 wrapAngle( const float32 radians ) noexcept
        {
            if ( -kPi <= radians && radians <= kPi )
                return radians;
            return ::remainderf( radians, kTwoPi );
        }

        /** @brief 각(라디안) @p from 에서 @p to 까지 짧은 쪽으로 잰 부호 있는 차이(−π ~ π)입니다(유니티 `Mathf.DeltaAngle`, 언리얼 `FMath::FindDeltaAngleRadians`). */
        [[nodiscard]] static SW_INLINE float32 deltaAngle( float32 from, float32 to ) noexcept { return wrapAngle( to - from ); }
        /** @brief 0 이상인 두 값의 합입니다. `int64` 를 넘으면 `kMaxInt64` 입니다(돈 · 누적 경험치). 넘침을 거절해야 하면 `a > kMaxInt64 - b` 를 직접 본다. */
        [[nodiscard]] static constexpr int64 addSaturated( int64 a, int64 b ) noexcept { return b > 0 && a > kMaxInt64 - b ? kMaxInt64 : a + b; }

        /** @brief 음수에도 안전한 순환 색인(0 ~ @p count - 1)입니다(파이썬 `%`). C++ `%` 는 음수를 음수로 남겨 `( i % n + n ) % n` 을 손으로 적지 않는다. @p count 는 1 이상이다. */
        [[nodiscard]] static constexpr int32 wrapIndex( int32 index, int32 count ) noexcept { return ( index % count + count ) % count; }

        /**
         * @brief @p value 를 [0, @p length) 로 감습니다(유니티 `Mathf.Repeat`). 음수도 양수 쪽으로 감습니다. @p length 는 0 보다 커야 합니다.
         * @details 나머지(fmod)는 값의 크기와 무관하게 정확하다. 몫을 floor 로 곱해 빼면 큰 값(1.5e7)에서 -1 같은 범위 밖 값이 나왔다. -0 도 0 으로 접는다.
         */
        [[nodiscard]] static SW_INLINE float32 repeat( const float32 value, const float32 length ) noexcept
        {
            float32 wrapped = ::fmodf( value, length );
            if ( wrapped < 0.0f )
                wrapped += length;
            return ( wrapped >= length || wrapped == 0.0f ) ? 0.0f : wrapped; // 아주 작은 음수에 length 를 더하면 반올림으로 length 가 된다
        }
        /** @brief float64 판입니다(시계 누적처럼 float32 로는 소수가 사라지는 값). 경계는 float32 판과 같습니다. */
        [[nodiscard]] static SW_INLINE float64 repeat( const float64 value, const float64 length ) noexcept
        {
            float64 wrapped = ::fmod( value, length );
            if ( wrapped < 0.0 )
                wrapped += length;
            return ( wrapped >= length || wrapped == 0.0 ) ? 0.0 : wrapped;
        }

        /** @brief @p value 가 0 → @p length → 0 을 오가는 값입니다(유니티 `Mathf.PingPong`). @p length 는 0 보다 커야 합니다. */
        [[nodiscard]] static SW_INLINE float32 pingPong( const float32 value, const float32 length ) noexcept
        {
            const float32 cycle = repeat( value, length * 2.0f );
            return length - abs( cycle - length );
        }

        /** @brief 각(라디안) @p from 에서 @p to 로 짧은 쪽을 따라 @p weight 만큼 보간합니다. 결과는 감지 않습니다(언리얼 `FMath::LerpAngle` 과 같은 뜻). */
        [[nodiscard]] static SW_INLINE float32 lerpAngle( float32 from, float32 to, float32 weight ) noexcept { return from + wrapAngle( to - from ) * weight; }

        /** @brief @p current 를 @p target 쪽으로 최대 @p maxDelta 만큼 옮깁니다. 넘치지 않고, 남은 거리가 @p maxDelta 이하면 @p target 입니다(유니티 `MoveTowards`). */
        template <typename T>
        [[nodiscard]] static SW_INLINE constexpr T moveToward( T current, T target, T maxDelta ) noexcept
        {
            static_assert( std::is_arithmetic_v<T>, "T should be arithmetic" );
            if ( abs( target - current ) <= maxDelta )
                return target;
            return current + ( target > current ? maxDelta : -maxDelta );
        }

        // ------------------------------------------------------------------------------
        // 2) 보간 · 정렬 · 난수 · 분수
        // ------------------------------------------------------------------------------
        /** @brief 선형 보간 `x * ( 1 - a ) + y * a` 입니다. @p a 가 1 이면 정확히 @p y 입니다. */
        template <typename T>
        static SW_INLINE constexpr T lerp( T x, T y, T a )
        {
            static_assert( std::is_arithmetic_v<T>, "T should be arithmetic" );
            return x * ( T( 1 ) - a ) + y * a;
        }

        /**
         * @brief 시각 오름차순 키(`_time` · `_value`) 목록의 @p time 값입니다. 키 사이는 직선이고 바깥은 끝 키 값입니다.
         * @details 목록이 비면 안 된다 — 빈 목록의 뜻(0, 진행 그대로)은 부르는 쪽이 정한다. 블렌드 곡선의 `Custom` 키와 클립 커브가 이것 하나를 쓴다.
         */
        template <typename TKeyList>
        static float32 lerpKeys( const TKeyList& listKey, float32 time )
        {
            if ( time <= listKey.front()._time )
                return listKey.front()._value;
            for ( size_t index = 1; index < listKey.size(); ++index )
            {
                const typename TKeyList::value_type& next = listKey[index];
                if ( time > next._time )
                    continue;
                const typename TKeyList::value_type& previous = listKey[index - 1];
                const float32                        span     = next._time - previous._time;
                return span > 0.0f ? lerp( previous._value, next._value, ( time - previous._time ) / span ) : next._value;
            }
            return listKey.back()._value;
        }

        /**
         * @brief CPU 텍셀 격자를 픽셀 좌표(@p pixelX, @p pixelY — 텍셀 중심이 정수, uv 로는 `u * 너비 - 0.5`)에서 가장자리를 잘라 쌍선형으로 읽습니다(GPU 샘플러의 clamp).
         * @param texelAt `( uint32 x, uint32 y )` 로 텍셀을 주는 함수입니다. 텍셀 형식 · 배치(행 우선 배열 · 큐브 면 · 밉 구간)는 부르는 쪽이 정하고, 결과 형식은 `* float32` 와 `+` 가 되는 값(float3 · float4)이다
         * @details 빈 격자(너비나 높이 0)는 읽을 텍셀이 없으므로 단언한다. 그대로 두면 `width - 1u` 가 감겨 @p texelAt 이 범위 밖 좌표로 불린다.
         *          하늘 대기 표 · 반사 프로브 · 팔면체 복사 맵이 이 한 벌을 쓴다(유니티 `Texture2D.GetPixelBilinear` 자리).
         */
        template <typename TTexelAt>
        [[nodiscard]] static auto sampleBilinearClamped( uint32 width, uint32 height, float32 pixelX, float32 pixelY, const TTexelAt& texelAt )
        {
            SW_ASSERT( width > 0u && height > 0u );
            const float32 clampedX = clamp( pixelX, 0.0f, static_cast<float32>( width - 1u ) );
            const float32 clampedY = clamp( pixelY, 0.0f, static_cast<float32>( height - 1u ) );
            const uint32  x0       = floorToIntClamped<uint32>( clampedX, 0u, width - 1u ); // NaN 은 clamp 를 지나온다. 정수 변환 전에 끝 칸으로 접는다
            const uint32  y0       = floorToIntClamped<uint32>( clampedY, 0u, height - 1u );
            const uint32  x1       = min( x0 + 1u, width - 1u );
            const uint32  y1       = min( y0 + 1u, height - 1u );
            const float32 blendX   = clampedX - static_cast<float32>( x0 );
            const float32 blendY   = clampedY - static_cast<float32>( y0 );
            const auto    top      = texelAt( x0, y0 ) * ( 1.0f - blendX ) + texelAt( x1, y0 ) * blendX;
            const auto    low      = texelAt( x0, y1 ) * ( 1.0f - blendX ) + texelAt( x1, y1 ) * blendX;
            return top * ( 1.0f - blendY ) + low * blendY;
        }

        /**
         * @brief 선형 보간의 차이 꼴 `x + ( y - x ) * a` 입니다(언리얼 `FMath::Lerp` · HLSL `lerp` 와 같은 식). @p a 가 0 이면 정확히 @p x 이고, 1 이면 @p y 와 한 비트쯤 다를 수 있습니다.
         * @details `lerp` 와 비트가 다르다. 결과를 저장 · 비교하는 곳(노이즈 · 파티클 스폰 · 메시 칠)은 이미 쓰던 식을 이름으로 고른다 — 두 식을 지역 사본으로 다시 적지 않는다.
         */
        template <typename T>
        static SW_INLINE constexpr T lerpDelta( T x, T y, T a )
        {
            static_assert( std::is_arithmetic_v<T>, "T should be arithmetic" );
            return x + ( y - x ) * a;
        }

        /**
         * @brief @p value 를 [@p inMin, @p inMax] 에서 [@p outMin, @p outMax] 로 옮깁니다(자르지 않음 — 언리얼 `GetMappedRangeValueUnclamped`). 입력 범위가 0 폭이면 @p outMin 입니다.
         */
        [[nodiscard]] static SW_INLINE float32 remap( const float32 value, const float32 inMin, const float32 inMax, const float32 outMin, const float32 outMax ) noexcept
        {
            return lerp( outMin, outMax, inverseLerp( inMin, inMax, value ) );
        }

        /** @brief 부드러운 S자 곡선을 그리는 보간을 수행합니다 (Smoothstep). */
        template <typename T>
        static SW_INLINE constexpr T smoothstep( T edge0, T edge1, T x )
        {
            static_assert( std::is_arithmetic_v<T>, "T should be arithmetic" );
            const T t = MathUtil::saturate( MathUtil::inverseLerp( edge0, edge1, x ) );
            return t * t * ( T( 3 ) - T( 2 ) * t );
        }

        /** @brief Catmull-Rom 스플라인 보간을 수행합니다. */
        template <typename T>
        static SW_INLINE constexpr T catmullRom( T v1, T v2, T v3, T v4, T t )
        {
            static_assert( std::is_arithmetic_v<T>, "T should be arithmetic" );
            const T t2 = t * t;
            const T t3 = t2 * t;
            return T( 0.5 ) * ( ( T( 2 ) * v2 ) + ( -v1 + v3 ) * t + ( T( 2 ) * v1 - T( 5 ) * v2 + T( 4 ) * v3 - v4 ) * t2 + ( -v1 + T( 3 ) * v2 - T( 3 ) * v3 + v4 ) * t3 );
        }

        /** @brief Hermite 스플라인 보간을 수행합니다. */
        template <typename T>
        static SW_INLINE constexpr T hermite( T p1, T s1, T p2, T s2, T t )
        {
            static_assert( std::is_arithmetic_v<T>, "T should be arithmetic" );
            const T t2 = t * t;
            const T t3 = t2 * t;
            const T h1 = T( 2 ) * t3 - T( 3 ) * t2 + T( 1 );
            const T h2 = -T( 2 ) * t3 + T( 3 ) * t2;
            const T h3 = t3 - T( 2 ) * t2 + t;
            const T h4 = t3 - t2;
            return h1 * p1 + h2 * p2 + h3 * s1 + h4 * s2;
        }

        /** @brief 정수 @p value 를 @p alignment 의 배수로 올림합니다. @p alignment 가 0 이하면 @p value 그대로이고, 2 의 거듭제곱이면 비트 연산입니다. */
        template <typename T, typename U = T>
        static SW_INLINE constexpr T align( T value, U alignment )
        {
            static_assert( std::is_integral_v<T>, "T should be integral" );
            const T alignT = static_cast<T>( alignment );
            if ( alignT <= T( 0 ) )
                return value;
            if ( isPowerOfTwo( alignT ) )
            {
                const T mask = static_cast<T>( alignT - T( 1 ) );
                return static_cast<T>( ( value + mask ) & ~mask );
            }
            return static_cast<T>( divideAndRoundUp( value, alignT ) * alignT );
        }

        // 전역 난수(스레드마다 다른 씨앗)는 두지 않는다. 어디서나 부를 수 있으면 시뮬레이션이 읽어 리플레이가 갈린다.
        // 시뮬레이션은 씨앗 난수(`DeterministicRandom32`, 씨앗은 `WorldSeed`), 겹치면 안 되는 식별자는 `SecureRandom` 이다(언리얼 `FRandomStream` · 유니티 Netcode 결정성 지침과 같은 갈래).

    private:
        friend struct MathUtilTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief @p value 가 @p from 과 @p to 사이의 어디쯤인지(t, 0.0 ~ 1.0)를 거꾸로 구합니다. 두 값이 거의 같으면 0 입니다. */
        template <typename T>
        static SW_INLINE constexpr T inverseLerp( T from, T to, T value, const float32 epsilon = kEpsilon )
        {
            static_assert( std::is_arithmetic_v<T>, "T should be arithmetic" );
            return ( MathUtil::abs( to - from ) < epsilon ) ? T( 0 ) : ( ( value - from ) / ( to - from ) );
        }
    };
} // namespace sw
