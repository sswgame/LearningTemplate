/**
 * @file MatrixMath.h
 * @brief 쿼터니언(quaternion)과 4x4 행렬(float4x4), 둘로 하는 변환 연산, 스케일 없는 자세(RigidTransform)입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"

namespace sw
{
    // ------------------------------------------------------------------------------
    // 1) quaternion — 축-각 · 오일러 각 · 행렬에서 만들고 곱으로 합성
    // ------------------------------------------------------------------------------
    /**
     * @struct quaternion
     * @brief 3차원 회전을 나타내는 쿼터니언입니다(허수부 x, y, z · 실수부 w). 짐벌 락 없이 보간할 수 있습니다.
     */
    struct SW_API quaternion final
    {
        static const quaternion Identity; /**< 회전이 없는 단위 쿼터니언 (0, 0, 0, 1) */
        /** @brief 성분 형식 · 수입니다(벡터의 `VectorBase::ComponentType` 과 같은 표지). `Hasher::add` 가 성분마다 섞는다. */
        using ComponentType                     = float32;
        static constexpr size_t kComponentCount = 4;

        float32 _x;
        float32 _y;
        float32 _z;
        float32 _w;

        /** @brief 단위 쿼터니언 (0,0,0,1) 으로 둡니다. */
        constexpr explicit quaternion() noexcept
            : _x{ 0.f }
            , _y{ 0.f }
            , _z{ 0.f }
            , _w{ 1.f } {}

        /** @brief (x, y, z, w) 로 둡니다. */
        constexpr explicit quaternion( const float32 x, const float32 y, const float32 z, const float32 w ) noexcept
            : _x{ x }
            , _y{ y }
            , _z{ z }
            , _w{ w } {}

        /** @brief 허수부는 v, 실수부는 scalar 입니다. */
        constexpr explicit quaternion( const float3& v, const float32 scalar ) noexcept
            : _x{ v._x }
            , _y{ v._y }
            , _z{ v._z }
            , _w{ scalar } {}

        /** @brief float4 의 xyzw 를 그대로 씁니다. */
        constexpr explicit quaternion( const float4& v ) noexcept
            : _x{ v._x }
            , _y{ v._y }
            , _z{ v._z }
            , _w{ v._w } {}

        /** @brief 배열의 네 값을 x, y, z, w 로 읽습니다. */
        constexpr explicit quaternion( const float32* pArray ) noexcept
            : _x{ pArray[0] }
            , _y{ pArray[1] }
            , _z{ pArray[2] }
            , _w{ pArray[3] } {}

        /** @brief 축(axis)과 각(angle, 라디안)으로 회전을 만듭니다. 축은 정규화해서 씁니다. 축이 0 벡터(또는 유한하지 않음)면 단위 쿼터니언입니다. */
        static quaternion makeFromAxisAngle( const float3& axis, float32 angle ) noexcept;
        /** @brief 요 · 피치 · 롤(라디안)로 회전을 만듭니다. */
        static quaternion makeFromYawPitchRoll( float32 yaw, float32 pitch, float32 roll ) noexcept;
        /** @brief 오일러 각(라디안)으로 회전을 만듭니다. `_x` 가 피치, `_y` 가 요, `_z` 가 롤입니다. */
        static quaternion makeFromYawPitchRoll( const float3& angles ) noexcept;

        /** @brief from 에서 to 쪽으로 최대 maxAngle(라디안)만큼 돌린 회전을 구합니다. to 를 지나치지는 않습니다. */
        static quaternion rotateTowards( const quaternion& from, const quaternion& to, float32 maxAngle ) noexcept;

        /** @brief 선형 보간한 뒤 정규화합니다(nlerp). 두 회전 사이의 짧은 쪽으로 갑니다. */
        static quaternion lerp( const quaternion& from, const quaternion& to, float32 t ) noexcept;
        /** @brief 구면 선형 보간합니다(짧은 쪽). 두 회전이 거의 같으면 lerp() 로 대신합니다. 결과는 정규화합니다(언리얼 `FQuat::Slerp` 와 같다 — 입력의 반올림 오차가 쌓이지 않게). */
        static quaternion slerp( const quaternion& from, const quaternion& to, float32 t ) noexcept;

        /**
         * @brief q1 을 먼저, q2 를 나중에 적용하는 회전을 구합니다(q2 * q1).
         * @note `operator*` 와 인자 순서가 반대입니다. 행렬로 옮기면 `q1.toMatrix() * q2.toMatrix()` 와 같습니다.
         */
        static quaternion concatenate( const quaternion& q1, const quaternion& q2 ) noexcept;
        /**
         * @brief 방향 from 을 방향 to 로 돌리는 가장 작은 회전을 구합니다. 두 방향이 정반대면 수직인 축으로 180도 돕니다.
         * @details 거의 같은 방향도 단위 회전으로 버리지 않고 반각 공식(외적, 1 + 내적)을 정규화한다(언리얼 `FQuat::FindBetweenNormals`). 사슬 IK 의 마지막 몇 mm 가 0.08° 안쪽이다.
         */
        static quaternion fromToRotation( const float3& from, const float3& to ) noexcept;
        /** @brief 앞(+Z)이 direction 을, 위가 up 쪽을 향하게 하는 회전을 구합니다. direction 이 0 이면 단위 쿼터니언입니다. */
        static quaternion lookRotation( const float3& direction, const float3& up ) noexcept;
        /** @brief 두 회전 사이의 각(라디안)을 구합니다. */
        static float32 getAngleBetween( const quaternion& lhs, const quaternion& rhs ) noexcept;

        /** @brief 노름(길이)을 반환합니다. */
        float32 norm() const noexcept;

        /**
         * @brief 정규화한 사본을 반환합니다. 길이가 0 이면 단위 쿼터니언입니다.
         * @details 제자리 판을 두지 않는다(`float3::normalized` 와 같은 까닭, 제자리로 쓸 때는 `q = q.normalized()`). 언리얼 `FQuat::GetNormalized` 자리다.
         */
        [[nodiscard]] quaternion normalized() const noexcept;

        /**
         * @brief 켤레를 반환합니다(허수부의 부호를 뒤집습니다).
         * @details 제자리 판(`void`)을 두지 않는다. const 아닌 값에서 `q.inverse()` 가 제자리 판으로 골라져 값을 받지 못했다(언리얼 `FQuat::Inverse` 도 값만 돌려준다).
         */
        [[nodiscard]] quaternion conjugate() const noexcept;
        /** @brief 역원을 반환합니다. 노름이 거의 0 이면 단위 쿼터니언입니다. */
        [[nodiscard]] quaternion inverse() const noexcept;

        /** @brief 다른 쿼터니언과의 내적을 구합니다. */
        float32 dot( const quaternion& other ) const noexcept;

        /** @brief 성분이 모두 유한하면 true 입니다(언리얼 `FQuat::ContainsNaN` 의 반대). */
        bool isFinite() const noexcept;
        /** @brief 길이가 1 에서 @p tolerance 안이면 true 입니다(언리얼 `FQuat::IsNormalized` — 노름 제곱으로 잰다). */
        bool isNormalized( float32 tolerance = MathUtil::kLooseEpsilon ) const noexcept;
        /**
         * @brief 이 회전을 축 @p twistAxis(단위) 둘레의 비틀림과 그 나머지(흔들림)로 나눕니다. *this = outSwing * outTwist 입니다(언리얼 `FQuat::ToSwingTwist`).
         * @details 축에 수직인 180° 회전이면 비틀림이 없어 @p outTwist 는 단위 쿼터니언이고 @p outSwing 은 이 회전 그대로다. 관절 제한(Cone 흔들림 · 비틀림)이 쓴다.
         */
        void toSwingTwist( const float3& twistAxis, quaternion& outSwing, quaternion& outTwist ) const noexcept;
        /** @brief 축 @p twistAxis(단위) 둘레 비틀림의 부호 있는 각(라디안, −π ~ π)입니다(언리얼 `FQuat::GetTwistAngle`). */
        [[nodiscard]] float32 getTwistAngle( const float3& twistAxis ) const noexcept;

        /** @brief 오일러 각(라디안)을 구합니다. `_x` 가 피치, `_y` 가 요, `_z` 가 롤로, makeFromYawPitchRoll( angles ) 와 같은 배치입니다. */
        float3 getEulerAngles() const noexcept;
        /** @brief 회전 행렬로 바꿉니다. */
        float4x4 toMatrix() const noexcept;
        /**
         * @brief 벡터 @p v 를 이 회전으로 돌립니다(언리얼 `FQuat::RotateVector`). `toMatrix()` 를 행벡터로 곱한 것과 같은 식이고 행렬을 만들지 않는다.
         * @details 식은 v + 2 q.xyz × ( q.xyz × v + w v ) 다(곱 15 번). 행렬을 거치면 곱 27 번에 16 칸을 채운다. `float3::transform( v, q )` · 이중 쿼터니언이 이 한 벌을 쓴다.
         */
        [[nodiscard]] float3 rotateVector( const float3& v ) const noexcept;
        /** @brief 이 회전이 돌린 오른쪽(+X) · 위(+Y) · 앞(+Z) 축입니다(언리얼 `FQuat::GetRightVector` · `GetUpVector` · `GetForwardVector`). */
        [[nodiscard]] float3 getRightVector() const noexcept;
        [[nodiscard]] float3 getUpVector() const noexcept;
        [[nodiscard]] float3 getForwardVector() const noexcept;

        /** @brief 같은지 비교합니다. */
        bool operator==( const quaternion& other ) const noexcept;
        /** @brief 다른지 비교합니다. */
        bool operator!=( const quaternion& other ) const noexcept;

        /** @brief 더한 뒤 대입합니다. */
        quaternion& operator+=( const quaternion& other ) noexcept;
        /** @brief 뺀 뒤 대입합니다. */
        quaternion& operator-=( const quaternion& other ) noexcept;
        /** @brief 쿼터니언을 곱한 뒤 대입합니다(*this = *this * other). */
        quaternion& operator*=( const quaternion& other ) noexcept;
        /** @brief 스칼라를 곱한 뒤 대입합니다. */
        quaternion& operator*=( float32 scale ) noexcept;
        /** @brief 스칼라로 나눈 뒤 대입합니다. */
        quaternion& operator/=( float32 scale ) noexcept;

        /** @brief 그대로 반환합니다(단항 +). */
        quaternion operator+() const noexcept { return *this; }
        /** @brief 모든 성분의 부호를 뒤집습니다(단항 -). 같은 회전을 나타냅니다. */
        quaternion operator-() const noexcept;

    private:
        /** @brief 노름의 제곱을 반환합니다. */
        float32 normSquared() const noexcept;
    };

    /** @brief 성분별로 더합니다. */
    inline quaternion operator+( const quaternion& lhs, const quaternion& rhs ) noexcept
    {
        return quaternion{ lhs._x + rhs._x, lhs._y + rhs._y, lhs._z + rhs._z, lhs._w + rhs._w };
    }
    /** @brief 성분별로 뺍니다. */
    inline quaternion operator-( const quaternion& lhs, const quaternion& rhs ) noexcept
    {
        return quaternion{ lhs._x - rhs._x, lhs._y - rhs._y, lhs._z - rhs._z, lhs._w - rhs._w };
    }
    /** @brief 해밀턴 곱을 구합니다. `lhs * rhs` 는 rhs 를 먼저, lhs 를 나중에 적용하는 회전입니다. */
    SW_API quaternion operator*( const quaternion& lhs, const quaternion& rhs ) noexcept;
    /** @brief 스칼라를 곱합니다. */
    inline quaternion operator*( const quaternion& q, float32 scale ) noexcept
    {
        return quaternion{ q._x * scale, q._y * scale, q._z * scale, q._w * scale };
    }
    /** @brief 스칼라로 나눕니다. */
    inline quaternion operator/( const quaternion& q, float32 scale ) noexcept
    {
        const float32 inv = 1.f / scale;
        return q * inv;
    }

    /** @brief 스칼라를 곱합니다(scale * q). */
    inline quaternion operator*( float32 scale, const quaternion& q ) noexcept
    {
        return q * scale;
    }

    // ------------------------------------------------------------------------------
    // 2) float4x4 — 이동 · 회전 · 스케일 · 투영 · LookAt. 행 우선, HLSL 과 같은 배치
    // ------------------------------------------------------------------------------
    /** @brief 4x4 변환 행렬입니다. 행 우선으로 저장해 HLSL cbuffer 와 배치를 맞춥니다. 벡터는 행벡터(`v * M`)로 곱합니다. */
    struct SW_API float4x4 final
    {
        static const float4x4 Identity;

        float32 _11, _12, _13, _14;
        float32 _21, _22, _23, _24;
        float32 _31, _32, _33, _34;
        float32 _41, _42, _43, _44;

        /**
         * @brief 16개 성분을 연속된 float 배열(행 우선)로 봅니다.
         * @details GPU 업로드나 절두체 추출처럼 행렬을 배열로 훑는 코드는 이 포인터를 받아 `[0..15]` 로 읽습니다(`&m._11` 을 직접 쓰지 않는다).
         *          객체 주소를 돌려준다. 첫 멤버의 주소(`&_11`)를 돌려주면 정적 분석기가 float 한 칸짜리 영역으로 보고 `[1]` 부터 경계 위반으로 짚는다.
         *          표준 배치 형식이라 두 주소는 같고, 아래 static_assert 가 가정(패딩 없이 16 칸)을 컴파일 타임에 지킵니다.
         */
        const float32* data() const noexcept { return reinterpret_cast<const float32*>( this ); }
        /** @brief 쓰기 가능한 오버로드입니다. */
        float32* data() noexcept { return reinterpret_cast<float32*>( this ); }

        /** @brief 단위 행렬로 둡니다. */
        constexpr float4x4() noexcept
            : _11{ 1.f }
            , _12{ 0.f }
            , _13{ 0.f }
            , _14{ 0.f }
            , _21{ 0.f }
            , _22{ 1.f }
            , _23{ 0.f }
            , _24{ 0.f }
            , _31{ 0.f }
            , _32{ 0.f }
            , _33{ 1.f }
            , _34{ 0.f }
            , _41{ 0.f }
            , _42{ 0.f }
            , _43{ 0.f }
            , _44{ 1.f } {}

        /** @brief 16개 성분을 행 우선으로 채웁니다. */
        constexpr float4x4( float32 m00, float32 m01, float32 m02, float32 m03,
                            float32 m10, float32 m11, float32 m12, float32 m13,
                            float32 m20, float32 m21, float32 m22, float32 m23,
                            float32 m30, float32 m31, float32 m32, float32 m33 ) noexcept
            : _11{ m00 }
            , _12{ m01 }
            , _13{ m02 }
            , _14{ m03 }
            , _21{ m10 }
            , _22{ m11 }
            , _23{ m12 }
            , _24{ m13 }
            , _31{ m20 }
            , _32{ m21 }
            , _33{ m22 }
            , _34{ m23 }
            , _41{ m30 }
            , _42{ m31 }
            , _43{ m32 }
            , _44{ m33 } {}

        /** @brief right · up · front 를 1 · 2 · 3 행에 놓은 회전 행렬을 만듭니다. 이동은 0 입니다. */
        constexpr explicit float4x4( const float3& right, const float3& up, const float3& front ) noexcept
            : _11{ right._x }
            , _12{ right._y }
            , _13{ right._z }
            , _14{ 0.f }
            , _21{ up._x }
            , _22{ up._y }
            , _23{ up._z }
            , _24{ 0.f }
            , _31{ front._x }
            , _32{ front._y }
            , _33{ front._z }
            , _34{ 0.f }
            , _41{ 0.f }
            , _42{ 0.f }
            , _43{ 0.f }
            , _44{ 1.f } {}

        /** @brief 네 행(right · up · front · translation)을 그대로 채웁니다. */
        constexpr explicit float4x4( const float4& right, const float4& up, const float4& front, const float4& translation ) noexcept
            : _11{ right._x }
            , _12{ right._y }
            , _13{ right._z }
            , _14{ right._w }
            , _21{ up._x }
            , _22{ up._y }
            , _23{ up._z }
            , _24{ up._w }
            , _31{ front._x }
            , _32{ front._y }
            , _33{ front._z }
            , _34{ front._w }
            , _41{ translation._x }
            , _42{ translation._y }
            , _43{ translation._z }
            , _44{ translation._w } {}

        /** @brief 배열의 16개 값을 행 우선으로 읽습니다. nullptr 이면 항등 행렬입니다. */
        explicit float4x4( const float32* pArray ) noexcept;

        /** @brief 이동 행렬을 만듭니다. */
        static float4x4 makeTranslation( const float3& position ) noexcept;
        /** @brief 이동 행렬을 만듭니다. */
        static float4x4 makeTranslation( float32 x, float32 y, float32 z ) noexcept;

        /** @brief 축별 스케일 행렬을 만듭니다. */
        static float4x4 makeScale( const float3& scales ) noexcept;
        /** @brief 축별 스케일 행렬을 만듭니다. */
        static float4x4 makeScale( float32 x, float32 y, float32 z ) noexcept;
        /** @brief 세 축에 같은 값을 거는 스케일 행렬을 만듭니다. */
        static float4x4 makeScale( float32 scale ) noexcept;

        /** @brief X축 회전 행렬(라디안)을 만듭니다. */
        static float4x4 makeRotationX( float32 radians ) noexcept;
        /** @brief Y축 회전 행렬(라디안)을 만듭니다. */
        static float4x4 makeRotationY( float32 radians ) noexcept;
        /** @brief Z축 회전 행렬(라디안)을 만듭니다. */
        static float4x4 makeRotationZ( float32 radians ) noexcept;

        /** @brief 축(axis)과 각(angle, 라디안)으로 회전 행렬을 만듭니다. */
        static float4x4 makeFromAxisAngle( const float3& axis, float32 angle ) noexcept;

        /** @brief 세로 시야각(fov, 라디안)과 종횡비로 원근 투영 행렬을 만듭니다. 깊이는 D3D 규약대로 [0, 1] 입니다. */
        static float4x4 makePerspectiveFieldOfView( float32 fov, float32 aspectRatio, float32 nearPlane, float32 farPlane ) noexcept;
        /** @brief 가까운 면의 너비 · 높이로 원근 투영 행렬을 만듭니다. */
        static float4x4 makePerspective( float32 width, float32 height, float32 nearPlane, float32 farPlane ) noexcept;
        /** @brief 가까운 면의 left · right · bottom · top 으로 비대칭 원근 투영 행렬을 만듭니다. */
        static float4x4 makePerspectiveOffCenter( float32 left, float32 right, float32 bottom, float32 top, float32 nearPlane, float32 farPlane ) noexcept;

        /** @brief 너비 · 높이로 직교 투영 행렬을 만듭니다. */
        static float4x4 makeOrthographic( float32 width, float32 height, float32 nearPlane, float32 farPlane ) noexcept;
        /** @brief left · right · bottom · top 으로 비대칭 직교 투영 행렬을 만듭니다. */
        static float4x4 makeOrthographicOffCenter( float32 left, float32 right, float32 bottom, float32 top, float32 nearPlane, float32 farPlane ) noexcept;

        /** @brief position 에서 target 을 바라보는 뷰 행렬을 만듭니다. */
        static float4x4 makeLookAt( const float3& position, const float3& target, const float3& up ) noexcept;
        /** @brief 위치 · 앞 방향 · 위 방향으로 월드 행렬을 만듭니다. */
        static float4x4 makeWorld( const float3& position, const float3& forward, const float3& up ) noexcept;

        /** @brief 쿼터니언 회전을 4x4 행렬로 바꿉니다. */
        static float4x4 makeFromQuaternion( const quaternion& quaternion ) noexcept;
        /** @brief 요 · 피치 · 롤(라디안)로 회전 행렬을 만듭니다. */
        static float4x4 makeFromYawPitchRoll( float32 yaw, float32 pitch, float32 roll ) noexcept;
        /** @brief 오일러 각(라디안)으로 회전 행렬을 만듭니다. `_x` 가 피치, `_y` 가 요, `_z` 가 롤입니다. */
        static float4x4 makeFromYawPitchRoll( const float3& angles ) noexcept;

        /**
         * @brief 스케일 · 회전 · 이동을 한 번에 합성합니다(행벡터 규약의 S * R * T).
         * @details `makeScale( s ) * makeFromYawPitchRoll( … ) * makeTranslation( p )` 와 같은 값이지만 행렬 곱을 하지 않습니다.
         *          스케일은 대각 행렬이고 이동은 마지막 행에만 있어서 결과의 형태가 이미 정해져 있기 때문입니다. 위 3x3 은 회전
         *          행렬의 각 행에 스케일을 곱한 것이고, 마지막 행이 곧 위치입니다. 행렬 곱 두 번(실수 곱 128번)이 곱 아홉 번으로
         *          줄어듭니다. 움직이는 컴포넌트가 모두 매 프레임 지나가는 경로라 이 차이가 프레임 시간에 드러납니다.
         */
        static float4x4 makeTrs( const float3& position, const quaternion& rotation, const float3& scale ) noexcept;
        /**
         * @brief 스케일 · 오일러 회전(요 · 피치 · 롤) · 이동을 한 번에 합성합니다.
         * @param rotation 라디안 단위 오일러 각. `_x` 가 피치, `_y` 가 요, `_z` 가 롤입니다
         *                 (`makeFromYawPitchRoll( angles )` 와 같은 해석입니다).
         * @details 세 각이 모두 0 이면 쿼터니언을 거치지 않고 대각선의 스케일과 위치만 채웁니다. 회전 없는 물체가 흔하기 때문입니다.
         */
        static float4x4 makeTrs( const float3& position, const float3& rotation, const float3& scale ) noexcept;

        /** @brief 성분별로 선형 보간합니다. 회전이 든 행렬이면 결과가 더는 직교하지 않을 수 있습니다. */
        static float4x4 lerp( const float4x4& from, const float4x4& to, float32 t ) noexcept;
        /** @brief matrix 를 적용한 뒤 rotation 으로 돌리는 행렬을 반환합니다(matrix * R). */
        static float4x4 transform( const float4x4& matrix, const quaternion& rotation ) noexcept;

        /**
         * @brief 스케일 · 회전 · 이동으로 분해합니다. 스케일 성분이 하나라도 0 이면 회전을 단위 쿼터니언으로 두고 false 를 반환합니다.
         * @details 회전한 행렬은 축 길이가 ulp 만큼 흔들려 TRS 를 정확히 되찾지 못합니다. 그래서 이름에 Lossy 를 붙여 상태 · 저장 · 해시에
         *          되쓰는 자리에서 눈에 띄게 했습니다(언리얼도 배율 상태는 FTransform 에 두고 FMatrix::GetScaleVector 는 축 길이 근사로 씁니다).
         *          장면 컴포넌트의 월드 배율은 `SceneComponent::getWorldScale` · `decomposeWorldMatrix` 로 읽습니다.
         */
        bool decomposeLossy( float3& outScale, quaternion& outRotation, float3& outTranslation ) const noexcept;

        /** @brief 1 · 2 · 3 행의 길이(축별 스케일의 근사)입니다. 음수 스케일은 구분하지 못하고, 회전한 행렬이면 ulp 만큼 흔들립니다(Godot `Basis::get_scale` 과 같은 근사). */
        float3 getAxisLengths() const noexcept;
        /**
         * @brief 가장 큰 축 길이(1 · 2 · 3 행 길이의 최댓값)입니다.
         * @details 경계 구를 이 행렬로 옮길 때 반지름에 곱합니다. 회전 · 부등 스케일이 섞여도 구가 물체를 덮습니다(언리얼 `GetMaximumAxisScale`).
         */
        float32 getMaximumAxisLength() const noexcept;
        /** @brief 회전을 구합니다(decomposeLossy() 의 회전 부분). 축 길이로 나눠 얻으므로 같은 근사입니다. */
        quaternion getRotationLossy() const noexcept;
        /** @brief 이동(마지막 행)을 반환합니다. */
        float3 getTranslation() const noexcept;
        /** @brief @p rowIndex 행(0 ~ 3)입니다. 행 넷을 버퍼 원소 넷으로 올리는 자리(셰이더가 `float4x4( 행 넷 )` 으로 되돌린다)가 쓴다. */
        float4 getRow( uint32 rowIndex ) const noexcept { return float4{ data()[size_t{ rowIndex } * 4u], data()[size_t{ rowIndex } * 4u + 1u], data()[size_t{ rowIndex } * 4u + 2u], data()[size_t{ rowIndex } * 4u + 3u] }; }
        /** @brief @p columnIndex 열(0 ~ 3)입니다. 전치해 3x4 로 올리는 자리(아핀 행렬의 넷째 열은 늘 0 0 0 1)가 쓴다. */
        float4 getColumn( uint32 columnIndex ) const noexcept { return float4{ data()[columnIndex], data()[columnIndex + 4u], data()[columnIndex + 2u * 4u], data()[columnIndex + 3u * 4u] }; }

        /** @brief 회전과 이동은 그대로 두고 스케일만 바꿉니다. */
        void setScale( const float3& scale ) noexcept;
        /** @brief 스케일과 이동은 그대로 두고 회전만 바꿉니다. */
        void setRotation( const quaternion& rotation ) noexcept;
        /** @brief 이동(마지막 행)만 바꿉니다. */
        void setTranslation( const float3& translation ) noexcept;

        /** @brief 성분 열여섯이 모두 유한하면 true 입니다(언리얼 `FMatrix::ContainsNaN` 의 반대). */
        bool isFinite() const noexcept;
        /**
         * @brief 회전 · 스케일 부분(1 · 2 · 3 행)을 정규 직교로 만든 사본입니다 — 스케일 · 기울임을 빼고 회전만 남깁니다. 이동 · 넷째 열은 그대로입니다.
         * @details 그람-슈미트(1 행 → 2 행 → 3 행 순서, Godot 기저의 정규 직교화와 같다). 3 행은 두 행의 외적이고, 원래 3 행과 반대쪽이면 뒤집어 거울(행렬식 음수)을 지킨다.
         *          행이 0 이거나 앞 행과 나란하면 그 행은 표준 축으로 채운다 — 늘 유한한 직교 행렬이 나온다.
         */
        float4x4 orthogonalize() const noexcept;
        /** @brief 행렬식을 구합니다. */
        float32 determinant() const noexcept;
        /** @brief 전치 행렬을 반환합니다. */
        float4x4 transpose() const noexcept;
        /**
         * @brief 역행렬을 구합니다.
         * @return 특이 행렬이면 `Identity` 를 반환합니다. 실패를 알릴 다른 방법이 없습니다.
         * @warning 그래서 호출하는 쪽이 결과가 Identity 인지 확인해야 할 때가 있습니다. 스케일이 0 인 트랜스폼처럼 역행렬이 없는
         *          행렬을 넘기면 오류 없이 Identity 로 이어지고, 렌더러에서는 물체가 엉뚱한 위치에 조용히 그려지는 모습으로
         *          나타납니다. 판정 기준은 행렬식이 정확히 0 이거나 유한하지 않을 때입니다(절대 임계값은 작은 스케일 · 직교 투영을 항등으로 만든다). 미리 알고 싶으면 `determinant()` 를 직접 보십시오.
         */
        float4x4 inverse() const noexcept;
        /**
         * @brief 넷째 열이 (0, 0, 0, 1) 인 아핀 행렬(TRS 합성 · 부등 스케일 포함)의 역행렬입니다. 위 3x3 의 여인수와 이동 곱 하나만 풀어 `inverse()` 의 4x4 행렬식보다 싸다(언리얼 `FMatrix::InverseFast` · 유니티 `Matrix4x4.inverse` 의 아핀 경로).
         * @details 뒤집을 수 없으면 `inverse()` 와 같이 Identity 입니다. 투영 · 뷰-투영 행렬을 넘기면 틀린 값이 나오니 `inverse()` 를 쓰십시오.
         */
        float4x4 inverseAffine() const noexcept;

        /** @brief 같은지 비교합니다. */
        bool operator==( const float4x4& other ) const noexcept;
        /** @brief 다른지 비교합니다. */
        bool operator!=( const float4x4& other ) const noexcept;

        /** @brief 더한 뒤 대입합니다. */
        float4x4& operator+=( const float4x4& other ) noexcept;
        /** @brief 뺀 뒤 대입합니다. */
        float4x4& operator-=( const float4x4& other ) noexcept;
        /** @brief 행렬을 곱한 뒤 대입합니다(*this = *this * other). */
        float4x4& operator*=( const float4x4& other ) noexcept;
        /** @brief 스칼라를 곱한 뒤 대입합니다. */
        float4x4& operator*=( float32 scale ) noexcept;
        /** @brief 스칼라로 나눈 뒤 대입합니다. */
        float4x4& operator/=( float32 scale ) noexcept;

        /** @brief 그대로 반환합니다(단항 +). */
        float4x4 operator+() const noexcept { return *this; }
        /** @brief 모든 성분의 부호를 뒤집습니다(단항 -). */
        float4x4 operator-() const noexcept;
    };

    // data() 로 [0..15] 를 읽을 수 있다는 가정을 여기서 고정한다. 패딩이 끼거나 첫 멤버가 객체 주소에서 벗어나면 컴파일이 멈춘다.
    static_assert( std::is_standard_layout_v<float4x4> && sizeof( float4x4 ) == 4 * sizeof( float4 ), "float4x4 must be 16 contiguous floats" );

    /** @brief 성분별로 더합니다. */
    inline float4x4 operator+( const float4x4& lhs, const float4x4& rhs ) noexcept
    {
        return float4x4{ lhs._11 + rhs._11, lhs._12 + rhs._12, lhs._13 + rhs._13, lhs._14 + rhs._14, lhs._21 + rhs._21, lhs._22 + rhs._22, lhs._23 + rhs._23, lhs._24 + rhs._24, lhs._31 + rhs._31, lhs._32 + rhs._32, lhs._33 + rhs._33, lhs._34 + rhs._34, lhs._41 + rhs._41, lhs._42 + rhs._42, lhs._43 + rhs._43, lhs._44 + rhs._44 };
    }
    /** @brief 성분별로 뺍니다. */
    inline float4x4 operator-( const float4x4& lhs, const float4x4& rhs ) noexcept
    {
        return float4x4{ lhs._11 - rhs._11, lhs._12 - rhs._12, lhs._13 - rhs._13, lhs._14 - rhs._14, lhs._21 - rhs._21, lhs._22 - rhs._22, lhs._23 - rhs._23, lhs._24 - rhs._24, lhs._31 - rhs._31, lhs._32 - rhs._32, lhs._33 - rhs._33, lhs._34 - rhs._34, lhs._41 - rhs._41, lhs._42 - rhs._42, lhs._43 - rhs._43, lhs._44 - rhs._44 };
    }
    /** @brief 행렬 곱을 구합니다. 행벡터 규약이라 `v * ( A * B )` 는 A 를 먼저, B 를 나중에 적용합니다. */
    inline float4x4 operator*( const float4x4& lhs, const float4x4& rhs ) noexcept
    {
        return float4x4{
            ( lhs._11 * rhs._11 + lhs._12 * rhs._21 + lhs._13 * rhs._31 + lhs._14 * rhs._41 ),
            ( lhs._11 * rhs._12 + lhs._12 * rhs._22 + lhs._13 * rhs._32 + lhs._14 * rhs._42 ),
            ( lhs._11 * rhs._13 + lhs._12 * rhs._23 + lhs._13 * rhs._33 + lhs._14 * rhs._43 ),
            ( lhs._11 * rhs._14 + lhs._12 * rhs._24 + lhs._13 * rhs._34 + lhs._14 * rhs._44 ),

            ( lhs._21 * rhs._11 + lhs._22 * rhs._21 + lhs._23 * rhs._31 + lhs._24 * rhs._41 ),
            ( lhs._21 * rhs._12 + lhs._22 * rhs._22 + lhs._23 * rhs._32 + lhs._24 * rhs._42 ),
            ( lhs._21 * rhs._13 + lhs._22 * rhs._23 + lhs._23 * rhs._33 + lhs._24 * rhs._43 ),
            ( lhs._21 * rhs._14 + lhs._22 * rhs._24 + lhs._23 * rhs._34 + lhs._24 * rhs._44 ),

            ( lhs._31 * rhs._11 + lhs._32 * rhs._21 + lhs._33 * rhs._31 + lhs._34 * rhs._41 ),
            ( lhs._31 * rhs._12 + lhs._32 * rhs._22 + lhs._33 * rhs._32 + lhs._34 * rhs._42 ),
            ( lhs._31 * rhs._13 + lhs._32 * rhs._23 + lhs._33 * rhs._33 + lhs._34 * rhs._43 ),
            ( lhs._31 * rhs._14 + lhs._32 * rhs._24 + lhs._33 * rhs._34 + lhs._34 * rhs._44 ),

            ( lhs._41 * rhs._11 + lhs._42 * rhs._21 + lhs._43 * rhs._31 + lhs._44 * rhs._41 ),
            ( lhs._41 * rhs._12 + lhs._42 * rhs._22 + lhs._43 * rhs._32 + lhs._44 * rhs._42 ),
            ( lhs._41 * rhs._13 + lhs._42 * rhs._23 + lhs._43 * rhs._33 + lhs._44 * rhs._43 ),
            ( lhs._41 * rhs._14 + lhs._42 * rhs._24 + lhs._43 * rhs._34 + lhs._44 * rhs._44 ) };
    }
    /** @brief 스칼라를 곱합니다. */
    inline float4x4 operator*( const float4x4& matrix, float32 scale ) noexcept
    {
        return float4x4{ matrix._11 * scale, matrix._12 * scale, matrix._13 * scale, matrix._14 * scale, matrix._21 * scale, matrix._22 * scale, matrix._23 * scale, matrix._24 * scale, matrix._31 * scale, matrix._32 * scale, matrix._33 * scale, matrix._34 * scale, matrix._41 * scale, matrix._42 * scale, matrix._43 * scale, matrix._44 * scale };
    }
    /** @brief 스칼라로 나눕니다. */
    inline float4x4 operator/( const float4x4& matrix, float32 scale ) noexcept
    {
        const float32 inv = 1.f / scale;
        return matrix * inv;
    }

    /** @brief 스칼라를 곱합니다(scale * m). */
    inline float4x4 operator*( float32 scale, const float4x4& matrix ) noexcept
    {
        return matrix * scale;
    }

    // ------------------------------------------------------------------------------
    // RigidTransform — 스케일 없는 자세(자리 + 회전)
    // ------------------------------------------------------------------------------
    /**
     * @brief 자리와 회전 한 세트입니다. 좌표계는 엔진과 같다(행 벡터, `float3::transform`). 광선을 옮기는 일은 `Ray::moveWithBody`.
     * @details 랙 보정 바디 · 파괴 덩어리 보간 표본 · 바퀴 자세 · 리그 제약 · 물리 디버그 그리기가 함께 쓴다. 유니티 `Pose` · Unity.Mathematics `RigidTransform` 자리이고,
     *          언리얼 `FTransform` 은 스케일을 들어 자세만 오가는 자리에서 칸이 남는다.
     */
    struct RigidTransform
    {
        float3     _position{};
        quaternion _rotation{};

        /** @brief 행렬의 자리와 회전입니다. 배율은 버리고, 축 길이가 0 이라 회전을 풀 수 없으면 회전은 항등입니다(`float4x4::decomposeLossy`). */
        [[nodiscard]] static RigidTransform fromMatrix( const float4x4& matrix )
        {
            float3         scale{};
            RigidTransform pose{};
            static_cast<void>( matrix.decomposeLossy( scale, pose._rotation, pose._position ) ); // 실패해도 자리는 채우고 회전은 항등이다
            pose._rotation = pose._rotation.normalized();
            return pose;
        }

        /** @brief 이 자세의 로컬 점 @p local 을 바깥(부모 · 월드)으로 옮깁니다. */
        [[nodiscard]] float3 transformPosition( const float3& local ) const { return _position + float3::transform( local, _rotation ); }

        /** @brief @p child 를 이 자세 기준으로 봅니다(스케일 없이). */
        [[nodiscard]] RigidTransform makeRelative( const RigidTransform& child ) const
        {
            const quaternion inverse = _rotation.inverse();
            return RigidTransform{ float3::transform( child._position - _position, inverse ), ( inverse * child._rotation ).normalized() };
        }

        /** @brief 상대 자세 @p relative 를 이 자세 위에 얹습니다(`makeRelative` 의 짝). */
        [[nodiscard]] RigidTransform compose( const RigidTransform& relative ) const
        {
            return RigidTransform{ _position + float3::transform( relative._position, _rotation ), ( _rotation * relative._rotation ).normalized() };
        }
    };
} // namespace sw
