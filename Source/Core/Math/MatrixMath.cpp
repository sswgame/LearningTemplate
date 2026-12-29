#include "pch.h"

#include "Core/Math/MatrixMath.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    namespace
    {
        struct MatrixMathInternal
        {
            static constexpr float32 kNearVerticalDot = 0.99f;   ///< 보는 방향이 위아래와 거의 나란하다
            static constexpr float32 kSlerpLinearDot  = 0.9995f; ///< 두 회전이 거의 같으면 선형 보간으로 간다(0 나누기를 피한다)
            static constexpr float32 kMinFieldOfView  = 0.001f;  ///< 시야각을 (0, π) 안에 둔다

            /// 정규화한 축의 길이 제곱은 0(퇴화, normalize 가 0 벡터를 돌려줌)이거나 1 이다. 그 사이를 가르는 문턱.
            static constexpr float32 kDegenerateAxisLengthSquared = 0.5f;
            /// `orthogonalize` 가 1 행에 수직인 보조 축을 고를 때, 1 행의 y 가 이보다 크면 위(+Y) 대신 앞(+Z)을 쓴다(나란한 축의 외적을 피한다).
            static constexpr float32 kHelperAxisParallelLimit = 0.9f;
            /// `toSwingTwist` 에서 비틀림 성분의 노름 제곱이 이보다 작으면 축에 수직인 180° 회전으로 보고 비틀림을 없앤다.
            static constexpr float32 kTwistDegenerateNormSquared = 1e-12f;
            /// 4x4 행렬의 성분 수.
            static constexpr uint32 kMatrixElementCount = sizeof( float4x4 ) / sizeof( float32 );

            /**
             * @brief 투영 행렬이 나누는 폭(가로 · 세로 · 깊이)입니다. 0 에 가까우면 1 로 바꿔 무한대 · NaN 행렬을 막습니다. 부호는 그대로 둡니다.
             * @details 투영 함수 다섯이 폭마다 이것을 씁니다.
             */
            static float32 getNonZeroSpan( float32 span ) noexcept
            {
                return MathUtil::abs( span ) > MathUtil::kEpsilon ? span : 1.0f;
            }

            /**
             * @brief 앞 · 위 방향으로 직교 기저(오른쪽 · 위 · 앞)를 만듭니다. 뷰 행렬(`makeLookAt`)과 월드 행렬(`makeWorld`)이 같은 기저를 씁니다.
             * @details 앞이 0 이면 +Z, 위가 0 이면 +Y 로 둡니다. 앞과 위가 나란하면(바로 위나 아래를 볼 때) 외적이 0 이 되므로 다른 위 방향으로
             *          다시 잡습니다. 두 함수가 함께 씁니다 — 한쪽의 폴백만 고치면 카메라와 오브젝트가 같은 방향에서 서로 다르게 돌게 됩니다.
             */
            static void computeBasisFromForwardUp( const float3& forward, const float3& up, float3& outRight, float3& outUp, float3& outForward ) noexcept
            {
                float3 zAxis = forward.normalized();
                if ( zAxis.getLengthSquared() < MathUtil::kEpsilon )
                    zAxis = float3::Forward;

                float3 upVec = up.normalized();
                if ( upVec.getLengthSquared() < MathUtil::kEpsilon )
                    upVec = float3::Up;

                float3 xAxis = upVec.cross( zAxis ).normalized();
                if ( xAxis.getLengthSquared() < MathUtil::kEpsilon )
                {
                    const float3 altUp = MathUtil::abs( zAxis._y ) > kNearVerticalDot ? float3::Forward : float3::Up;
                    xAxis              = altUp.cross( zAxis ).normalized();
                }

                outRight   = xAxis;
                outUp      = zAxis.cross( xAxis );
                outForward = zAxis;
            }

            /** @brief 회전 행렬의 위 3x3 에서 쿼터니언을 뽑습니다. 스케일이 섞인 행렬이면 decomposeLossy() 를 쓰십시오. */
            static quaternion makeFromRotationMatrix( const float4x4& matrix )
            {
                const float32 trace = matrix._11 + matrix._22 + matrix._33;
                if ( trace > 0.f )
                {
                    const float32 root = MathUtil::sqrt( MathUtil::max( 0.0f, trace + 1.0f ) ); // 가장 큰 성분의 두 배
                    const float32 s    = root * 2.f;
                    const float32 invS = s > MathUtil::kEpsilon ? ( 1.f / s ) : 1.f;
                    return quaternion{
                        ( matrix._23 - matrix._32 ) * invS,
                        ( matrix._31 - matrix._13 ) * invS,
                        ( matrix._12 - matrix._21 ) * invS,
                        root * 0.5f };
                }
                if ( matrix._11 >= matrix._22 && matrix._11 >= matrix._33 )
                {
                    const float32 root = MathUtil::sqrt( MathUtil::max( 0.0f, 1.0f + matrix._11 - matrix._22 - matrix._33 ) );
                    const float32 s    = root * 2.f;
                    const float32 invS = s > MathUtil::kEpsilon ? ( 1.f / s ) : 1.f;
                    return quaternion{
                        root * 0.5f,
                        ( matrix._12 + matrix._21 ) * invS,
                        ( matrix._13 + matrix._31 ) * invS,
                        ( matrix._23 - matrix._32 ) * invS };
                }
                if ( matrix._22 >= matrix._33 )
                {
                    const float32 root = MathUtil::sqrt( MathUtil::max( 0.0f, 1.0f + matrix._22 - matrix._11 - matrix._33 ) );
                    const float32 s    = root * 2.f;
                    const float32 invS = s > MathUtil::kEpsilon ? ( 1.f / s ) : 1.f;
                    return quaternion{
                        ( matrix._12 + matrix._21 ) * invS,
                        root * 0.5f,
                        ( matrix._23 + matrix._32 ) * invS,
                        ( matrix._31 - matrix._13 ) * invS };
                }
                const float32 root = MathUtil::sqrt( MathUtil::max( 0.0f, 1.0f + matrix._33 - matrix._11 - matrix._22 ) );
                const float32 s    = root * 2.f;
                const float32 invS = s > MathUtil::kEpsilon ? ( 1.f / s ) : 1.f;
                return quaternion{
                    ( matrix._13 + matrix._31 ) * invS,
                    ( matrix._23 + matrix._32 ) * invS,
                    root * 0.5f,
                    ( matrix._12 - matrix._21 ) * invS };
            }
        };
    } // namespace

    const quaternion quaternion::Identity{ 0.f, 0.f, 0.f, 1.f };

    quaternion quaternion::makeFromAxisAngle( const float3& axis, float32 angle ) noexcept
    {
        const float3 normalizedAxis = axis.normalized();
        // 0 벡터 · NaN 축은 normalize 가 0 벡터로 돌려준다 — 그대로 쓰면 (0, 0, 0, cos) 라는 단위가 아닌 쿼터니언이 되어 행렬이 줄어든다.
        if ( normalizedAxis.getLengthSquared() < MatrixMathInternal::kDegenerateAxisLengthSquared )
            return Identity;
        const float3 halfAngle = normalizedAxis * MathUtil::sin( angle * 0.5f );
        return quaternion{ halfAngle._x, halfAngle._y, halfAngle._z, MathUtil::cos( angle * 0.5f ) };
    }

    quaternion quaternion::makeFromYawPitchRoll( float32 yaw, float32 pitch, float32 roll ) noexcept
    {
        const float32 halfYaw   = yaw * 0.5f;
        const float32 sinYaw    = MathUtil::sin( halfYaw );
        const float32 cosYaw    = MathUtil::cos( halfYaw );
        const float32 halfPitch = pitch * 0.5f;
        const float32 sinPitch  = MathUtil::sin( halfPitch );
        const float32 cosPitch  = MathUtil::cos( halfPitch );
        const float32 halfRoll  = roll * 0.5f;
        const float32 sinRoll   = MathUtil::sin( halfRoll );
        const float32 cosRoll   = MathUtil::cos( halfRoll );

        return quaternion{
            ( cosYaw * sinPitch * cosRoll ) + ( sinYaw * cosPitch * sinRoll ),
            ( sinYaw * cosPitch * cosRoll ) - ( cosYaw * sinPitch * sinRoll ),
            ( cosYaw * cosPitch * sinRoll ) - ( sinYaw * sinPitch * cosRoll ),
            ( cosYaw * cosPitch * cosRoll ) + ( sinYaw * sinPitch * sinRoll ) };
    }

    quaternion quaternion::makeFromYawPitchRoll( const float3& angles ) noexcept
    {
        return makeFromYawPitchRoll( angles._y, angles._x, angles._z );
    }

    quaternion quaternion::rotateTowards( const quaternion& from, const quaternion& to, float32 maxAngle ) noexcept
    {
        const float32 angle = getAngleBetween( from, to );
        if ( MathUtil::isNearlyEqual( angle, 0.f ) )
            return to;

        const float32 t = MathUtil::min( 1.f, maxAngle / angle );
        return slerp( from, to, t );
    }

    quaternion quaternion::lerp( const quaternion& from, const quaternion& to, float32 t ) noexcept
    {
        quaternion q2       = to;
        float32    dotValue = from.dot( to );
        if ( dotValue < 0.f )
            q2 = -to;

        return ( ( 1.f - t ) * from + t * q2 ).normalized();
    }

    quaternion quaternion::slerp( const quaternion& from, const quaternion& to, float32 t ) noexcept
    {
        quaternion q2       = to;
        float32    dotValue = from.dot( to );
        if ( dotValue < 0.f )
        {
            dotValue = -dotValue;
            q2       = -to;
        }

        if ( dotValue > MatrixMathInternal::kSlerpLinearDot )
            return lerp( from, q2, t );

        const float32 theta    = MathUtil::acos( MathUtil::clamp( dotValue, -1.0f, 1.0f ) );
        const float32 sinTheta = MathUtil::sin( theta );
        const float32 scale1   = MathUtil::sin( ( 1.f - t ) * theta ) / sinTheta;
        const float32 scale2   = MathUtil::sin( t * theta ) / sinTheta;

        return ( ( scale1 * from ) + ( scale2 * q2 ) ).normalized();
    }

    quaternion quaternion::concatenate( const quaternion& q1, const quaternion& q2 ) noexcept
    {
        return q2 * q1;
    }

    quaternion quaternion::fromToRotation( const float3& from, const float3& to ) noexcept
    {
        const float3  f = from.normalized();
        const float3  t = to.normalized();
        const float32 d = f.dot( t );

        if ( d <= -1.f + MathUtil::kEpsilon )
        {
            float3 axis = float3::Right.cross( f );
            if ( axis.getLengthSquared() < MathUtil::kEpsilon )
                axis = float3::Up.cross( f );
            return makeFromAxisAngle( axis, MathUtil::kPi );
        }

        const float3 c = f.cross( t );
        return quaternion{ c._x, c._y, c._z, 1.f + d }.normalized();
    }

    quaternion quaternion::lookRotation( const float3& direction, const float3& up ) noexcept
    {
        // 기저는 뷰 · 월드 행렬과 같은 함수로 만든다(방향이 0 이면 +Z 라 단위 회전이다).
        float3 r{};
        float3 u{};
        float3 f{};
        MatrixMathInternal::computeBasisFromForwardUp( direction, up, r, u, f );
        const float4x4 m{ r._x, r._y, r._z, 0.f, u._x, u._y, u._z, 0.f, f._x, f._y, f._z, 0.f, 0.f, 0.f, 0.f, 1.f };
        return MatrixMathInternal::makeFromRotationMatrix( m );
    }

    float32 quaternion::getAngleBetween( const quaternion& lhs, const quaternion& rhs ) noexcept
    {
        const float32 dotValue = MathUtil::abs( lhs.dot( rhs ) );
        return ( dotValue > 1.f ) ? 0.f : MathUtil::acos( MathUtil::clamp( dotValue, -1.0f, 1.0f ) ) * 2.f;
    }

    float32 quaternion::norm() const noexcept
    {
        return MathUtil::sqrt( normSquared() );
    }

    float32 quaternion::normSquared() const noexcept
    {
        return ( _x * _x ) + ( _y * _y ) + ( _z * _z ) + ( _w * _w );
    }

    quaternion quaternion::normalized() const noexcept
    {
        const float32 invNorm = MathUtil::invSqrt( normSquared() );
        if ( invNorm > 0.f )
            return ( *this ) * invNorm;
        return Identity;
    }

    quaternion quaternion::conjugate() const noexcept
    {
        return quaternion{ -_x, -_y, -_z, _w };
    }

    quaternion quaternion::inverse() const noexcept
    {
        const float32 nSq = normSquared();
        if ( nSq > MathUtil::kEpsilon )
            return conjugate() / nSq;
        return Identity;
    }

    void quaternion::toSwingTwist( const float3& twistAxis, quaternion& outSwing, quaternion& outTwist ) const noexcept
    {
        const float3     vectorPart{ _x, _y, _z };
        const float3     projected = twistAxis * vectorPart.dot( twistAxis );
        const quaternion twist{ projected._x, projected._y, projected._z, _w };
        if ( twist.normSquared() < MatrixMathInternal::kTwistDegenerateNormSquared )
        {
            // 축에 수직인 180° 회전이다. 비틀림이 없다.
            outTwist = Identity;
            outSwing = *this;
            return;
        }
        outTwist = twist.normalized();
        outSwing = ( *this * outTwist.inverse() ).normalized();
    }

    float32 quaternion::getTwistAngle( const float3& twistAxis ) const noexcept
    {
        // 같은 회전인 −q 를 골라 w ≥ 0 으로 두면 각이 −π ~ π 안에 든다.
        const quaternion positive = _w < 0.0f ? -*this : *this;
        const float3     vectorPart{ positive._x, positive._y, positive._z };
        return 2.0f * MathUtil::atan2( vectorPart.dot( twistAxis ), positive._w );
    }

    float32 quaternion::dot( const quaternion& other ) const noexcept
    {
        return ( _x * other._x ) + ( _y * other._y ) + ( _z * other._z ) + ( _w * other._w );
    }

    bool quaternion::isFinite() const noexcept
    {
        return MathUtil::isFinite( _x ) && MathUtil::isFinite( _y ) && MathUtil::isFinite( _z ) && MathUtil::isFinite( _w );
    }

    bool quaternion::isNormalized( float32 tolerance ) const noexcept
    {
        return MathUtil::abs( 1.0f - normSquared() ) < tolerance;
    }

    void quaternion::toAxisAngle( float3& outAxis, float32& outAngle ) const noexcept
    {
        outAngle                 = 2.0f * MathUtil::acos( _w );
        const float32 sinSquared = MathUtil::max( 1.0f - _w * _w, 0.0f );
        if ( sinSquared < MathUtil::kEpsilon )
        {
            outAxis = float3{ 1.0f, 0.0f, 0.0f };
            return;
        }
        const float32 invSin = 1.0f / MathUtil::sqrt( sinSquared );
        outAxis              = float3{ _x * invSin, _y * invSin, _z * invSin };
    }

    void quaternion::enforceShortestArcWith( const quaternion& other ) noexcept
    {
        if ( dot( other ) < 0.0f )
            *this = -*this;
    }

    float3 quaternion::getEulerAngles() const noexcept
    {
        const float32 sinp = 2.f * ( _w * _x - _y * _z );
        // 짐벌 잠금(피치 ±90°): 요와 롤이 한 축이 되어 평소 식의 두 atan2 가 (0, 0) 근처 잡음을 받는다 — 롤을 0 으로 두고 합친 회전을 요로 낸다(감사 C-1,
        // 언리얼 FQuat::Rotator 의 특이점 처리). 이 꼴(요 → 피치 → 롤)에서는 두 극 모두 요 = 2·atan2( y, w ) 다. 문턱은 float 의 sin 해상도다.
        constexpr float32 kGimbalLockThreshold = 1.0f - MathUtil::kEpsilon;
        if ( MathUtil::abs( sinp ) >= kGimbalLockThreshold )
            return float3{ ( sinp >= 0.f ) ? MathUtil::kHalfPi : -MathUtil::kHalfPi, 2.f * MathUtil::atan2( _y, _w ), 0.f };
        const float32 pitch = MathUtil::asin( sinp );

        const float32 siny_cosp = 2.f * ( _w * _y + _z * _x );
        const float32 cosy_cosp = 1.f - 2.f * ( _x * _x + _y * _y );
        const float32 yaw       = MathUtil::atan2( siny_cosp, cosy_cosp );

        const float32 sinr_cosp = 2.f * ( _w * _z + _x * _y );
        const float32 cosr_cosp = 1.f - 2.f * ( _x * _x + _z * _z );
        const float32 roll      = MathUtil::atan2( sinr_cosp, cosr_cosp );

        return float3{ pitch, yaw, roll };
    }

    float4x4 quaternion::toMatrix() const noexcept
    {
        return float4x4::makeFromQuaternion( *this );
    }

    float3 quaternion::rotateVector( const float3& v ) const noexcept
    {
        const float3 axis{ _x, _y, _z };
        const float3 inner = axis.cross( v ) + v * _w;
        return v + axis.cross( inner ) * 2.0f;
    }

    float3 quaternion::getRightVector() const noexcept
    {
        return rotateVector( float3::Right );
    }

    float3 quaternion::getUpVector() const noexcept
    {
        return rotateVector( float3::Up );
    }

    float3 quaternion::getForwardVector() const noexcept
    {
        return rotateVector( float3::Forward );
    }

    bool quaternion::operator==( const quaternion& other ) const noexcept
    {
        return MathUtil::isNearlyEqual( _x, other._x ) && MathUtil::isNearlyEqual( _y, other._y ) && MathUtil::isNearlyEqual( _z, other._z ) && MathUtil::isNearlyEqual( _w, other._w );
    }

    bool quaternion::operator!=( const quaternion& other ) const noexcept
    {
        return ( *this == other ) == false;
    }

    quaternion& quaternion::operator+=( const quaternion& other ) noexcept
    {
        _x += other._x;
        _y += other._y;
        _z += other._z;
        _w += other._w;
        return *this;
    }

    quaternion& quaternion::operator-=( const quaternion& other ) noexcept
    {
        _x -= other._x;
        _y -= other._y;
        _z -= other._z;
        _w -= other._w;
        return *this;
    }

    quaternion& quaternion::operator*=( const quaternion& other ) noexcept
    {
        ( *this ) = ( *this ) * other;
        return *this;
    }

    quaternion& quaternion::operator*=( float32 scale ) noexcept
    {
        _x *= scale;
        _y *= scale;
        _z *= scale;
        _w *= scale;
        return *this;
    }

    quaternion& quaternion::operator/=( float32 scale ) noexcept
    {
        const float32 inv = 1.f / scale;
        _x *= inv;
        _y *= inv;
        _z *= inv;
        _w *= inv;
        return *this;
    }

    quaternion quaternion::operator-() const noexcept
    {
        return quaternion{ -_x, -_y, -_z, -_w };
    }

    quaternion operator*( const quaternion& lhs, const quaternion& rhs ) noexcept
    {
        return quaternion{
            ( lhs._w * rhs._x ) + ( lhs._x * rhs._w ) + ( lhs._y * rhs._z ) - ( lhs._z * rhs._y ),
            ( lhs._w * rhs._y ) - ( lhs._x * rhs._z ) + ( lhs._y * rhs._w ) + ( lhs._z * rhs._x ),
            ( lhs._w * rhs._z ) + ( lhs._x * rhs._y ) - ( lhs._y * rhs._x ) + ( lhs._z * rhs._w ),
            ( lhs._w * rhs._w ) - ( lhs._x * rhs._x ) - ( lhs._y * rhs._y ) - ( lhs._z * rhs._z ) };
    }

    const float4x4 float4x4::Identity{
        float4{1.f, 0.f, 0.f, 0.f},
        float4{0.f, 1.f, 0.f, 0.f},
        float4{0.f, 0.f, 1.f, 0.f},
        float4{0.f, 0.f, 0.f, 1.f},
    };

    float4x4::float4x4( const float32* pArray ) noexcept
        : float4x4{}
    {
        // 기본 생성(항등 행렬)에 위임해 두고, 배열이 있으면 덮어쓴다. nullptr 이면 항등 행렬로 남는다.
        if ( pArray == nullptr )
            return;
        float32* const pElement = data(); // 행 우선 16 칸 — Math(층 1)는 Memory(층 2)를 보지 않는다(Config/Build/Layers/CoreLayers.toml)
        for ( uint32 index = 0; index < MatrixMathInternal::kMatrixElementCount; ++index )
        {
            pElement[index] = pArray[index];
        }
    }

    float4x4 float4x4::makeTranslation( const float3& position ) noexcept
    {
        return makeTranslation( position._x, position._y, position._z );
    }

    float4x4 float4x4::makeTranslation( float32 x, float32 y, float32 z ) noexcept
    {
        return float4x4{ 1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, x, y, z, 1.f };
    }

    float4x4 float4x4::makeScale( const float3& scales ) noexcept
    {
        return makeScale( scales._x, scales._y, scales._z );
    }

    float4x4 float4x4::makeScale( float32 x, float32 y, float32 z ) noexcept
    {
        return float4x4{ x, 0.f, 0.f, 0.f, 0.f, y, 0.f, 0.f, 0.f, 0.f, z, 0.f, 0.f, 0.f, 0.f, 1.f };
    }

    float4x4 float4x4::makeScale( float32 scale ) noexcept
    {
        return makeScale( scale, scale, scale );
    }

    float4x4 float4x4::makeRotationX( float32 radians ) noexcept
    {
        const float32 s = MathUtil::sin( radians );
        const float32 c = MathUtil::cos( radians );
        return float4x4{ 1.f, 0.f, 0.f, 0.f, 0.f, c, s, 0.f, 0.f, -s, c, 0.f, 0.f, 0.f, 0.f, 1.f };
    }

    float4x4 float4x4::makeRotationY( float32 radians ) noexcept
    {
        const float32 s = MathUtil::sin( radians );
        const float32 c = MathUtil::cos( radians );
        return float4x4{ c, 0.f, -s, 0.f, 0.f, 1.f, 0.f, 0.f, s, 0.f, c, 0.f, 0.f, 0.f, 0.f, 1.f };
    }

    float4x4 float4x4::makeRotationZ( float32 radians ) noexcept
    {
        const float32 s = MathUtil::sin( radians );
        const float32 c = MathUtil::cos( radians );
        return float4x4{ c, s, 0.f, 0.f, -s, c, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f };
    }

    float4x4 float4x4::makeFromAxisAngle( const float3& axis, float32 angle ) noexcept
    {
        const quaternion q = quaternion::makeFromAxisAngle( axis, angle );
        return makeFromQuaternion( q );
    }

    float4x4 float4x4::makePerspectiveFieldOfView( float32 fov, float32 aspectRatio, float32 nearPlane, float32 farPlane ) noexcept
    {
        const float32 safeFOV    = MathUtil::clamp( fov, MatrixMathInternal::kMinFieldOfView, MathUtil::kPi - MatrixMathInternal::kMinFieldOfView );
        const float32 safeAspect = aspectRatio > MathUtil::kEpsilon ? aspectRatio : 1.0f;
        const float32 safeSpan   = MatrixMathInternal::getNonZeroSpan( farPlane - nearPlane );

        const float32 yScale = 1.0f / MathUtil::tan( safeFOV * 0.5f );
        const float32 xScale = yScale / safeAspect;
        return float4x4{ xScale, 0.f, 0.f, 0.f, 0.f, yScale, 0.f, 0.f, 0.f, 0.f, farPlane / safeSpan, 1.f, 0.f, 0.f, -nearPlane * farPlane / safeSpan, 0.f };
    }

    float4x4 float4x4::makePerspective( float32 width, float32 height, float32 nearPlane, float32 farPlane ) noexcept
    {
        const float32 safeW    = MatrixMathInternal::getNonZeroSpan( width );
        const float32 safeH    = MatrixMathInternal::getNonZeroSpan( height );
        const float32 safeSpan = MatrixMathInternal::getNonZeroSpan( farPlane - nearPlane );
        return float4x4{ 2.f * nearPlane / safeW, 0.f, 0.f, 0.f, 0.f, 2.f * nearPlane / safeH, 0.f, 0.f, 0.f, 0.f, farPlane / safeSpan, 1.f, 0.f, 0.f, -nearPlane * farPlane / safeSpan, 0.f };
    }

    float4x4 float4x4::makePerspectiveOffCenter( float32 left, float32 right, float32 bottom, float32 top, float32 nearPlane, float32 farPlane ) noexcept
    {
        const float32 safeX    = MatrixMathInternal::getNonZeroSpan( right - left );
        const float32 safeY    = MatrixMathInternal::getNonZeroSpan( top - bottom );
        const float32 safeSpan = MatrixMathInternal::getNonZeroSpan( farPlane - nearPlane );
        return float4x4{ 2.f * nearPlane / safeX, 0.f, 0.f, 0.f, 0.f, 2.f * nearPlane / safeY, 0.f, 0.f, ( left + right ) / ( -safeX ), ( top + bottom ) / ( -safeY ), farPlane / safeSpan, 1.f, 0.f, 0.f, -nearPlane * farPlane / safeSpan, 0.f };
    }

    float4x4 float4x4::makeOrthographic( float32 width, float32 height, float32 nearPlane, float32 farPlane ) noexcept
    {
        const float32 safeW    = MatrixMathInternal::getNonZeroSpan( width );
        const float32 safeH    = MatrixMathInternal::getNonZeroSpan( height );
        const float32 safeSpan = MatrixMathInternal::getNonZeroSpan( farPlane - nearPlane );
        return float4x4{ 2.f / safeW, 0.f, 0.f, 0.f, 0.f, 2.f / safeH, 0.f, 0.f, 0.f, 0.f, 1.f / safeSpan, 0.f, 0.f, 0.f, -nearPlane / safeSpan, 1.f };
    }

    float4x4 float4x4::makeOrthographicOffCenter( float32 left, float32 right, float32 bottom, float32 top, float32 nearPlane, float32 farPlane ) noexcept
    {
        const float32 safeX    = MatrixMathInternal::getNonZeroSpan( right - left );
        const float32 safeY    = MatrixMathInternal::getNonZeroSpan( top - bottom );
        const float32 safeSpan = MatrixMathInternal::getNonZeroSpan( farPlane - nearPlane );
        return float4x4{ 2.f / safeX, 0.f, 0.f, 0.f, 0.f, 2.f / safeY, 0.f, 0.f, 0.f, 0.f, 1.f / safeSpan, 0.f, ( left + right ) / ( -safeX ), ( top + bottom ) / ( -safeY ), -nearPlane / safeSpan, 1.f };
    }

    float4x4 float4x4::makeLookAt( const float3& position, const float3& target, const float3& up ) noexcept
    {
        float3 xAxis{};
        float3 yAxis{};
        float3 zAxis{};
        MatrixMathInternal::computeBasisFromForwardUp( target - position, up, xAxis, yAxis, zAxis );

        return float4x4{ xAxis._x, yAxis._x, zAxis._x, 0.f, xAxis._y, yAxis._y, zAxis._y, 0.f, xAxis._z, yAxis._z, zAxis._z, 0.f, -xAxis.dot( position ), -yAxis.dot( position ), -zAxis.dot( position ), 1.f };
    }

    float4x4 float4x4::makeWorld( const float3& position, const float3& forward, const float3& up ) noexcept
    {
        float3 xAxis{};
        float3 yAxis{};
        float3 zAxis{};
        MatrixMathInternal::computeBasisFromForwardUp( forward, up, xAxis, yAxis, zAxis );

        return float4x4{ xAxis._x, xAxis._y, xAxis._z, 0.f, yAxis._x, yAxis._y, yAxis._z, 0.f, zAxis._x, zAxis._y, zAxis._z, 0.f, position._x, position._y, position._z, 1.f };
    }

    float4x4 float4x4::makeFromQuaternion( const quaternion& q ) noexcept
    {
        const float32 xx = q._x * q._x;
        const float32 yy = q._y * q._y;
        const float32 zz = q._z * q._z;
        const float32 xy = q._x * q._y;
        const float32 xz = q._x * q._z;
        const float32 yz = q._y * q._z;
        const float32 wx = q._w * q._x;
        const float32 wy = q._w * q._y;
        const float32 wz = q._w * q._z;

        return float4x4{ 1.f - 2.f * ( yy + zz ), 2.f * ( xy + wz ), 2.f * ( xz - wy ), 0.f, 2.f * ( xy - wz ), 1.f - 2.f * ( xx + zz ), 2.f * ( yz + wx ), 0.f, 2.f * ( xz + wy ), 2.f * ( yz - wx ), 1.f - 2.f * ( xx + yy ), 0.f, 0.f, 0.f, 0.f, 1.f };
    }

    float4x4 float4x4::makeFromYawPitchRoll( float32 yaw, float32 pitch, float32 roll ) noexcept
    {
        const quaternion q = quaternion::makeFromYawPitchRoll( yaw, pitch, roll );
        return makeFromQuaternion( q );
    }

    float4x4 float4x4::makeFromYawPitchRoll( const float3& angles ) noexcept
    {
        return makeFromQuaternion( quaternion::makeFromYawPitchRoll( angles ) ); // 칸 순서(x 피치 · y 요 · z 롤)를 푸는 곳은 쿼터니언 판 하나다
    }

    float4x4 float4x4::makeTrs( const float3& position, const quaternion& rotation, const float3& scale ) noexcept
    {
        // 회전만 행렬로 만든 뒤 각 행에 스케일을 곱하고 마지막 행에 위치를 놓는다.
        // S * R * T 를 곱해서 구한 것과 같은 값이다(헤더 설명 참고).
        const float4x4 rotationMatrix = makeFromQuaternion( rotation );
        return float4x4{ rotationMatrix._11 * scale._x, rotationMatrix._12 * scale._x, rotationMatrix._13 * scale._x, 0.f,
                         rotationMatrix._21 * scale._y, rotationMatrix._22 * scale._y, rotationMatrix._23 * scale._y, 0.f,
                         rotationMatrix._31 * scale._z, rotationMatrix._32 * scale._z, rotationMatrix._33 * scale._z, 0.f,
                         position._x, position._y, position._z, 1.f };
    }

    float4x4 float4x4::makeTrs( const float3& position, const float3& rotation, const float3& scale ) noexcept
    {
        // 회전이 없으면 회전 행렬은 단위 행렬이다. 삼각 함수 여섯 번과 쿼터니언 -> 행렬 변환을 건너뛰고 대각선에 스케일만 놓는다.
        // 움직이는 컴포넌트가 월드 행렬을 다시 만들 때마다 지나는 경로이고, 회전 없는 물체(격자 배치 · 파티클 · 떠다니는 소품)가 흔하다.
        // 결과는 아래 경로와 같다. 단위 쿼터니언의 행렬은 대각선이 1, 나머지가 0 이기 때문이다(음수 스케일이면 0 의 부호만 +0 으로 다를 수 있다).
        // 합성 한 번이 약 3 배 빨라진다(~24 -> ~9 ns). 회전이 있는 경우는 비교 세 번만큼(~2 ns) 늘어난다.
        const bool bNoRotation = rotation._x == 0.f && rotation._y == 0.f && rotation._z == 0.f;
        if ( bNoRotation )
            return float4x4{ scale._x, 0.f, 0.f, 0.f, 0.f, scale._y, 0.f, 0.f, 0.f, 0.f, scale._z, 0.f, position._x, position._y, position._z, 1.f };
        return makeTrs( position, quaternion::makeFromYawPitchRoll( rotation ), scale );
    }

    float4x4 float4x4::lerp( const float4x4& from, const float4x4& to, float32 t ) noexcept
    {
        return float4x4{ MathUtil::lerp( from._11, to._11, t ), MathUtil::lerp( from._12, to._12, t ), MathUtil::lerp( from._13, to._13, t ), MathUtil::lerp( from._14, to._14, t ), MathUtil::lerp( from._21, to._21, t ), MathUtil::lerp( from._22, to._22, t ), MathUtil::lerp( from._23, to._23, t ), MathUtil::lerp( from._24, to._24, t ), MathUtil::lerp( from._31, to._31, t ), MathUtil::lerp( from._32, to._32, t ), MathUtil::lerp( from._33, to._33, t ), MathUtil::lerp( from._34, to._34, t ), MathUtil::lerp( from._41, to._41, t ), MathUtil::lerp( from._42, to._42, t ), MathUtil::lerp( from._43, to._43, t ), MathUtil::lerp( from._44, to._44, t ) };
    }

    float4x4 float4x4::transform( const float4x4& matrix, const quaternion& rotation ) noexcept
    {
        return matrix * makeFromQuaternion( rotation );
    }

    bool float4x4::decomposeLossy( float3& outScale, quaternion& outRotation, float3& outTranslation ) const noexcept
    {
        outTranslation = getTranslation();
        outScale       = getAxisLengths();

        const bool bDegenerateScale = MathUtil::isNearlyEqual( outScale._x, 0.f ) || MathUtil::isNearlyEqual( outScale._y, 0.f ) || MathUtil::isNearlyEqual( outScale._z, 0.f );
        if ( bDegenerateScale )
        {
            outRotation = quaternion::Identity;
            return false;
        }

        // 거울 변환(3x3 행렬식이 음수)은 축 길이만으로는 알 수 없다. 길이는 늘 양수라서, 반사가 섞인 행렬을 회전으로 보고 쿼터니언으로
        // 바꾸면 쓰레기 회전이 나온다(거울 본 포즈를 블렌드할 때). X 스케일에 부호를 싣는다(DirectXMath · 언리얼과 같은 선택).
        const float32 det3x3 = _11 * ( _22 * _33 - _23 * _32 ) - _12 * ( _21 * _33 - _23 * _31 ) + _13 * ( _21 * _32 - _22 * _31 );
        if ( det3x3 < 0.f )
            outScale._x = -outScale._x;

        float4x4 rotMat = *this;
        rotMat._11 /= outScale._x;
        rotMat._12 /= outScale._x;
        rotMat._13 /= outScale._x;
        rotMat._21 /= outScale._y;
        rotMat._22 /= outScale._y;
        rotMat._23 /= outScale._y;
        rotMat._31 /= outScale._z;
        rotMat._32 /= outScale._z;
        rotMat._33 /= outScale._z;
        rotMat._41 = 0.f;
        rotMat._42 = 0.f;
        rotMat._43 = 0.f;
        rotMat._44 = 1.f;

        outRotation = MatrixMathInternal::makeFromRotationMatrix( rotMat );
        return true;
    }

    float3 float4x4::getAxisLengths() const noexcept
    {
        const float3 r{ _11, _12, _13 };
        const float3 u{ _21, _22, _23 };
        const float3 f{ _31, _32, _33 };
        return float3{ r.getLength(), u.getLength(), f.getLength() };
    }

    float32 float4x4::getMaximumAxisLength() const noexcept
    {
        const float32 lengthSqX = _11 * _11 + _12 * _12 + _13 * _13;
        const float32 lengthSqY = _21 * _21 + _22 * _22 + _23 * _23;
        const float32 lengthSqZ = _31 * _31 + _32 * _32 + _33 * _33;
        return MathUtil::sqrt( MathUtil::max( lengthSqX, MathUtil::max( lengthSqY, lengthSqZ ) ) );
    }

    quaternion float4x4::getRotationLossy() const noexcept
    {
        float3     scale{};
        quaternion rot{};
        float3     trans{};
        decomposeLossy( scale, rot, trans );
        return rot;
    }

    float3 float4x4::getTranslation() const noexcept
    {
        return float3{ _41, _42, _43 };
    }

    void float4x4::setScale( const float3& scale ) noexcept
    {
        const float3 currentScale = getAxisLengths();
        if ( currentScale._x > MathUtil::kEpsilon )
        {
            const float32 inv = scale._x / currentScale._x;
            _11 *= inv;
            _12 *= inv;
            _13 *= inv;
        }
        else
        {
            _11 = scale._x;
            _12 = 0.f;
            _13 = 0.f;
        }

        if ( currentScale._y > MathUtil::kEpsilon )
        {
            const float32 inv = scale._y / currentScale._y;
            _21 *= inv;
            _22 *= inv;
            _23 *= inv;
        }
        else
        {
            _21 = 0.f;
            _22 = scale._y;
            _23 = 0.f;
        }

        if ( currentScale._z > MathUtil::kEpsilon )
        {
            const float32 inv = scale._z / currentScale._z;
            _31 *= inv;
            _32 *= inv;
            _33 *= inv;
        }
        else
        {
            _31 = 0.f;
            _32 = 0.f;
            _33 = scale._z;
        }
    }

    void float4x4::setRotation( const quaternion& rotation ) noexcept
    {
        const float3   currentScale = getAxisLengths();
        const float3   currentTrans = getTranslation();
        const float4x4 rotMat       = makeFromQuaternion( rotation );

        _11 = rotMat._11 * currentScale._x;
        _12 = rotMat._12 * currentScale._x;
        _13 = rotMat._13 * currentScale._x;
        _21 = rotMat._21 * currentScale._y;
        _22 = rotMat._22 * currentScale._y;
        _23 = rotMat._23 * currentScale._y;
        _31 = rotMat._31 * currentScale._z;
        _32 = rotMat._32 * currentScale._z;
        _33 = rotMat._33 * currentScale._z;
        _41 = currentTrans._x;
        _42 = currentTrans._y;
        _43 = currentTrans._z;
    }

    void float4x4::setTranslation( const float3& translation ) noexcept
    {
        _41 = translation._x;
        _42 = translation._y;
        _43 = translation._z;
    }

    bool float4x4::isFinite() const noexcept
    {
        const float32* pValue = data();
        for ( uint32 index = 0; index < MatrixMathInternal::kMatrixElementCount; ++index )
        {
            if ( MathUtil::isFinite( pValue[index] ) == false )
                return false;
        }
        return true;
    }

    float4x4 float4x4::orthogonalize() const noexcept
    {
        const float3 row1{ _11, _12, _13 };
        const float3 row2{ _21, _22, _23 };
        const float3 row3{ _31, _32, _33 };

        const float3 xAxis = row1.normalizedOr( float3::Right, MathUtil::kEpsilon );
        float3       yAxis = ( row2 - xAxis * xAxis.dot( row2 ) ).normalizedOr( float3::Zero, MathUtil::kEpsilon );
        if ( yAxis.getLengthSquared() < MatrixMathInternal::kDegenerateAxisLengthSquared ) // 2 행이 0 이거나 1 행과 나란하다 — 1 행에 수직인 축을 고른다
        {
            const float3 helper = MathUtil::abs( xAxis._y ) < MatrixMathInternal::kHelperAxisParallelLimit ? float3::Up : float3::Forward;
            yAxis               = ( helper - xAxis * xAxis.dot( helper ) ).normalized();
        }
        float3 zAxis = xAxis.cross( yAxis );
        if ( zAxis.dot( row3 ) < 0.0f )
            zAxis = -zAxis;

        float4x4 result = *this;
        result._11      = xAxis._x;
        result._12      = xAxis._y;
        result._13      = xAxis._z;
        result._21      = yAxis._x;
        result._22      = yAxis._y;
        result._23      = yAxis._z;
        result._31      = zAxis._x;
        result._32      = zAxis._y;
        result._33      = zAxis._z;
        return result;
    }

    float32 float4x4::determinant() const noexcept
    {
        return _11 * ( _22 * ( _33 * _44 - _34 * _43 ) - _23 * ( _32 * _44 - _34 * _42 ) + _24 * ( _32 * _43 - _33 * _42 ) ) - _12 * ( _21 * ( _33 * _44 - _34 * _43 ) - _23 * ( _31 * _44 - _34 * _41 ) + _24 * ( _31 * _43 - _33 * _41 ) ) + _13 * ( _21 * ( _32 * _44 - _34 * _42 ) - _22 * ( _31 * _44 - _34 * _41 ) + _24 * ( _31 * _42 - _32 * _41 ) ) - _14 * ( _21 * ( _32 * _43 - _33 * _42 ) - _22 * ( _31 * _43 - _33 * _41 ) + _23 * ( _31 * _42 - _32 * _41 ) );
    }

    float4x4 float4x4::transpose() const noexcept
    {
        return float4x4{ _11, _21, _31, _41, _12, _22, _32, _42, _13, _23, _33, _43, _14, _24, _34, _44 };
    }

    float4x4 float4x4::inverse() const noexcept
    {
        // 뒤집을 수 없으면 항등 행렬이다(언리얼 FMatrix::Inverse 와 같은 규칙: 행렬식이 정확히 0 이거나 수가 아닐 때).
        // 주의: |det| < 1e-7 같은 절대 임계값을 쓰면 균일 스케일 0.004 이하의 부모(det 6.4e-8)나 높이 200 인 직교 카메라의
        // 뷰-투영(det 5.6e-8)처럼 멀쩡히 뒤집히는 행렬이 항등 행렬이 된다 — 자식이 재부모화 · 드래그 때 튀고, 마우스 피킹이 틀린다.
        // 행렬식은 스케일의 세제곱으로 줄어서 "작다" 는 기준을 절대값으로 정할 수 없다.
        const float32 det = determinant();
        if ( det == 0.0f || MathUtil::isFinite( det ) == false )
            return Identity;

        const float32 invDet = 1.0f / det;
        if ( MathUtil::isFinite( invDet ) == false )
            return Identity;
        float4x4 result{};

        result._11 = ( _22 * ( _33 * _44 - _34 * _43 ) - _23 * ( _32 * _44 - _34 * _42 ) + _24 * ( _32 * _43 - _33 * _42 ) ) * invDet;
        result._12 = -( _12 * ( _33 * _44 - _34 * _43 ) - _13 * ( _32 * _44 - _34 * _42 ) + _14 * ( _32 * _43 - _33 * _42 ) ) * invDet;
        result._13 = ( _12 * ( _23 * _44 - _24 * _43 ) - _13 * ( _22 * _44 - _24 * _42 ) + _14 * ( _22 * _43 - _23 * _42 ) ) * invDet;
        result._14 = -( _12 * ( _23 * _34 - _24 * _33 ) - _13 * ( _22 * _34 - _24 * _32 ) + _14 * ( _22 * _33 - _23 * _32 ) ) * invDet;

        result._21 = -( _21 * ( _33 * _44 - _34 * _43 ) - _23 * ( _31 * _44 - _34 * _41 ) + _24 * ( _31 * _43 - _33 * _41 ) ) * invDet;
        result._22 = ( _11 * ( _33 * _44 - _34 * _43 ) - _13 * ( _31 * _44 - _34 * _41 ) + _14 * ( _31 * _43 - _33 * _41 ) ) * invDet;
        result._23 = -( _11 * ( _23 * _44 - _24 * _43 ) - _13 * ( _21 * _44 - _24 * _41 ) + _14 * ( _21 * _43 - _23 * _41 ) ) * invDet;
        result._24 = ( _11 * ( _23 * _34 - _24 * _33 ) - _13 * ( _21 * _34 - _24 * _31 ) + _14 * ( _21 * _33 - _23 * _31 ) ) * invDet;

        result._31 = ( _21 * ( _32 * _44 - _34 * _42 ) - _22 * ( _31 * _44 - _34 * _41 ) + _24 * ( _31 * _42 - _32 * _41 ) ) * invDet;
        result._32 = -( _11 * ( _32 * _44 - _34 * _42 ) - _12 * ( _31 * _44 - _34 * _41 ) + _14 * ( _31 * _42 - _32 * _41 ) ) * invDet;
        result._33 = ( _11 * ( _22 * _44 - _24 * _42 ) - _12 * ( _21 * _44 - _24 * _41 ) + _14 * ( _21 * _42 - _22 * _41 ) ) * invDet;
        result._34 = -( _11 * ( _22 * _34 - _24 * _32 ) - _12 * ( _21 * _34 - _24 * _31 ) + _14 * ( _21 * _32 - _22 * _31 ) ) * invDet;

        result._41 = -( _21 * ( _32 * _43 - _33 * _42 ) - _22 * ( _31 * _43 - _33 * _41 ) + _23 * ( _31 * _42 - _32 * _41 ) ) * invDet;
        result._42 = ( _11 * ( _32 * _43 - _33 * _42 ) - _12 * ( _31 * _43 - _33 * _41 ) + _13 * ( _31 * _42 - _32 * _41 ) ) * invDet;
        result._43 = -( _11 * ( _22 * _43 - _23 * _42 ) - _12 * ( _21 * _43 - _23 * _41 ) + _13 * ( _21 * _42 - _22 * _41 ) ) * invDet;
        result._44 = ( _11 * ( _22 * _33 - _23 * _32 ) - _12 * ( _21 * _33 - _23 * _31 ) + _13 * ( _21 * _32 - _22 * _31 ) ) * invDet;

        return result;
    }

    float4x4 float4x4::inverseAffine() const noexcept
    {
        // 행 벡터 규약: M = [A 0; t 1] 의 역은 [A^-1 0; -t * A^-1 1]. 여인수 c 는 행 · 열 번호(1 부터) 순서다.
        const float32 c11 = _22 * _33 - _23 * _32;
        const float32 c12 = _23 * _31 - _21 * _33;
        const float32 c13 = _21 * _32 - _22 * _31;
        const float32 det = _11 * c11 + _12 * c12 + _13 * c13;
        if ( det == 0.0f || MathUtil::isFinite( det ) == false )
            return Identity;
        const float32 invDet = 1.0f / det;
        if ( MathUtil::isFinite( invDet ) == false )
            return Identity;

        const float32 i11 = c11 * invDet;
        const float32 i21 = c12 * invDet;
        const float32 i31 = c13 * invDet;
        const float32 i12 = ( _13 * _32 - _12 * _33 ) * invDet;
        const float32 i22 = ( _11 * _33 - _13 * _31 ) * invDet;
        const float32 i32 = ( _12 * _31 - _11 * _32 ) * invDet;
        const float32 i13 = ( _12 * _23 - _13 * _22 ) * invDet;
        const float32 i23 = ( _13 * _21 - _11 * _23 ) * invDet;
        const float32 i33 = ( _11 * _22 - _12 * _21 ) * invDet;
        return float4x4{ i11, i12, i13, 0.f,
                         i21, i22, i23, 0.f,
                         i31, i32, i33, 0.f,
                         -( _41 * i11 + _42 * i21 + _43 * i31 ), -( _41 * i12 + _42 * i22 + _43 * i32 ), -( _41 * i13 + _42 * i23 + _43 * i33 ), 1.f };
    }

    bool float4x4::operator==( const float4x4& other ) const noexcept
    {
        return ( MathUtil::isNearlyEqual( _11, other._11 ) && MathUtil::isNearlyEqual( _12, other._12 ) && MathUtil::isNearlyEqual( _13, other._13 ) && MathUtil::isNearlyEqual( _14, other._14 ) ) && ( MathUtil::isNearlyEqual( _21, other._21 ) && MathUtil::isNearlyEqual( _22, other._22 ) && MathUtil::isNearlyEqual( _23, other._23 ) && MathUtil::isNearlyEqual( _24, other._24 ) ) && ( MathUtil::isNearlyEqual( _31, other._31 ) && MathUtil::isNearlyEqual( _32, other._32 ) && MathUtil::isNearlyEqual( _33, other._33 ) && MathUtil::isNearlyEqual( _34, other._34 ) ) && ( MathUtil::isNearlyEqual( _41, other._41 ) && MathUtil::isNearlyEqual( _42, other._42 ) && MathUtil::isNearlyEqual( _43, other._43 ) && MathUtil::isNearlyEqual( _44, other._44 ) );
    }

    bool float4x4::operator!=( const float4x4& other ) const noexcept
    {
        return ( *this == other ) == false;
    }

    float4x4& float4x4::operator+=( const float4x4& other ) noexcept
    {
        _11 += other._11;
        _12 += other._12;
        _13 += other._13;
        _14 += other._14;
        _21 += other._21;
        _22 += other._22;
        _23 += other._23;
        _24 += other._24;
        _31 += other._31;
        _32 += other._32;
        _33 += other._33;
        _34 += other._34;
        _41 += other._41;
        _42 += other._42;
        _43 += other._43;
        _44 += other._44;
        return *this;
    }

    float4x4& float4x4::operator-=( const float4x4& other ) noexcept
    {
        _11 -= other._11;
        _12 -= other._12;
        _13 -= other._13;
        _14 -= other._14;
        _21 -= other._21;
        _22 -= other._22;
        _23 -= other._23;
        _24 -= other._24;
        _31 -= other._31;
        _32 -= other._32;
        _33 -= other._33;
        _34 -= other._34;
        _41 -= other._41;
        _42 -= other._42;
        _43 -= other._43;
        _44 -= other._44;
        return *this;
    }

    float4x4& float4x4::operator*=( const float4x4& other ) noexcept
    {
        ( *this ) = ( *this ) * other;
        return *this;
    }

    float4x4& float4x4::operator*=( float32 scale ) noexcept
    {
        _11 *= scale;
        _12 *= scale;
        _13 *= scale;
        _14 *= scale;
        _21 *= scale;
        _22 *= scale;
        _23 *= scale;
        _24 *= scale;
        _31 *= scale;
        _32 *= scale;
        _33 *= scale;
        _34 *= scale;
        _41 *= scale;
        _42 *= scale;
        _43 *= scale;
        _44 *= scale;
        return *this;
    }

    float4x4& float4x4::operator/=( float32 scale ) noexcept
    {
        const float32 inv = 1.f / scale;
        ( *this ) *= inv;
        return *this;
    }

    float4x4 float4x4::operator-() const noexcept
    {
        return float4x4{ -_11, -_12, -_13, -_14, -_21, -_22, -_23, -_24, -_31, -_32, -_33, -_34, -_41, -_42, -_43, -_44 };
    }
} // namespace sw
