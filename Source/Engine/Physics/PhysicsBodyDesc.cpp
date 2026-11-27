#include "pch.h"

#include "Engine/Physics/PhysicsBodyDesc.h"

#include "Core/Log/Logger.h"

namespace sw
{
    namespace
    {
        struct PhysicsDescInternal
        {
            /** @brief 스킨 가중치 합이 1 에서 벗어나도 되는 폭입니다(에셋의 float 반올림). */
            static constexpr float32 kWeightSumTolerance = 1.0e-3f;

            /** @brief 스킨 구속 서술이 맞는지 봅니다 — 정점 · 뼈 범위, 가중치 수 · 합, 고정 정점과 겹침. 틀리면 오류를 남기고 false 입니다. */
            static bool validateSkinning( const PhysicsSoftBodyDesc& desc )
            {
                if ( desc._listSkinnedVertex.empty() )
                    return true;
                if ( desc._listInverseBind.empty() )
                {
                    SW_LOG_ERROR_ID( "PhysicsScene.SoftBodySkinnedVertices", "Soft body has %# skinned vertices but no inverse bind matrices", desc._listSkinnedVertex.size() );
                    return false;
                }
                // 스킨 정점마다 고정 정점 목록을 훑지 않는다(스킨 정점 수 × 고정 정점 수) — 정점마다 고정 표시 하나. 고정 정점의 범위는 `validate` 가 먼저 본다.
                vector<uint8> listPinned( desc._listVertex.size(), SW_FALSE );
                for ( const uint32 vertexIndex : desc._listPinnedVertex )
                {
                    if ( vertexIndex < listPinned.size() )
                        listPinned[vertexIndex] = SW_TRUE;
                }
                for ( const PhysicsSoftBodySkinnedVertex& skinned : desc._listSkinnedVertex )
                {
                    const bool bBadVertex        = desc._listVertex.size() <= skinned._vertex || listPinned[skinned._vertex] != SW_FALSE;
                    const bool bBadCount         = skinned._weightCount == 0 || skinned._weightCount > PhysicsSoftBodySkinnedVertex::kMaxWeightCount;
                    const bool bBadSkinnedVertex = bBadVertex || bBadCount || skinned._maxDistance < 0.0f;
                    if ( bBadSkinnedVertex )
                    {
                        SW_LOG_ERROR_ID( "PhysicsScene.SoftBodySkinnedVertex", "Soft body skinned vertex %# is out of range, pinned, has %# weights or a negative max distance", skinned._vertex, skinned._weightCount );
                        return false;
                    }
                    float32 weightSum = 0.0f;
                    for ( uint32 weightIndex = 0; weightIndex < skinned._weightCount; ++weightIndex )
                    {
                        const PhysicsSoftBodySkinWeight& weight = skinned._arrWeight[weightIndex];
                        if ( desc._listInverseBind.size() <= weight._jointIndex || weight._weight < 0.0f )
                        {
                            SW_LOG_ERROR_ID( "PhysicsScene.SoftBodySkinnedVertex2", "Soft body skinned vertex %# names joint %# of %#", skinned._vertex, weight._jointIndex, desc._listInverseBind.size() );
                            return false;
                        }
                        weightSum += weight._weight;
                    }
                    if ( MathUtil::abs( weightSum - 1.0f ) > kWeightSumTolerance )
                    {
                        SW_LOG_ERROR_ID( "PhysicsScene.SoftBodySkinnedVertex3", "Soft body skinned vertex %# weights sum to %# (must be 1)", skinned._vertex, weightSum );
                        return false;
                    }
                }
                return true;
            }
        };
    } // namespace

    bool PhysicsSoftBodyDesc::validate() const
    {
        const size_t vertexCount      = _listVertex.size();
        const bool   bWholeTriangles  = _listTriangleIndex.empty() == false && ( _listTriangleIndex.size() % 3 ) == 0;
        const bool   bInvalidSoftBody = vertexCount == 0 || bWholeTriangles == false || _vertexMass <= 0.0f;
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
        if ( PhysicsDescInternal::validateSkinning( *this ) == false )
            return false;
        for ( size_t index = 0; index < _listTriangleIndex.size(); index += 3 )
        {
            const uint32 vertexA = _listTriangleIndex[index];
            const uint32 vertexB = _listTriangleIndex[index + 1];
            const uint32 vertexC = _listTriangleIndex[index + 2];
            if ( vertexA == vertexB || vertexB == vertexC || vertexA == vertexC )
            {
                SW_LOG_ERROR_ID( "PhysicsScene.SoftBodyTriangleRepeats", "Soft body triangle %# repeats a vertex", index / 3 );
                return false;
            }
        }
        return true;
    }
} // namespace sw

namespace sw
{
    template <typename TDimension>
    bool PhysicsBodyDesc<TDimension>::validate() const
    {
        if ( _sharedShape.isValid() )
            return true;
        if ( validateShapes( span<const ShapeDesc>{ _listShape.data(), _listShape.size() } ) == false )
            return false;
        if constexpr ( std::is_same_v<TDimension, PhysicsDimension3D> )
        {
            for ( const PhysicsShapeDesc3D& shape : _listShape )
            {
                if ( _type == PhysicsBodyType::Dynamic && shape._type == PhysicsShapeType3D::TriangleMesh )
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
            SW_LOG_ERROR_ID( "PhysicsScene.CreateJointUnsupportedType", "createJoint: this dimension cannot make joint type %# (2D has no Cone joint - use Hinge)", static_cast<uint32>( _type ) );
            return false;
        }
        // 두 백엔드(Jolt · Box2D)는 아래 셋을 Debug 단언으로만 본다. 백엔드마다 따로 두지 않고 씬 입구(`createJoint`)에서 한 번 거절한다.
        if ( isHingeUsable() == false )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.JointHingeLimitsInvalid", "createJoint: hinge limits [%#, %#] are not usable - lower in [-0.99 pi, 0], upper in [0, 0.99 pi] and above the lower", _minLimit,
                             _maxLimit );
            return false;
        }
        if ( isSliderUsable() == false )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.JointSliderInvalid", "createJoint: slider axis length %# with limits [%#, %#] - the axis needs a direction and limits lower <= 0 <= upper with lower < upper",
                             _axis.getLength(), _minLimit, _maxLimit );
            return false;
        }
        if ( isDistanceUsable() == false )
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
        return validateCapsule( _radius, _halfHeight );
    }

    template <typename TDimension>
    bool PhysicsCharacterDesc<TDimension>::validateCapsule( float32 radius, float32 halfHeight )
    {
        if ( radius <= 0.0f || halfHeight < 0.0f )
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
        const bool bHasDrivenAxle = _listDrivenAxle.size() >= 2 && ( _listDrivenAxle.size() % 2 ) == 0;
        if ( _listWheel.empty() || bHasDrivenAxle == false )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.WheeledVehicleNeedsWheels", "Wheeled vehicle needs wheels and driven axle pairs (%# wheels, %# driven axle entries)", _listWheel.size(), _listDrivenAxle.size() );
            return false;
        }
        const int32 wheelCount = static_cast<int32>( _listWheel.size() );
        for ( const int32 wheelIndex : _listDrivenAxle )
        {
            if ( wheelIndex < 0 || wheelCount <= wheelIndex )
            {
                SW_LOG_ERROR_ID( "PhysicsScene.WheeledVehicleDrivenAxle", "Wheeled vehicle driven axle names wheel %# of %#", wheelIndex, wheelCount );
                return false;
            }
        }
        return true;
    }
} // namespace sw
