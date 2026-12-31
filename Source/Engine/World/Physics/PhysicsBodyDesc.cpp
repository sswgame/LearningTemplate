#include "pch.h"

#include "Engine/World/Physics/PhysicsBodyDesc.h"

#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"

#include "Engine/World/Physics/Collision/CollisionLayers.h"

namespace sw
{
    namespace
    {
        struct PhysicsBodyDescInternal
        {
            /** @brief 소프트 바디 정점 · 삼각형 수의 상한입니다. 백엔드는 정점 번호를 uint32 로 받고, 변 구속 표가 정점 수에 비례해 커진다(언리얼 Chaos Cloth 도 LOD 하나에 6.5 만 정점 아래를 권한다). */
            static constexpr size_t kMaxSoftBodyVertexCount   = 65536;
            static constexpr size_t kMaxSoftBodyTriangleCount = 131072;

            static bool isFiniteValue( float32 value ) { return MathUtil::isFinite( value ); }
            template <typename TValue>
            static bool isFiniteValue( const TValue& value )
            {
                return value.isFinite();
            }
            /** @brief 0 이상인 유한한 값인지입니다(NaN 은 비교가 모두 거짓이라 `>= 0` 만으로는 통과한다). */
            static bool isNonNegative( float32 value ) { return MathUtil::isFinite( value ) && value >= 0.0f; }
            static bool isNonNegative( const float2& value ) { return isNonNegative( value._x ) && isNonNegative( value._y ); }
            static bool isNonNegative( const float3& value ) { return isNonNegative( value._x ) && isNonNegative( value._y ) && isNonNegative( value._z ); }
            static bool isLayerInRange( uint8 layer ) { return layer < CollisionLayers::kLayerCount; }

            /** @brief 두 값의 바이트가 같은지입니다(원소는 빈틈 없는 값 형식). */
            template <typename TValue>
            static bool isSameBytes( const TValue& lhs, const TValue& rhs )
            {
                return Memory::compare( &lhs, &rhs, sizeof( TValue ) ) == 0;
            }
            template <typename TValue>
            static bool isSameBytes( const vector<TValue>& lhs, const vector<TValue>& rhs )
            {
                return lhs.size() == rhs.size() && Memory::compare( lhs.data(), rhs.data(), lhs.size() * sizeof( TValue ) ) == 0;
            }

            template <typename TShapeDesc>
            static bool isShapeUsable( const TShapeDesc& shape )
            {
                bool bUsable = isNonNegative( shape._halfExtents ) && isNonNegative( shape._radius ) && isNonNegative( shape._halfHeight ) && isFiniteValue( shape._localPosition );
                if constexpr ( std::is_same_v<TShapeDesc, PhysicsShapeDesc3D> )
                    bUsable = bUsable && isFiniteValue( shape._localRotation );
                for ( size_t pointIndex = 0; pointIndex < shape._listPoint.size() && bUsable; ++pointIndex )
                {
                    bUsable = isFiniteValue( shape._listPoint[pointIndex] );
                }
                return bUsable;
            }

            /** @brief 바퀴 값이 백엔드가 받는 범위인지입니다. 조향 한계는 음수도 뜻이 있다(뒷바퀴 역위상 조향). */
            static bool isWheelValid( const PhysicsWheeledVehicleDesc::WheelDesc& wheel )
            {
                const bool bSize       = isNonNegative( wheel._radius ) && wheel._radius > 0.0f && isNonNegative( wheel._width ) && wheel._width > 0.0f;
                const bool bSuspension = isNonNegative( wheel._suspensionMinLength ) && isNonNegative( wheel._suspensionMaxLength ) &&
                                         wheel._suspensionMinLength <= wheel._suspensionMaxLength && isNonNegative( wheel._suspensionFrequency ) &&
                                         isNonNegative( wheel._suspensionDamping );
                const bool bControl    = isFiniteValue( wheel._maxSteerAngle ) && isNonNegative( wheel._maxBrakeTorque ) && isNonNegative( wheel._maxHandBrakeTorque );
                return isFiniteValue( wheel._position ) && bSize && bSuspension && bControl;
            }

            /** @brief 스킨 구속 서술이 맞는지 봅니다 — 정점 · 뼈 범위, 가중치 수 · 합, 고정 정점과 겹침(@p listPinned 는 정점마다의 고정 표시). 틀리면 오류를 남기고 false 입니다. */
            static bool validateSkinning( const PhysicsSoftBodyDesc& desc, span<const uint8> listPinned )
            {
                if ( desc._listSkinnedVertex.empty() )
                    return true;
                if ( desc._listInverseBind.empty() )
                {
                    SW_LOG_ERROR_ID( "PhysicsScene.SoftBodySkinnedVertices", "Soft body has %# skinned vertices but no inverse bind matrices", desc._listSkinnedVertex.size() );
                    return false;
                }
                for ( const PhysicsSoftBodySkinnedVertex& skinned : desc._listSkinnedVertex )
                {
                    const bool bBadVertex        = desc._listVertex.size() <= skinned._vertex || listPinned[skinned._vertex] != SW_FALSE;
                    const bool bBadCount         = skinned._weightCount == 0 || skinned._weightCount > PhysicsSoftBodySkinnedVertex::kMaxWeightCount;
                    const bool bBadSkinnedVertex = bBadVertex || bBadCount || isNonNegative( skinned._maxDistance ) == false;
                    if ( bBadSkinnedVertex )
                    {
                        SW_LOG_ERROR_ID( "PhysicsScene.SoftBodySkinnedVertex", "Soft body skinned vertex %# is out of range, pinned, has %# weights or a negative max distance", skinned._vertex, skinned._weightCount );
                        return false;
                    }
                    float32 weightSum = 0.0f;
                    for ( uint32 weightIndex = 0; weightIndex < skinned._weightCount; ++weightIndex )
                    {
                        const PhysicsSoftBodySkinnedVertex::SkinWeight& weight = skinned._arrWeight[weightIndex];
                        if ( desc._listInverseBind.size() <= weight._jointIndex || isNonNegative( weight._weight ) == false )
                        {
                            SW_LOG_ERROR_ID( "PhysicsScene.SoftBodySkinnedVertex2", "Soft body skinned vertex %# names joint %# of %#", skinned._vertex, weight._jointIndex, desc._listInverseBind.size() );
                            return false;
                        }
                        weightSum += weight._weight;
                    }
                    if ( MathUtil::abs( weightSum - 1.0f ) > MathUtil::kCoarseEpsilon )
                    {
                        SW_LOG_ERROR_ID( "PhysicsScene.SoftBodySkinnedVertex3", "Soft body skinned vertex %# weights sum to %# (must be 1)", skinned._vertex, weightSum );
                        return false;
                    }
                }
                return true;
            }
        };
    } // namespace

    bool PhysicsSoftBodySharedDesc::isBitwiseEqual( const PhysicsSoftBodySharedDesc& other ) const
    {
        using Internal = PhysicsBodyDescInternal;
        // 칸을 더하면 이 구조 분해가 컴파일에서 멈춘다 — 비교에서 빠진 칸이 있으면 다른 천이 남의 구속을 쓴다.
        const auto& [listVertex, listTriangleIndex, listPinnedVertex, listSkinnedVertex, listInverseBind, vertexMass, stretchCompliance, shearCompliance, bendCompliance] = other;
        // 값이 갈리기 쉬운 작은 것부터 본다.
        const bool bSameValues = Internal::isSameBytes( _vertexMass, vertexMass ) && Internal::isSameBytes( _stretchCompliance, stretchCompliance ) &&
                                 Internal::isSameBytes( _shearCompliance, shearCompliance ) && Internal::isSameBytes( _bendCompliance, bendCompliance );
        return bSameValues && Internal::isSameBytes( _listInverseBind, listInverseBind ) && Internal::isSameBytes( _listSkinnedVertex, listSkinnedVertex ) &&
               Internal::isSameBytes( _listPinnedVertex, listPinnedVertex ) && Internal::isSameBytes( _listVertex, listVertex ) &&
               Internal::isSameBytes( _listTriangleIndex, listTriangleIndex );
    }

    bool PhysicsSoftBodyDesc::validate() const
    {
        using Internal                = PhysicsBodyDescInternal;
        const size_t vertexCount      = _listVertex.size();
        const bool   bWholeTriangles  = _listTriangleIndex.empty() == false && ( _listTriangleIndex.size() % 3 ) == 0;
        const bool   bInvalidSoftBody = vertexCount == 0 || bWholeTriangles == false || Internal::isNonNegative( _vertexMass ) == false || _vertexMass == 0.0f;
        // 0 번 풀면 구속이 없는 점 무더기로 흩어진다 — 뒤에 바꾸는 길(`setSoftBodyIterationCount`)과 같은 규칙으로 거절한다.
        if ( _iterationCount == 0 )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.SoftBodyNeedsIterations", "Soft body needs 1 or more solver iterations" );
            return false;
        }
        if ( bInvalidSoftBody )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.SoftBodyNeedsVertices", "Soft body needs vertices, whole triangles and a positive vertex mass (%# vertices, %# indices, mass %#)", vertexCount, _listTriangleIndex.size(),
                             _vertexMass );
            return false;
        }
        if ( Internal::kMaxSoftBodyVertexCount < vertexCount || Internal::kMaxSoftBodyTriangleCount < _listTriangleIndex.size() / 3 )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.SoftBodyTooLarge", "Soft body has %# vertices and %# triangles (limits %# and %#)", vertexCount, _listTriangleIndex.size() / 3,
                             Internal::kMaxSoftBodyVertexCount, Internal::kMaxSoftBodyTriangleCount );
            return false;
        }
        // 굽힘 컴플라이언스만 음수가 뜻이 있다(굽힘 구속을 만들지 않는다). 나머지는 0 이상이어야 Jolt 가 받는다.
        const bool bUsableValues = Internal::isFiniteValue( _position ) && Internal::isFiniteValue( _rotation ) && Internal::isNonNegative( _stretchCompliance ) &&
                                   Internal::isNonNegative( _shearCompliance ) && Internal::isFiniteValue( _bendCompliance ) && Internal::isNonNegative( _linearDamping ) &&
                                   Internal::isNonNegative( _friction ) && Internal::isFiniteValue( _gravityFactor ) && Internal::isNonNegative( _vertexRadius );
        if ( bUsableValues == false || Internal::isLayerInRange( _layer ) == false )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.SoftBodyValuesInvalid", "Soft body has a non-finite pose, a negative or non-finite compliance, damping, friction or radius, or layer %# out of range", _layer );
            return false;
        }
        for ( const float3& vertex : _listVertex )
        {
            if ( Internal::isFiniteValue( vertex ) == false )
            {
                SW_LOG_ERROR_ID( "PhysicsScene.SoftBodyVertexNotFinite", "Soft body has a non-finite vertex" );
                return false;
            }
        }
        for ( const vector<uint32>* pListIndex : { &_listTriangleIndex, &_listPinnedVertex } )
        {
            for ( const uint32 vertexIndex : *pListIndex )
            {
                if ( vertexCount <= vertexIndex )
                {
                    SW_LOG_ERROR_ID( "PhysicsScene.SoftBodyNamesVertex", "Soft body names vertex %# of %#", vertexIndex, vertexCount );
                    return false;
                }
            }
        }
        // 고정은 정점마다 한 번이다(유니티 Cloth 의 정점별 고정 가중치와 같다). 두 번 적으면 고정 목록의 수가 고정 정점 수와 어긋난다.
        vector<uint8> listPinned( vertexCount, SW_FALSE );
        for ( const uint32 vertexIndex : _listPinnedVertex )
        {
            if ( listPinned[vertexIndex] != SW_FALSE )
            {
                SW_LOG_ERROR_ID( "PhysicsScene.SoftBodyPinnedRepeats", "Soft body pins vertex %# twice", vertexIndex );
                return false;
            }
            listPinned[vertexIndex] = SW_TRUE;
        }
        if ( PhysicsBodyDescInternal::validateSkinning( *this, span<const uint8>{ listPinned.data(), listPinned.size() } ) == false )
            return false;
        for ( size_t index = 0; index < _listTriangleIndex.size(); index += 3 )
        {
            const uint32 vertexA  = _listTriangleIndex[index];
            const uint32 vertexB  = _listTriangleIndex[index + 1];
            const uint32 vertexC  = _listTriangleIndex[index + 2];
            const bool   bRepeats = vertexA == vertexB || vertexB == vertexC || vertexA == vertexC;
            if ( bRepeats )
            {
                SW_LOG_ERROR_ID( "PhysicsScene.SoftBodyTriangleRepeats", "Soft body triangle %# repeats a vertex", index / 3 );
                return false;
            }
        }
        return true;
    }

    template <typename TDimension>
    bool PhysicsBodyDesc<TDimension>::validate() const
    {
        using Internal = PhysicsBodyDescInternal;
        // 백엔드는 레이어 번호를 오브젝트 레이어로 그대로 넘긴다(Jolt `makeObjectLayer`). 범위 밖이면 레이어 표 밖을 읽는다.
        if ( Internal::isLayerInRange( _layer ) == false )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.BodyLayerOutOfRange", "createBody: layer %# is out of range (%# layers)", _layer, CollisionLayers::kLayerCount );
            return false;
        }
        const bool bFinitePose   = Internal::isFiniteValue( _position ) && Internal::isFiniteValue( _rotation ) && Internal::isFiniteValue( _linearVelocity ) &&
                                   Internal::isFiniteValue( _angularVelocity );
        const bool bUsableValues = Internal::isNonNegative( _mass ) && Internal::isNonNegative( _linearDamping ) && Internal::isNonNegative( _angularDamping ) &&
                                   Internal::isFiniteValue( _gravityFactor );
        if ( bFinitePose == false || bUsableValues == false )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.BodyValuesInvalid", "createBody: the pose or velocity is not finite, or mass %#, damping (%#, %#) or gravity factor %# is negative or not finite", _mass,
                             _linearDamping, _angularDamping, _gravityFactor );
            return false;
        }
        if ( _sharedShape.isValid() )
            return true;
        if ( validateShapes( span<const ShapeDesc>{ _listShape.data(), _listShape.size() } ) == false )
            return false;
        if constexpr ( std::is_same_v<TDimension, PhysicsDimension3D> )
        {
            for ( const PhysicsShapeDesc3D& shape : _listShape )
            {
                if ( _type == PhysicsBodyType::Dynamic && shape.isTriangleSurface() )
                {
                    SW_LOG_ERROR_ID( "PhysicsScene.TriangleMeshShapesNeed", "Triangle mesh shapes need a Static or Kinematic body (a moving mesh has no volume)" );
                    return false;
                }
            }
        }
        return true;
    }

    template <typename TDimension>
    bool PhysicsBodyDesc<TDimension>::validateShapes( span<const ShapeDesc> listShape )
    {
        if ( listShape.empty() )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.PhysicsBodyNeedsLeast", "A physics body needs at least one shape" );
            return false;
        }
        for ( size_t shapeIndex = 0; shapeIndex < listShape.size(); ++shapeIndex )
        {
            if ( PhysicsBodyDescInternal::isShapeUsable( listShape[shapeIndex] ) == false )
            {
                SW_LOG_ERROR_ID( "PhysicsScene.ShapeValuesInvalid", "Shape %# has a negative or non-finite size, or a non-finite place or point", shapeIndex );
                return false;
            }
            if constexpr ( std::is_same_v<TDimension, PhysicsDimension2D> )
            {
                const PhysicsShapeDesc2D& shape          = listShape[shapeIndex];
                const bool                bTooManyPoints = shape._type == PhysicsShapeType2D::Polygon && PhysicsShapeDesc2D::kMaxPolygonPointCount < shape._listPoint.size();
                if ( bTooManyPoints )
                {
                    // 잘라서 지으면 저작한 것과 다른 충돌이 난다.
                    SW_LOG_ERROR_ID( "PhysicsScene.PolygonTooManyPoints", "셰이프 %# 의 다각형 점이 %# 개입니다(최대 %#)", shapeIndex, shape._listPoint.size(), PhysicsShapeDesc2D::kMaxPolygonPointCount );
                    return false;
                }
            }
        }
        return true;
    }

    template <typename TDimension>
    bool PhysicsBodyDesc<TDimension>::validateCompoundChildren( span<const PhysicsShapeHandle> listChild )
    {
        if ( listChild.empty() )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.CreateCompoundShapeNoChildShapes", "createCompoundShape: no child shapes" );
            return false;
        }
        return true;
    }

    template <typename TDimension>
    bool PhysicsJointDesc<TDimension>::validate() const
    {
        if ( TDimension::supportsJoint( _type ) == false )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.CreateJointUnsupportedType", "createJoint: this dimension cannot make joint type %# (2D has no Cone joint)", static_cast<uint32>( _type ) );
            return false;
        }
        using Internal         = PhysicsBodyDescInternal;
        const bool bFinitePose = Internal::isFiniteValue( _anchor ) && Internal::isFiniteValue( _anchorB ) && Internal::isFiniteValue( _axis ) && Internal::isFiniteValue( _normalAxis );
        if ( bFinitePose == false )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.JointValuesInvalid", "createJoint: an anchor or axis is not finite" );
            return false;
        }
        // 두 백엔드(Jolt · Box2D)는 아래 값을 Debug 단언으로만 본다. 백엔드마다 따로 두지 않고 씬 입구(`createJoint`)에서 한 번 거절한다.
        if ( areConeAxesValid() == false )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.JointConeAxesInvalid", "createJoint: cone twist axis (length %#) and reference axis (length %#) must be perpendicular unit axes", _axis.getLength(),
                             _normalAxis.getLength() );
            return false;
        }
        if ( areConeLimitsValid() == false )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.JointConeLimitsInvalid", "createJoint: cone twist [%#, %#] or swing (%#, %#) limits are not usable - twist in [-pi, pi] with lower <= upper, swing in [0, pi]",
                             _minLimit, _maxLimit, _swingLimitNormal, _swingLimitPlane );
            return false;
        }
        if ( isHingeValid() == false )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.JointHingeLimitsInvalid", "createJoint: hinge limits [%#, %#] are not usable - lower in [-0.99 pi, 0], upper in [0, 0.99 pi] and above the lower", _minLimit,
                             _maxLimit );
            return false;
        }
        if ( isSliderValid() == false )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.JointSliderInvalid", "createJoint: slider axis length %# with limits [%#, %#] - the axis needs a direction and limits lower <= 0 <= upper with lower < upper",
                             _axis.getLength(), _minLimit, _maxLimit );
            return false;
        }
        if ( isPulleyValid() == false )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.JointPulleyInvalid", "createJoint: 도르래 로프 길이 %# · 한계 [%#, %#] 를 쓸 수 없다 — 바퀴 점은 유한하고 길이는 0 보다 크며 0 <= 아래 <= 위",
                             ( _anchor - _fixedPointA ).getLength() + ( _anchorB - _fixedPointB ).getLength(), _minLimit, _maxLimit );
            return false;
        }
        if ( isDistanceValid() == false )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.JointDistanceInvalid", "createJoint: distance joint anchors are %# apart with limits [%#, %#] - anchors must be a finite distance apart and limits 0 <= lower <= upper",
                             ( _anchorB - _anchor ).getLength(), _minLimit, _maxLimit );
            return false;
        }
        return true;
    }

    template <typename TDimension>
    bool PhysicsCharacterDesc<TDimension>::validate() const
    {
        if ( validateCapsule( _radius, _halfHeight ) == false )
            return false;
        using Internal           = PhysicsBodyDescInternal;
        const bool bUsableValues = Internal::isFiniteValue( _position ) && Internal::isNonNegative( _maxSlopeAngle ) && Internal::isNonNegative( _stepHeight ) &&
                                   Internal::isNonNegative( _mass ) && Internal::isNonNegative( _maxStrength );
        if ( bUsableValues == false || Internal::isLayerInRange( _layer ) == false )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.CharacterValuesInvalid", "createCharacter: the position is not finite, slope, step, mass or strength is negative or not finite, or layer %# is out of range",
                             _layer );
            return false;
        }
        return true;
    }

    template <typename TDimension>
    bool PhysicsCharacterDesc<TDimension>::validateCapsule( float32 radius, float32 halfHeight )
    {
        const bool bRadiusInvalid = PhysicsBodyDescInternal::isNonNegative( radius ) == false || radius == 0.0f;
        if ( bRadiusInvalid || PhysicsBodyDescInternal::isNonNegative( halfHeight ) == false )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.CharacterCapsuleInvalid", "Character radius %# and half height %# do not make a capsule", radius, halfHeight );
            return false;
        }
        return true;
    }

    template struct SW_API PhysicsBodyDesc<PhysicsDimension3D>;
    template struct SW_API PhysicsBodyDesc<PhysicsDimension2D>;
    template struct SW_API PhysicsJointDesc<PhysicsDimension3D>;
    template struct SW_API PhysicsJointDesc<PhysicsDimension2D>;
    template struct SW_API PhysicsCharacterDesc<PhysicsDimension3D>;
    template struct SW_API PhysicsCharacterDesc<PhysicsDimension2D>;

    bool PhysicsWheeledVehicleDesc::validate() const
    {
        using Internal     = PhysicsBodyDescInternal;
        const bool bPaired = ( _listDrivenAxle.size() % 2 ) == 0;
        if ( _listWheel.empty() || bPaired == false )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.WheeledVehicleNeedsWheels", "Wheeled vehicle needs wheels and driven axle pairs (%# wheels, %# driven axle entries)", _listWheel.size(), _listDrivenAxle.size() );
            return false;
        }
        if ( kPhysicsMaxWheelPoseCount < _listWheel.size() )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.WheeledVehicleTooManyWheels", "Wheeled vehicle has %# wheels - the vehicle state carries %# wheel poses", _listWheel.size(), kPhysicsMaxWheelPoseCount );
            return false;
        }
        const int32 wheelCount = static_cast<int32>( _listWheel.size() );
        for ( size_t pairStart = 0; pairStart < _listDrivenAxle.size(); pairStart += 2 )
        {
            const int32 left        = _listDrivenAxle[pairStart];
            const int32 right       = _listDrivenAxle[pairStart + 1];
            const bool  bBelow      = left < kPhysicsNoWheel || right < kPhysicsNoWheel;
            const bool  bAbove      = wheelCount <= left || wheelCount <= right;
            const bool  bNamesNoOne = left == kPhysicsNoWheel && right == kPhysicsNoWheel;
            const bool  bOutOfRange = bBelow || bAbove;
            if ( bOutOfRange || bNamesNoOne )
            {
                SW_LOG_ERROR_ID( "PhysicsScene.WheeledVehicleDrivenAxle", "Wheeled vehicle driven axle names wheels %#, %# of %#", left, right, wheelCount );
                return false;
            }
        }
        const bool bHasGear = _listGearRatio.empty() == false && _listReverseGearRatio.empty() == false;
        const bool bDrive   = Internal::isNonNegative( _finalDriveRatio ) && _finalDriveRatio > 0.0f;
        const bool bSwitch  = Internal::isNonNegative( _gearSwitchTime );
        bool       bGearbox = bHasGear && bDrive;
        bGearbox            = bGearbox && bSwitch;
        for ( const float32 ratio : _listGearRatio )
        {
            bGearbox = bGearbox && Internal::isFiniteValue( ratio ) && ratio > 0.0f;
        }
        for ( const float32 ratio : _listReverseGearRatio )
        {
            bGearbox = bGearbox && Internal::isFiniteValue( ratio ) && ratio < 0.0f;
        }
        if ( bGearbox == false )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.WheeledVehicleGearbox", "차량 변속 값이 틀렸습니다(전진 %# 단, 후진 %# 단, 감속비 %#)", _listGearRatio.size(), _listReverseGearRatio.size(), _finalDriveRatio );
            return false;
        }
        const bool bOneWheelLean = _maxLeanAngle > 0.0f && _listWheel.size() < 2;
        if ( Internal::isNonNegative( _maxLeanAngle ) == false || bOneWheelLean )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.WheeledVehicleLean", "이륜차 기울임 값이 틀렸습니다(%# 라디안, 바퀴 %# 개)", _maxLeanAngle, _listWheel.size() );
            return false;
        }
        // 백엔드는 아래 값을 Debug 단언으로만 본다.
        const bool bEngine = Internal::isNonNegative( _engineMaxTorque ) && Internal::isNonNegative( _engineMinRpm ) && Internal::isNonNegative( _engineMaxRpm ) &&
                             _engineMinRpm <= _engineMaxRpm && Internal::isNonNegative( _maxPitchRollAngle );
        if ( bEngine == false )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.WheeledVehicleValuesInvalid", "차량 엔진 값이 틀렸습니다(토크 %#, 회전수 %# ~ %#, 기울기 한계 %#)", _engineMaxTorque, _engineMinRpm, _engineMaxRpm, _maxPitchRollAngle );
            return false;
        }
        for ( size_t wheelIndex = 0; wheelIndex < _listWheel.size(); ++wheelIndex )
        {
            if ( Internal::isWheelValid( _listWheel[wheelIndex] ) == false )
            {
                SW_LOG_ERROR_ID( "PhysicsScene.WheeledVehicleValuesInvalid", "차량 %# 번 바퀴의 자리 · 크기 · 서스펜션 · 토크 값이 틀렸습니다", wheelIndex );
                return false;
            }
        }
        return true;
    }
} // namespace sw
