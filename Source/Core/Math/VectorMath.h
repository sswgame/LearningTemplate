/**
 * @file VectorMath.h
 * @brief 2D · 3D · 4D 벡터 타입과 그 연산입니다. 행렬 · 쿼터니언은 MatrixMath.h 에 있습니다.
 * @details Direct3D 12 HLSL 의 구조체 메모리 배치와 맞도록 정렬을 유지합니다.
 *          성분마다 같은 연산(사칙 · 내적 · 길이 · 보간 · 비교)은 `VectorBase` 한 벌이고, 형식마다 다른 것(외적 · 투영 · 굴절 · 행렬 변환 · 상수)만 각 형식에 둔다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    /** @brief 회전에 쓰는 단위 쿼터니언입니다. 정의는 MatrixMath.h 에 있습니다. */
    struct quaternion;
    /** @brief 4x4 변환 행렬입니다. 정의는 MatrixMath.h 에 있습니다. */
    struct float4x4;
} // namespace sw

// ------------------------------------------------------------------------------
// 0) 부동소수 축약(FMA 합치기)을 이 헤더의 정의 전체에서 끈다
//
//    결정성(파괴 · 파쇄 · 롤백이 구성 · 플랫폼을 넘어 같은 비트) 때문에 벡터 연산은 축약 없이 짓는다. 축약 금지를 TU 옵션이 아니라 이 구간의 pragma 로 걸면 인라인해도 비트가 같다.
//    클랭은 축약을 프런트엔드가 식 단위로 정하고(`llvm.fmuladd` · `contract` 깃발), 템플릿은 정의 자리의 상태로 인스턴스화된다. 그래서 이 구간에서 정의한 `VectorBase` 의 곱 · 덧셈은
//    부르는 TU 가 축약을 켜도 깃발 없는 명령으로 나오고, 인라인된 뒤에도 백엔드가 합치지 않는다(유니티 Burst 의 결정성 모드 · 언리얼 `FVector` 도 기본 연산은 헤더 인라인이다).
//    - 클랭(clang-cl · Android · 웹): `float_control( push )` 가 축약 상태를 포함한 부동소수 상태 전체를 쌓고 `pop` 이 되돌린다. 그래서 이 헤더를 먼저 include 한
//      유니티 묶음(`sw_set_unity_build`, 여러 .cpp 를 한 TU 로 잇는다)에서도 구간 뒤 · 다음 파일은 명령줄 설정(Release 의 `-ffp-contract=on`, 결정성 TU 의 `off`) 그대로다.
//      되돌리기를 `contract( on )` 으로 적으면 결정성 TU 의 나머지가 축약 켜짐으로 바뀌므로 쓰지 않는다. `#pragma once` 라 묶음 안에서 구간은 한 번이다.
//    - GCC: `push_options` · `optimize( "fp-contract=off" )` · `pop_options`. GCC 는 최적화 옵션이 다른 함수를 인라인하지 않아 호출로 남는다(비트는 같다).
//    - cl.exe: `/fp:precise` 는 VS2022 부터 축약하지 않고 이 저장소는 `/fp:contract` 를 켜지 않는다. pragma 가 없어도 같다.
//    행렬 · 쿼터니언 형식이 필요한 `transform*` 과 `getAngleBetween` 은 `VectorMath.cpp` 의 줄 밖에 있다(인라인 판은 따로 없다).
// ------------------------------------------------------------------------------
#if defined( SW_COMPILER_CLANG )
    #pragma float_control( push )
    #pragma clang fp contract( off )
#elif defined( SW_COMPILER_GCC )
    #pragma GCC push_options
    #pragma GCC optimize( "fp-contract=off" )
#endif

namespace sw
{
    /**
     * @brief 이 구간 안의 보간 다항식입니다. `MathUtil::lerp` · `smoothstep` · `catmullRom` · `hermite` 와 같은 식을 축약을 끈 구간에서 다시 적었다.
     * @details `MathUtil` 의 것은 이 구간 밖(템플릿 정의 자리)의 부동소수 상태로 인스턴스화되어, 부르는 TU 가 축약을 켜면 `a * b + c` 가 FMA 가 된다.
     *          그러면 이 구간의 벡터 보간이 TU 마다 다른 비트를 낸다. 식을 바꿀 때는 `MathUtil` 과 함께 바꾼다.
     */
    struct VectorMathInternal
    {
        template <typename T>
        static SW_INLINE constexpr T lerp( T x, T y, T a ) noexcept
        {
            return x * ( T( 1 ) - a ) + y * a;
        }

        template <typename T>
        static SW_INLINE constexpr T lerpDelta( T x, T y, T a ) noexcept
        {
            return x + ( y - x ) * a;
        }

        template <typename T>
        static SW_INLINE constexpr T smoothstep( T edge0, T edge1, T x ) noexcept
        {
            const T t = MathUtil::saturate( MathUtil::inverseLerp( edge0, edge1, x ) );
            return t * t * ( T( 3 ) - T( 2 ) * t );
        }

        template <typename T>
        static SW_INLINE constexpr T catmullRom( T v1, T v2, T v3, T v4, T t ) noexcept
        {
            const T t2 = t * t;
            const T t3 = t2 * t;
            return T( 0.5 ) * ( ( T( 2 ) * v2 ) + ( -v1 + v3 ) * t + ( T( 2 ) * v1 - T( 5 ) * v2 + T( 4 ) * v3 - v4 ) * t2 + ( -v1 + T( 3 ) * v2 - T( 3 ) * v3 + v4 ) * t3 );
        }

        template <typename T>
        static SW_INLINE constexpr T cubicBezier( T p0, T p1, T p2, T p3, T t ) noexcept
        {
            const T u = T( 1 ) - t;
            return p0 * ( u * u * u ) + p1 * ( T( 3 ) * u * u * t ) + p2 * ( T( 3 ) * u * t * t ) + p3 * ( t * t * t );
        }

        template <typename T>
        static SW_INLINE constexpr T hermite( T p1, T s1, T p2, T s2, T t ) noexcept
        {
            const T t2 = t * t;
            const T t3 = t2 * t;
            const T h1 = T( 2 ) * t3 - T( 3 ) * t2 + T( 1 );
            const T h2 = -T( 2 ) * t3 + T( 3 ) * t2;
            const T h3 = t3 - T( 2 ) * t2 + t;
            const T h4 = t3 - t2;
            return h1 * p1 + h2 * p2 + h3 * s1 + h4 * s2;
        }
    };

    // ------------------------------------------------------------------------------
    // 1) VectorBase — float2 · float3 · float4 · double3 의 성분별 공통 연산(CRTP)
    // ------------------------------------------------------------------------------
    /**
     * @struct VectorBase
     * @brief 성분 @p N 개(`_x` · `_y` · `_z` · `_w` 차례)를 가진 벡터 @p TVector 의 공통 연산입니다. 형식은 이것을 상속하고 성분 · 생성자 · 상수만 둡니다.
     * @details 빈 기반이라 크기 · 배치가 그대로다(아래 static_assert). 성분 차례는 접기 식(fold)으로 펴므로 합의 차례가 손으로 적은 `( x + y ) + z` 와 같고 비트도 같다.
     *          사칙 연산은 숨은 friend 라 ADL 로만 찾는다. 언리얼 `UE::Math::TVector<T>` · Eigen `MatrixBase` 처럼 성분 형식과 차원을 인자로 둔다.
     */
    template <typename TVector, typename TScalar, size_t N>
    struct VectorBase
    {
        static_assert( 2 <= N && N <= 4, "a vector has two to four components" );

        /** @brief 성분 형식입니다. `Hasher::add` 는 이 별칭을 보고 성분마다 -0 · NaN 을 맞춰 섞고, 바이트열 `Hash::compute` 는 실수 성분이면 받지 않는다. */
        using ComponentType = TScalar;
        /** @brief 성분 수입니다(`_x` 부터 차례로). */
        static constexpr size_t kComponentCount = N;

        /** @brief 두 벡터 사이의 거리(유클리드)를 구합니다. */
        static TScalar getDistance( const TVector& from, const TVector& to ) noexcept { return MathUtil::sqrt( getDistanceSquared( from, to ) ); }
        /** @brief 두 벡터 사이 거리의 제곱을 구합니다. 제곱근을 피하고 싶을 때 씁니다. */
        static TScalar getDistanceSquared( const TVector& from, const TVector& to ) noexcept { return ( to - from ).getLengthSquared(); }
        /**
         * @brief 선분 @p from → @p to 위에서 @p point 에 가장 가까운 점의 비율(0 = from, 1 = to)입니다. 길이가 거의 0 인 선분은 0 입니다.
         * @details 가장 가까운 점은 `from + ( to - from ) * ratio` 다(`getClosestPointOnSegment`). 비율 자체가 필요한 곳(탄이 지난 시각)이 이것을 쓴다.
         */
        static TScalar getClosestRatioOnSegment( const TVector& point, const TVector& from, const TVector& to ) noexcept
        {
            const TVector segment       = to - from;
            const TScalar lengthSquared = segment.getLengthSquared();
            if ( lengthSquared <= TScalar( MathUtil::kEpsilon * MathUtil::kEpsilon ) )
                return TScalar( 0 );
            return MathUtil::clamp( ( point - from ).dot( segment ) / lengthSquared, TScalar( 0 ), TScalar( 1 ) );
        }
        /** @brief 선분 @p from → @p to 위에서 @p point 에 가장 가까운 점입니다. 길이가 거의 0 인 선분은 @p from 입니다(언리얼 `FMath::ClosestPointOnSegment`). */
        static TVector getClosestPointOnSegment( const TVector& point, const TVector& from, const TVector& to ) noexcept
        {
            return from + ( to - from ) * getClosestRatioOnSegment( point, from, to );
        }
        /** @brief 점 @p point 에서 선분 @p from → @p to 까지 거리의 제곱입니다(언리얼 `FMath::PointDistToSegmentSquared`). */
        static TScalar getDistanceSquaredToSegment( const TVector& point, const TVector& from, const TVector& to ) noexcept
        {
            return getDistanceSquared( point, getClosestPointOnSegment( point, from, to ) );
        }

        /** @brief 성분별 최솟값으로 된 벡터를 반환합니다. */
        static TVector min( const TVector& lhs, const TVector& rhs ) noexcept
        {
            return each( []( TScalar a, TScalar b )
            { return MathUtil::min( a, b ); }, lhs, rhs );
        }
        /** @brief 성분별 최댓값으로 된 벡터를 반환합니다. */
        static TVector max( const TVector& lhs, const TVector& rhs ) noexcept
        {
            return each( []( TScalar a, TScalar b )
            { return MathUtil::max( a, b ); }, lhs, rhs );
        }

        /** @brief 두 벡터 사이를 t(0 ~ 1)만큼 선형 보간합니다. */
        static TVector lerp( const TVector& from, const TVector& to, TScalar t ) noexcept
        {
            return each( [t]( TScalar a, TScalar b )
            { return VectorMathInternal::lerp( a, b, t ); }, from, to );
        }
        /** @brief 차이 꼴 선형 보간 `from + ( to - from ) * t` 입니다(`MathUtil::lerpDelta` 와 같은 식 — `lerp` 와 비트가 다르다). */
        static TVector lerpDelta( const TVector& from, const TVector& to, TScalar t ) noexcept
        {
            return each( [t]( TScalar a, TScalar b )
            { return VectorMathInternal::lerpDelta( a, b, t ); }, from, to );
        }
        /** @brief 두 벡터 사이를 부드럽게 보간합니다(smoothstep). */
        static TVector smoothStep( const TVector& from, const TVector& to, TScalar t ) noexcept
        {
            return lerp( from, to, VectorMathInternal::smoothstep( TScalar( 0 ), TScalar( 1 ), t ) );
        }
        /** @brief 무게중심(barycentric) 좌표 f, g 로 세 점 사이의 점을 구합니다(v1 + f(v2 - v1) + g(v3 - v1)). */
        static TVector barycentric( const TVector& v1, const TVector& v2, const TVector& v3, TScalar f, TScalar g ) noexcept
        {
            return v1 + f * ( v2 - v1 ) + g * ( v3 - v1 );
        }
        /** @brief Catmull-Rom 스플라인으로 보간합니다. */
        static TVector catmullRom( const TVector& v1, const TVector& v2, const TVector& v3, const TVector& v4, TScalar t ) noexcept
        {
            return each( [t]( TScalar a, TScalar b, TScalar c, TScalar d )
            { return VectorMathInternal::catmullRom( a, b, c, d, t ); }, v1, v2, v3, v4 );
        }
        /** @brief 제어점 넷의 3차 베지어 곡선 위 t(0 ~ 1) 자리입니다(번스타인 기저). */
        static TVector cubicBezier( const TVector& p0, const TVector& p1, const TVector& p2, const TVector& p3, TScalar t ) noexcept
        {
            return each( [t]( TScalar a, TScalar b, TScalar c, TScalar d )
            { return VectorMathInternal::cubicBezier( a, b, c, d, t ); }, p0, p1, p2, p3 );
        }
        /** @brief Hermite 스플라인으로 보간합니다. */
        static TVector hermite( const TVector& p1, const TVector& slope1, const TVector& p2, const TVector& slope2, TScalar t ) noexcept
        {
            return each( [t]( TScalar a, TScalar b, TScalar c, TScalar d )
            { return VectorMathInternal::hermite( a, b, c, d, t ); }, p1, slope1, p2, slope2 );
        }

        /** @brief 법선 normal 에 대해 입사 벡터 source 가 반사된 벡터를 구합니다. 법선이 거의 0 이면 source 그대로입니다. */
        static TVector reflect( const TVector& source, const TVector& normal ) noexcept
        {
            const TScalar normalLengthSquared = normal.getLengthSquared();
            if ( normalLengthSquared < TScalar( MathUtil::kEpsilon ) )
                return source;
            const TVector direction = normal / MathUtil::sqrt( normalLengthSquared );
            return source - ( TScalar( 2 ) * source.dot( direction ) ) * direction;
        }

        /** @brief 각 성분이 [-bound, bound] 안에 있으면 true 입니다(값을 가운데에 둔다, docs/agents/CppStyle.md). */
        bool isInBounds( const TVector& bound ) const noexcept
        {
            return all( []( TScalar value, TScalar limit )
            { return -limit <= value && value <= limit; }, self(), bound );
        }
        /** @brief 성분 중 하나라도 무한대이면 true 입니다. */
        bool isInfinite() const noexcept
        {
            return any( []( TScalar value )
            { return MathUtil::isInfinite( value ); }, self() );
        }
        /** @brief 성분이 모두 유한하면(NaN · 무한대가 없으면) true 입니다(언리얼 `ContainsNaN` 의 반대). `isInfinite` 는 NaN 을 잡지 못한다. */
        bool isFinite() const noexcept
        {
            return all( []( TScalar value )
            { return MathUtil::isFinite( value ); }, self() );
        }
        /** @brief 성분마다 차이가 @p tolerance 보다 작으면 true 입니다(언리얼 `Equals( V, Tolerance )`). `==` 는 허용치가 `MathUtil::kEpsilon` 으로 고정이다. */
        bool nearEqual( const TVector& other, TScalar tolerance ) const noexcept
        {
            return all( [tolerance]( TScalar a, TScalar b )
            { return MathUtil::nearEqual( a, b, tolerance ); }, self(), other );
        }

        /** @brief 다른 벡터와의 내적을 구합니다. */
        TScalar dot( const TVector& other ) const noexcept
        {
            return sum( []( TScalar a, TScalar b )
            { return a * b; }, self(), other );
        }

        /**
         * @brief 정규화한 사본을 반환합니다. 길이가 0 이면(NaN 도) 0 벡터입니다.
         * @details 제자리 판을 두지 않는다. const 아닌 값에서 같은 이름의 제자리 판이 골라져 원본을 몰래 바꿨다(제자리로 쓸 때는 `v = v.normalize()` 로 대입을 드러낸다).
         *          언리얼 `FVector::GetSafeNormal` · 유니티 `Vector3.normalized` 처럼 값만 돌려준다.
         */
        [[nodiscard]] TVector normalize() const noexcept
        {
            const TScalar lengthSquared = getLengthSquared();
            if ( lengthSquared > TScalar( 0 ) )
                return self() * ( TScalar( 1 ) / MathUtil::sqrt( lengthSquared ) );
            return TVector::Zero;
        }
        /** @brief 정규화한 사본입니다. 길이가 @p minLength 이하이거나 유한하지 않으면 @p fallback 입니다(방향이 없는 입력 — 문턱은 부르는 쪽의 단위가 정한다). */
        TVector normalizeOr( const TVector& fallback, TScalar minLength ) const noexcept
        {
            const TScalar length = getLength();
            if ( length <= minLength || MathUtil::isFinite( length ) == false )
                return fallback;
            return self() / length;
        }

        /** @brief 각 성분을 minValue ~ maxValue 로 자른 사본을 반환합니다. 제자리 판(`clamp`)은 `normalize` 와 같은 까닭으로 두지 않는다. */
        [[nodiscard]] TVector clamped( const TVector& minValue, const TVector& maxValue ) const noexcept
        {
            return each( []( TScalar value, TScalar low, TScalar high )
            { return MathUtil::clamp( value, low, high ); }, self(), minValue, maxValue );
        }

        /** @brief 길이가 @p maxLength 를 넘으면 그 길이로 줄인 사본이고, 아니면 그대로입니다(언리얼 `GetClampedToMaxSize`). 입력 축 · 조종 방향을 단위 원 안에 둘 때 씁니다. */
        [[nodiscard]] TVector clampedToLength( TScalar maxLength ) const noexcept
        {
            const TScalar length = getLength();
            if ( length <= maxLength )
                return self();
            return each( [length, maxLength]( TScalar value )
            { return value / length * maxLength; }, self() );
        }

        /** @brief 길이를 반환합니다. */
        TScalar getLength() const noexcept { return MathUtil::sqrt( getLengthSquared() ); }
        /** @brief 길이의 제곱을 반환합니다. */
        TScalar getLengthSquared() const noexcept { return dot( self() ); }

        /** @brief 성분마다 `MathUtil::nearEqual`(기본 허용치)로 같은지 비교합니다. */
        bool operator==( const TVector& other ) const noexcept
        {
            return all( []( TScalar a, TScalar b )
            { return MathUtil::nearEqual( a, b ); }, self(), other );
        }
        /** @brief 다른지 비교합니다. */
        bool operator!=( const TVector& other ) const noexcept { return ( *this == other ) == false; }

        /** @brief 더한 뒤 대입합니다. */
        TVector& operator+=( const TVector& other ) noexcept { return self() = self() + other; }
        /** @brief 뺀 뒤 대입합니다. */
        TVector& operator-=( const TVector& other ) noexcept { return self() = self() - other; }
        /** @brief 곱한 뒤 대입합니다. */
        TVector& operator*=( TScalar scale ) noexcept { return self() = self() * scale; }
        /** @brief 나눈 뒤 대입합니다(역수를 한 번 구해 곱합니다). */
        TVector& operator/=( TScalar scale ) noexcept { return self() = self() / scale; }

        /** @brief 그대로 반환합니다(단항 +). */
        TVector operator+() const noexcept { return self(); }
        /** @brief 부호를 뒤집습니다(단항 -). */
        TVector operator-() const noexcept
        {
            return each( []( TScalar a )
            { return -a; }, self() );
        }

        /** @brief 성분별로 더합니다. */
        friend TVector operator+( const TVector& lhs, const TVector& rhs ) noexcept
        {
            return each( []( TScalar a, TScalar b )
            { return a + b; }, lhs, rhs );
        }
        /** @brief 성분별로 뺍니다. */
        friend TVector operator-( const TVector& lhs, const TVector& rhs ) noexcept
        {
            return each( []( TScalar a, TScalar b )
            { return a - b; }, lhs, rhs );
        }
        /** @brief 스칼라를 곱합니다. */
        friend TVector operator*( const TVector& v, TScalar scale ) noexcept
        {
            return each( [scale]( TScalar a )
            { return a * scale; }, v );
        }
        /** @brief 스칼라를 곱합니다(scale * v). */
        friend TVector operator*( TScalar scale, const TVector& v ) noexcept { return v * scale; }
        /** @brief 스칼라로 나눕니다(역수를 한 번 구해 곱합니다). */
        friend TVector operator/( const TVector& v, TScalar scale ) noexcept { return v * ( TScalar( 1 ) / scale ); }

    private:
        // 아래 도우미는 강제 인라인이다. 성분 수만큼 펼친 식이 손으로 적은 식과 같은 명령이 되게 한다(최적화를 끈 구성에서도 호출이 남지 않는다).
        const TVector& self() const noexcept { return static_cast<const TVector&>( *this ); }
        TVector&       self() noexcept { return static_cast<TVector&>( *this ); }

        /** @brief @p I 번째 성분입니다(`_x` · `_y` · `_z` · `_w`). */
        template <size_t I>
        static SW_INLINE TScalar at( const TVector& v ) noexcept
        {
            if constexpr ( I == 0 )
                return v._x;
            else if constexpr ( I == 1 )
                return v._y;
            else if constexpr ( I == 2 )
                return v._z;
            else
                return v._w;
        }

        /** @brief 벡터들의 @p I 번째 성분으로 @p function 을 부릅니다. */
        template <size_t I, typename TFunction, typename... TVectors>
        static SW_INLINE auto applyAt( const TFunction& function, const TVectors&... vectors ) noexcept
        {
            return function( at<I>( vectors )... );
        }

        template <typename TFunction, size_t... I, typename... TVectors>
        static SW_INLINE TVector eachImpl( const TFunction& function, std::index_sequence<I...>, const TVectors&... vectors ) noexcept
        {
            return TVector{ applyAt<I>( function, vectors... )... };
        }
        template <typename TFunction, size_t... I, typename... TVectors>
        static SW_INLINE bool allImpl( const TFunction& function, std::index_sequence<I...>, const TVectors&... vectors ) noexcept
        {
            return ( applyAt<I>( function, vectors... ) && ... );
        }
        template <typename TFunction, size_t... I, typename... TVectors>
        static SW_INLINE bool anyImpl( const TFunction& function, std::index_sequence<I...>, const TVectors&... vectors ) noexcept
        {
            return ( applyAt<I>( function, vectors... ) || ... );
        }
        template <typename TFunction, size_t... I, typename... TVectors>
        static SW_INLINE TScalar sumImpl( const TFunction& function, std::index_sequence<I...>, const TVectors&... vectors ) noexcept
        {
            return ( ... + applyAt<I>( function, vectors... ) ); // 왼쪽 접기 — ( ( x + y ) + z ) 차례가 손으로 적은 식과 같다
        }

        /** @brief 성분마다 @p function 의 값으로 새 벡터를 만듭니다. */
        template <typename TFunction, typename... TVectors>
        static SW_INLINE TVector each( const TFunction& function, const TVectors&... vectors ) noexcept
        {
            return eachImpl( function, std::make_index_sequence<N>{}, vectors... );
        }
        /** @brief 모든 성분에서 @p function 이 참이면 true 입니다. */
        template <typename TFunction, typename... TVectors>
        static SW_INLINE bool all( const TFunction& function, const TVectors&... vectors ) noexcept
        {
            return allImpl( function, std::make_index_sequence<N>{}, vectors... );
        }
        /** @brief 한 성분에서라도 @p function 이 참이면 true 입니다. */
        template <typename TFunction, typename... TVectors>
        static SW_INLINE bool any( const TFunction& function, const TVectors&... vectors ) noexcept
        {
            return anyImpl( function, std::make_index_sequence<N>{}, vectors... );
        }
        /** @brief 성분마다 @p function 의 값을 x 부터 차례로 더합니다. */
        template <typename TFunction, typename... TVectors>
        static SW_INLINE TScalar sum( const TFunction& function, const TVectors&... vectors ) noexcept
        {
            return sumImpl( function, std::make_index_sequence<N>{}, vectors... );
        }
    };

    // ------------------------------------------------------------------------------
    // 2) float2 — 2D. UV · 화면 좌표
    // ------------------------------------------------------------------------------
    /**
     * @struct float2
     * @brief 2차원 부동소수점 벡터입니다(UV 좌표, 화면 좌표 등).
     */
    struct float2 final : VectorBase<float2, float32, 2>
    {
        SW_API static const float2 Zero;
        SW_API static const float2 UnitX;
        SW_API static const float2 UnitY;
        SW_API static const float2 UnitScale;

        float32 _x;
        float32 _y;

        /** @brief (0, 0) 으로 둡니다. */
        constexpr float2() noexcept
            : _x{ 0.f }
            , _y{ 0.f } {}

        /** @brief x=y=value 로 둡니다. */
        constexpr explicit float2( const float32 value ) noexcept
            : _x{ value }
            , _y{ value } {}

        /** @brief (x, y) 로 둡니다. */
        constexpr float2( const float32 x, const float32 y ) noexcept
            : _x{ x }
            , _y{ y } {}

        /** @brief 배열 [0],[1] 을 x,y 로 읽습니다. */
        constexpr explicit float2( const float32* pArray ) noexcept
            : _x{ pArray[0] }
            , _y{ pArray[1] } {}

        /** @brief 쿼터니언으로 2D 벡터를 회전합니다. */
        SW_API static float2 transform( const float2& v, const quaternion& rotation ) noexcept;

        /** @brief 4x4 행렬로 2D 좌표(z = 0, w = 1)를 변환합니다. */
        SW_API static float2 transform( const float2& v, const float4x4& matrix ) noexcept;

        /** @brief 4x4 행렬로 2D 방향(w = 0)을 변환합니다 — 평행 이동은 무시하고 회전 · 스케일만 겁니다(언리얼 `TransformVector`). */
        SW_API static float2 transformVector( const float2& v, const float4x4& matrix ) noexcept;
    };
    static_assert( sizeof( float2 ) == 2 * sizeof( float32 ), "float2 must be 2 contiguous floats" );

    // ------------------------------------------------------------------------------
    // 2-a) int2 — 2D 정수 좌표. 타일 · 픽셀 · 정수 경계
    // ------------------------------------------------------------------------------
    /**
     * @struct int2
     * @brief 2차원 정수 벡터입니다(타일 좌표, 화면 픽셀 좌표, 정수 경계).
     *
     * @details float2 로 대신하지 않는 이유. 타일과 픽셀은 세는 값이지 측정하는 값이 아닙니다. float2 에 담으면 정수가 아닌
     *          값이 섞여 들 수 있고, 비교가 오차에 걸립니다. 언리얼도 같은 이유로 `FVector2D` 와 별개로 `FIntPoint` 를 둡니다.
     *
     * @note 일부러 얇게 두었습니다. 정규화 · 길이 · 보간 · 행렬 변환은 넣지 않았습니다. 정수 좌표에서는 뜻이 없거나 실수로
     *       넘어가야 하는 연산이라, 필요해지면 쓰는 쪽을 보고 더합니다. 3성분(`int3`)도 만들지 않았습니다. 유일한 후보였던
     *       공간 해시의 셀 좌표(옛 겹침 월드의 `CellCoord`)는 공간 해시의 키라서 벡터 연산을 하지 않고 전용 해시 함수 객체를 달기 때문에,
     *       벡터 타입으로 바꿀 이유가 없습니다. `VectorBase` 를 상속하지 않는 것도 같은 까닭이다(오차 비교 · 정규화가 뜻이 없다).
     */
    struct int2 final
    {
        int32 _x;
        int32 _y;

        /** @brief (0, 0) 으로 둡니다. */
        constexpr int2() noexcept
            : _x{ 0 }
            , _y{ 0 } {}

        /** @brief x=y=value 로 둡니다. */
        constexpr explicit int2( const int32 value ) noexcept
            : _x{ value }
            , _y{ value } {}

        /** @brief (x, y) 로 둡니다. */
        constexpr int2( const int32 x, const int32 y ) noexcept
            : _x{ x }
            , _y{ y } {}

        /** @brief 성분별 최솟값으로 구성된 벡터를 반환합니다. */
        static constexpr int2 min( const int2& lhs, const int2& rhs ) noexcept
        {
            return int2{ lhs._x < rhs._x ? lhs._x : rhs._x, lhs._y < rhs._y ? lhs._y : rhs._y };
        }

        /** @brief 성분별 최댓값으로 구성된 벡터를 반환합니다. */
        static constexpr int2 max( const int2& lhs, const int2& rhs ) noexcept
        {
            return int2{ lhs._x > rhs._x ? lhs._x : rhs._x, lhs._y > rhs._y ? lhs._y : rhs._y };
        }

        /** @brief 실수 벡터로 넓힙니다. 측정하는 값으로 넘어갈 때만 씁니다. */
        constexpr float2 toFloat2() const noexcept { return float2{ static_cast<float32>( _x ), static_cast<float32>( _y ) }; }

        /** @brief 같은지 비교합니다. 정수라 오차가 없습니다. */
        constexpr bool operator==( const int2& other ) const noexcept { return _x == other._x && _y == other._y; }
        /** @brief 다른지 비교합니다. */
        constexpr bool operator!=( const int2& other ) const noexcept { return ( *this == other ) == false; }

        /** @brief 더한 뒤 대입합니다. */
        constexpr int2& operator+=( const int2& other ) noexcept
        {
            _x += other._x;
            _y += other._y;
            return *this;
        }

        /** @brief 뺀 뒤 대입합니다. */
        constexpr int2& operator-=( const int2& other ) noexcept
        {
            _x -= other._x;
            _y -= other._y;
            return *this;
        }

        /** @brief 그대로 반환합니다(단항 +). */
        constexpr int2 operator+() const noexcept { return *this; }
        /** @brief 부호를 뒤집습니다(단항 -). */
        constexpr int2 operator-() const noexcept { return int2{ -_x, -_y }; }
    };

    /** @brief 성분별로 더합니다. */
    constexpr int2 operator+( const int2& lhs, const int2& rhs ) noexcept
    {
        return int2{ lhs._x + rhs._x, lhs._y + rhs._y };
    }
    /** @brief 성분별로 뺍니다. */
    constexpr int2 operator-( const int2& lhs, const int2& rhs ) noexcept
    {
        return int2{ lhs._x - rhs._x, lhs._y - rhs._y };
    }
    /** @brief 정수를 곱합니다. */
    constexpr int2 operator*( const int2& v, int32 scale ) noexcept
    {
        return int2{ v._x * scale, v._y * scale };
    }
    /** @brief 정수를 곱합니다(scale * v). */
    constexpr int2 operator*( int32 scale, const int2& v ) noexcept
    {
        return v * scale;
    }

    // ------------------------------------------------------------------------------
    // 3) float3 — 3D. 외적 · 수평 거리 · 투영 · 굴절
    // ------------------------------------------------------------------------------
    /**
     * @struct float3
     * @brief 3차원 부동소수점 벡터입니다(월드 좌표, 방향 벡터, RGB 색상 등).
     */
    struct float3 final : VectorBase<float3, float32, 3>
    {
        SW_API static const float3 Zero;
        SW_API static const float3 UnitX;
        SW_API static const float3 UnitY;
        SW_API static const float3 UnitZ;
        SW_API static const float3 UnitScale;
        SW_API static const float3 Up;
        SW_API static const float3 Down;
        SW_API static const float3 Right;
        SW_API static const float3 Left;
        SW_API static const float3 Forward;
        SW_API static const float3 Backward;

        float32 _x;
        float32 _y;
        float32 _z;

        /**
         * @brief 세 성분을 연속된 float 배열로 봅니다.
         * @details `&v._x` 를 `const float32*` 로 넘겨 `[1]` · `[2]` 를 읽는 코드가 여럿 있습니다. 형식상으로는 배열이 아닌 멤버를
         *          배열처럼 읽는 것이라 정적 분석기가 경계 위반으로 짚습니다. 그 가정을 이 함수 한 곳에 모으고, 아래 static_assert 가
         *          가정(패딩 없음)을 컴파일 타임에 지킵니다.
         */
        const float32* data() const noexcept { return &_x; }
        /** @brief 쓰기 가능한 오버로드입니다. */
        float32* data() noexcept { return &_x; }

        /** @brief (0, 0, 0) 으로 둡니다. */
        constexpr float3() noexcept
            : _x{ 0.f }
            , _y{ 0.f }
            , _z{ 0.f } {}

        /** @brief x = y = z = value 로 둡니다. */
        constexpr explicit float3( const float32 value ) noexcept
            : _x{ value }
            , _y{ value }
            , _z{ value } {}

        /** @brief (x, y, z) 로 둡니다. */
        constexpr float3( const float32 x, const float32 y, const float32 z ) noexcept
            : _x{ x }
            , _y{ y }
            , _z{ z } {}

        /** @brief 배열 [0],[1],[2] 를 x, y, z 로 읽습니다. */
        constexpr explicit float3( const float32* pArray ) noexcept
            : _x{ pArray[0] }
            , _y{ pArray[1] }
            , _z{ pArray[2] } {}

        /** @brief 2D 벡터와 z 성분으로 만듭니다. */
        constexpr float3( const float2& xy, const float32 z ) noexcept
            : _x{ xy._x }
            , _y{ xy._y }
            , _z{ z } {}

        /**
         * @brief 2D 벡터를 Z 0 인 3D 로 넓힙니다. Z 를 0 으로 두는 넓히기의 유일한 철자다(`float3{ xy, 0.0f }` 를 쓰지 않는다. Z 가 0 이 아니면 `float3( xy, z )`).
         * @details 3D 판은 그대로 돌려줍니다. 차원이 템플릿 인자라 2D · 3D 값을 같은 이름으로 넘기는 코드가 이 한 쌍을 부른다.
         */
        static constexpr float3 fromPlanar( const float2& xy ) noexcept { return float3{ xy, 0.0f }; }
        static constexpr float3 fromPlanar( const float3& xyz ) noexcept { return xyz; }

        /** @brief 지면(XZ) 평면의 2D 벡터를 높이(y) 0 인 3D 로 옮깁니다(`float3{ xz._x, 0, xz._y }`). `getHorizontal` 의 짝이다. 높이가 0 이 아니면 `float3( xz._x, height, xz._y )`. */
        static constexpr float3 fromHorizontal( const float2& xz ) noexcept { return float3{ xz._x, 0.0f, xz._y }; }

        /** @brief 높이(y)를 뺀 수평(XZ 평면) 거리를 구합니다. */
        static float32 getHorizontalDistance( const float3& from, const float3& to ) noexcept;

        /** @brief 높이(y)를 뺀 수평(XZ 평면) 거리의 제곱을 구합니다. */
        static float32 getHorizontalDistanceSquared( const float3& from, const float3& to ) noexcept;

        /** @brief 높이(y)를 0 으로 둔 수평(XZ 평면) 사본입니다. 수평 방향은 `getHorizontal().normalizeOr( … )` 다(언리얼 `FVector::GetSafeNormal2D`). */
        float3 getHorizontal() const noexcept { return float3{ _x, 0.0f, _z }; }

        /** @brief 성분별 곱(스케일 적용 · 색 곱)입니다. `operator*` 는 스칼라 곱만이라 손으로 세 성분을 적던 자리가 쓴다. */
        static float3 multiply( const float3& lhs, const float3& rhs ) noexcept;

        /** @brief from 을 to 방향으로 투영한 벡터를 구합니다. to 가 거의 0 이면 영벡터입니다. */
        static float3 project( const float3& from, const float3& to ) noexcept;

        /** @brief from 에서 to 방향 성분을 뺀 나머지(to 에 수직인 성분)를 구합니다. */
        static float3 perpendicular( const float3& from, const float3& to ) noexcept;

        /**
         * @brief 단위 법선 @p normal 에 수직인 두 단위 축입니다(tangent × bitangent = normal). 면에 점을 눕히거나 2D 로 펼칠 때 씁니다.
         * @details 보조 축은 +Y 이고, 법선이 Y 와 0.9 넘게 나란하면 +X 다(외적이 작아져 정밀도를 잃지 않게). 같은 법선이면 늘 같은 축이라 단면 UV 가 결정적이다.
         */
        static void makeTangentBasis( const float3& normal, float3& outTangent, float3& outBitangent ) noexcept;

        /** @brief 법선 normal 에 대해 입사 벡터 source 가 굴절률 refractionIndex 로 굴절된 벡터를 구합니다. */
        static float3 refract( const float3& source, const float3& normal, float32 refractionIndex ) noexcept;

        /** @brief 쿼터니언으로 3D 벡터를 회전합니다. */
        SW_API static float3 transform( const float3& v, const quaternion& rotation ) noexcept;

        /** @brief 4x4 행렬로 3D 좌표(w = 1)를 변환합니다. 원근 나눗셈은 하지 않습니다. */
        SW_API static float3 transform( const float3& v, const float4x4& matrix ) noexcept;

        /**
         * @brief 4x4 행렬로 3D 방향(w = 0)을 변환합니다 — 평행 이동은 무시하고 회전 · 스케일만 겁니다(언리얼 `TransformVector`).
         * @details 법선 변환이 아니다 — 비균등 스케일에서 법선은 역전치(여인수) 행렬로 옮겨야 한다
         *          (셰이더의 `Transform::computeWorldNormal`). 법선을 옮기려면 `matrix.inverse().transpose()` 를 넘긴다.
         */
        SW_API static float3 transformVector( const float3& v, const float4x4& matrix ) noexcept;

        /** @brief 다른 벡터와의 외적을 구합니다. */
        float3 cross( const float3& other ) const noexcept;

        /** @brief 두 벡터 사이의 각도(라디안)를 구합니다. */
        SW_API float32 getAngleBetween( const float3& other ) const noexcept;
    };
    static_assert( sizeof( float3 ) == 3 * sizeof( float32 ), "float3 must be 3 contiguous floats" );

    // ------------------------------------------------------------------------------
    // 4) float4 — 동차 좌표 · RGBA. HLSL float4 와 같은 배치
    // ------------------------------------------------------------------------------
    /**
     * @struct float4
     * @brief 4차원 부동소수점 벡터입니다(동차 좌표, RGBA 색상, 셰이더 상수 버퍼의 정렬 단위).
     */
    struct float4 final : VectorBase<float4, float32, 4>
    {
        SW_API static const float4 Zero;
        SW_API static const float4 UnitX;
        SW_API static const float4 UnitY;
        SW_API static const float4 UnitZ;
        SW_API static const float4 UnitW;
        SW_API static const float4 UnitScale;

        float32 _x;
        float32 _y;
        float32 _z;
        float32 _w;

        /** @brief (0, 0, 0, 0) 으로 둡니다. */
        constexpr float4() noexcept
            : _x{ 0.f }
            , _y{ 0.f }
            , _z{ 0.f }
            , _w{ 0.f } {}

        /** @brief x = y = z = w = value 로 둡니다. */
        constexpr explicit float4( const float32 value ) noexcept
            : _x{ value }
            , _y{ value }
            , _z{ value }
            , _w{ value } {}

        /** @brief (x, y, z, w) 로 둡니다. */
        constexpr float4( const float32 x, const float32 y, const float32 z, const float32 w ) noexcept
            : _x{ x }
            , _y{ y }
            , _z{ z }
            , _w{ w } {}

        /** @brief 배열 [0] ~ [3] 을 x, y, z, w 로 읽습니다. */
        constexpr explicit float4( const float32* pArray ) noexcept
            : _x{ pArray[0] }
            , _y{ pArray[1] }
            , _z{ pArray[2] }
            , _w{ pArray[3] } {}

        /** @brief 3D 벡터와 w 성분으로 만듭니다. */
        constexpr float4( const float3& xyz, const float32 w ) noexcept
            : _x{ xyz._x }
            , _y{ xyz._y }
            , _z{ xyz._z }
            , _w{ w } {}

        /** @brief 두 2D 벡터(xy, zw)로 만듭니다. */
        constexpr float4( const float2& xy, const float2& zw ) noexcept
            : _x{ xy._x }
            , _y{ xy._y }
            , _z{ zw._x }
            , _w{ zw._y } {}

        /** @brief 쿼터니언으로 회전합니다. */
        SW_API static float4 transform( const float4& v, const quaternion& rotation ) noexcept;
        /** @brief 4x4 행렬로 변환합니다. */
        SW_API static float4 transform( const float4& v, const float4x4& matrix ) noexcept;
        /** @brief 4x4 행렬의 회전 · 스케일 부분(3x3)으로 방향을 변환합니다(언리얼 `TransformVector`). 결과의 w 는 0 입니다. */
        SW_API static float4 transformVector( const float4& v, const float4x4& matrix ) noexcept;
    };
    static_assert( sizeof( float4 ) == 4 * sizeof( float32 ), "float4 must be 4 contiguous floats" );

    // ------------------------------------------------------------------------------
    // 5) double3 — 배정밀도 3D
    // ------------------------------------------------------------------------------
    /** @brief 배정밀도 3D 벡터입니다. */
    struct double3 final : VectorBase<double3, float64, 3>
    {
        SW_API static const double3 Zero;
        SW_API static const double3 UnitX;
        SW_API static const double3 UnitY;
        SW_API static const double3 UnitZ;
        SW_API static const double3 UnitScale;

        float64 _x;
        float64 _y;
        float64 _z;

        /** @brief (0, 0, 0) 으로 둡니다. */
        constexpr double3() noexcept
            : _x{ 0.0 }
            , _y{ 0.0 }
            , _z{ 0.0 } {}

        /** @brief x = y = z = value 로 둡니다. */
        constexpr explicit double3( const float64 value ) noexcept
            : _x{ value }
            , _y{ value }
            , _z{ value } {}

        /** @brief float3 를 배정밀도로 넓힙니다. */
        constexpr explicit double3( const float3& f ) noexcept
            : _x{ static_cast<float64>( f._x ) }
            , _y{ static_cast<float64>( f._y ) }
            , _z{ static_cast<float64>( f._z ) } {}

        /** @brief (x, y, z) 로 둡니다. */
        constexpr double3( const float64 x, const float64 y, const float64 z ) noexcept
            : _x{ x }
            , _y{ y }
            , _z{ z } {}

        /** @brief 배열 [0],[1],[2] 를 x, y, z 로 읽습니다. */
        constexpr explicit double3( const float64* pArray ) noexcept
            : _x{ pArray[0] }
            , _y{ pArray[1] }
            , _z{ pArray[2] } {}

        /** @brief 다른 벡터와의 외적을 구합니다. */
        double3 cross( const double3& other ) const noexcept;

        /** @brief float3 로 좁힙니다(정밀도가 떨어집니다). */
        float3 toFloat3() const noexcept { return float3{ static_cast<float32>( _x ), static_cast<float32>( _y ), static_cast<float32>( _z ) }; }
    };
    static_assert( sizeof( double3 ) == 3 * sizeof( float64 ), "double3 must be 3 contiguous doubles" );
} // namespace sw

namespace sw
{
    inline float32 float3::getHorizontalDistance( const float3& from, const float3& to ) noexcept
    {
        return MathUtil::sqrt( getHorizontalDistanceSquared( from, to ) );
    }

    inline float32 float3::getHorizontalDistanceSquared( const float3& from, const float3& to ) noexcept
    {
        const float32 deltaX = to._x - from._x;
        const float32 deltaZ = to._z - from._z;
        return deltaX * deltaX + deltaZ * deltaZ;
    }

    inline float3 float3::multiply( const float3& lhs, const float3& rhs ) noexcept
    {
        return float3{ lhs._x * rhs._x, lhs._y * rhs._y, lhs._z * rhs._z };
    }

    inline float3 float3::refract( const float3& source, const float3& normal, float32 refractionIndex ) noexcept
    {
        // 식은 DirectXMath XMVector3Refract 와 같다(법선은 단위 벡터로 만든다).
        // 전반사(근이 음수)면 영 벡터다.
        const float32 normalLengthSq = normal.getLengthSquared();
        if ( normalLengthSq < MathUtil::kEpsilon )
            return source;
        const float3  direction   = normal / MathUtil::sqrt( normalLengthSq );
        const float32 incidentDot = source.dot( direction );
        const float32 radicand    = 1.f - refractionIndex * refractionIndex * ( 1.f - incidentDot * incidentDot );
        if ( radicand < 0.f )
            return float3{};
        return refractionIndex * source - ( refractionIndex * incidentDot + MathUtil::sqrt( radicand ) ) * direction;
    }

    inline float3 float3::project( const float3& from, const float3& to ) noexcept
    {
        const float32 toLengthSq = to.getLengthSquared();
        if ( toLengthSq < MathUtil::kEpsilon )
            return Zero;
        const float3  direction  = to / MathUtil::sqrt( toLengthSq );
        const float32 dotProduct = from.dot( direction );
        return direction * dotProduct;
    }

    inline float3 float3::perpendicular( const float3& from, const float3& to ) noexcept
    {
        return from - project( from, to );
    }

    inline void float3::makeTangentBasis( const float3& normal, float3& outTangent, float3& outBitangent ) noexcept
    {
        constexpr float32 kMaxHelperAlignment = 0.9f;
        const float3      helper              = MathUtil::abs( normal._y ) < kMaxHelperAlignment ? float3{ 0.0f, 1.0f, 0.0f } : float3{ 1.0f, 0.0f, 0.0f };
        outTangent                            = helper.cross( normal ).normalize();
        outBitangent                          = normal.cross( outTangent );
    }

    inline float3 float3::cross( const float3& other ) const noexcept
    {
        return float3{ _y * other._z - _z * other._y, _z * other._x - _x * other._z, _x * other._y - _y * other._x };
    }

    inline double3 double3::cross( const double3& other ) const noexcept
    {
        return double3{ _y * other._z - _z * other._y, _z * other._x - _x * other._z, _x * other._y - _y * other._x };
    }
} // namespace sw

#if defined( SW_COMPILER_CLANG )
    #pragma float_control( pop )
#elif defined( SW_COMPILER_GCC )
    #pragma GCC pop_options
#endif
