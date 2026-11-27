#include "pch.h"

#include "Engine/Physics/Jolt/JoltSoftBodySet.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Physics/IPhysicsDebugRenderer.h"
#include "Engine/Physics/Jolt/JoltUtil.h"

#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/SoftBody/SoftBodyCreationSettings.h>
#include <Jolt/Physics/SoftBody/SoftBodyMotionProperties.h>
#include <Jolt/Physics/SoftBody/SoftBodySharedSettings.h>

namespace sw
{
    namespace
    {
        static_assert( PhysicsSoftBodySkinnedVertex::kMaxWeightCount == JPH::SoftBodySharedSettings::Skinned::cMaxSkinWeights, "skin weight count follows Jolt" );

        struct JoltSoftBodySetInternal
        {
            /** @brief 면의 값을 세 정점에 고르게 나누는 몫입니다. */
            static constexpr float32 kFaceVertexShare = 1.0f / 3.0f;

            /** @brief 엔진 행렬(행-벡터, 이동은 4 행)을 Jolt 행렬(열-벡터, 이동은 4 열)로 옮깁니다 — 엔진의 행이 Jolt 의 열이다. */
            static JPH::Mat44 toJoltMatrix( const float4x4& matrix )
            {
                return JPH::Mat44{
                    JPH::Vec4{matrix._11, matrix._12, matrix._13, matrix._14},
                    JPH::Vec4{matrix._21, matrix._22, matrix._23, matrix._24},
                    JPH::Vec4{matrix._31, matrix._32, matrix._33, matrix._34},
                    JPH::Vec4{matrix._41, matrix._42, matrix._43, matrix._44}
                };
            }

            /** @brief 스킨 구속 서술이 맞는지 봅니다 — 정점 · 뼈 범위, 가중치 수 · 합, 고정 정점과 겹침. 틀리면 오류를 남기고 false 입니다. */
            static bool validateSkinning( const PhysicsSoftBodyDesc& desc )
            {
                if ( desc._listSkinnedVertex.empty() )
                    return true;
                if ( desc._listInverseBind.empty() )
                {
                    SW_LOG_ERROR_ID( "JoltPhysicsScene.SoftBodySkinnedVertices", "Soft body has %# skinned vertices but no inverse bind matrices", desc._listSkinnedVertex.size() );
                    return false;
                }
                // 스킨 정점마다 고정 정점 목록을 훑지 않는다(스킨 정점 수 × 고정 정점 수) — 정점마다 고정 표시 하나. 고정 정점의 범위는 `validateDesc` 가 먼저 본다.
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
                        SW_LOG_ERROR_ID( "JoltPhysicsScene.SoftBodySkinnedVertex", "Soft body skinned vertex %# is out of range, pinned, has %# weights or a negative max distance", skinned._vertex, skinned._weightCount );
                        return false;
                    }
                    float32 weightSum = 0.0f;
                    for ( uint32 weightIndex = 0; weightIndex < skinned._weightCount; ++weightIndex )
                    {
                        const PhysicsSoftBodySkinWeight& weight = skinned._arrWeight[weightIndex];
                        if ( desc._listInverseBind.size() <= weight._jointIndex || weight._weight < 0.0f )
                        {
                            SW_LOG_ERROR_ID( "JoltPhysicsScene.SoftBodySkinnedVertex2", "Soft body skinned vertex %# names joint %# of %#", skinned._vertex, weight._jointIndex, desc._listInverseBind.size() );
                            return false;
                        }
                        weightSum += weight._weight;
                    }
                    if ( MathUtil::abs( weightSum - 1.0f ) > 1.0e-3f )
                    {
                        SW_LOG_ERROR_ID( "JoltPhysicsScene.SoftBodySkinnedVertex3", "Soft body skinned vertex %# weights sum to %# (must be 1)", skinned._vertex, weightSum );
                        return false;
                    }
                }
                return true;
            }

            /** @brief 서술이 맞는지 봅니다 — 정점 · 온전한 삼각형 · 양의 질량 · 1 이상의 반복 수, 인덱스 범위, 스킨 구속. 틀리면 오류를 남기고 false 입니다. */
            static bool validateDesc( const PhysicsSoftBodyDesc& desc )
            {
                const size_t vertexCount      = desc._listVertex.size();
                const bool   bWholeTriangles  = desc._listTriangleIndex.empty() == false && ( desc._listTriangleIndex.size() % 3 ) == 0;
                const bool   bInvalidSoftBody = vertexCount == 0 || bWholeTriangles == false || desc._vertexMass <= 0.0f;
                // 0 번 풀면 구속이 없는 점 무더기로 흩어진다 — 뒤에 바꾸는 길(`setIterationCount`)과 같은 규칙으로 거절한다.
                if ( desc._iterationCount == 0 )
                {
                    SW_LOG_ERROR_ID( "JoltPhysicsScene.SoftBodyNeedsIterations", "Soft body needs 1 or more solver iterations" );
                    return false;
                }
                if ( bInvalidSoftBody )
                {
                    SW_LOG_ERROR_ID( "JoltPhysicsScene.SoftBodyNeedsVertices", "Soft body needs vertices, whole triangles and a positive vertex mass (%# vertices, %# indices, mass %#)", vertexCount, desc._listTriangleIndex.size(),
                                     desc._vertexMass );
                    return false;
                }
                for ( const vector<uint32>* pListIndex : { &desc._listTriangleIndex, &desc._listPinnedVertex } )
                {
                    for ( const uint32 vertexIndex : *pListIndex )
                    {
                        if ( vertexCount <= vertexIndex )
                        {
                            SW_LOG_ERROR_ID( "JoltPhysicsScene.SoftBodyNamesVertex", "Soft body names vertex %# of %#", vertexIndex, vertexCount );
                            return false;
                        }
                    }
                }
                return validateSkinning( desc );
            }

            /** @brief 스킨 구속 — 뼈마다 역바인드, 정점마다 뼈 가중(남는 칸은 가중 0)을 넣습니다. 법선은 면에서 구한다(되받침 거리를 쓰지 않아도 Jolt 가 요구한다). 최적화(구속 재배열) 앞에 부른다. */
            static void addSkinConstraints( JPH::SoftBodySharedSettings& inoutShared, const PhysicsSoftBodyDesc& desc )
            {
                inoutShared.mInvBindMatrices.reserve( desc._listInverseBind.size() );
                for ( uint32 jointIndex = 0; jointIndex < desc._listInverseBind.size(); ++jointIndex )
                {
                    inoutShared.mInvBindMatrices.push_back( JPH::SoftBodySharedSettings::InvBind{ jointIndex, toJoltMatrix( desc._listInverseBind[jointIndex] ) } );
                }
                inoutShared.mSkinnedConstraints.reserve( desc._listSkinnedVertex.size() );
                for ( const PhysicsSoftBodySkinnedVertex& skinned : desc._listSkinnedVertex )
                {
                    JPH::SoftBodySharedSettings::Skinned constraint{ skinned._vertex, skinned._maxDistance, 0.0f, 0.0f };
                    for ( uint32 weightIndex = 0; weightIndex < JPH::SoftBodySharedSettings::Skinned::cMaxSkinWeights; ++weightIndex )
                    {
                        const bool bUsed                 = weightIndex < skinned._weightCount;
                        constraint.mWeights[weightIndex] = bUsed ? JPH::SoftBodySharedSettings::SkinWeight{ skinned._arrWeight[weightIndex]._jointIndex, skinned._arrWeight[weightIndex]._weight }
                                                                 : JPH::SoftBodySharedSettings::SkinWeight{ 0, 0.0f };
                    }
                    inoutShared.mSkinnedConstraints.push_back( constraint );
                }
                inoutShared.CalculateSkinnedConstraintNormals();
            }

            /**
             * @brief 정점 · 면 · 구속(늘어남 · 비틀림 · 굽힘 · 스킨)을 넣은 공유 설정을 만듭니다. 서술은 `validateDesc` 를 통과한 것이어야 합니다.
             * @return 같은 정점을 되풀이하는 삼각형이 있으면 오류를 남기고 nullptr 입니다.
             */
            static JPH::Ref<JPH::SoftBodySharedSettings> makeSharedSettings( const PhysicsSoftBodyDesc& desc )
            {
                JPH::Ref<JPH::SoftBodySharedSettings> pShared = JoltUtil::createObject<JPH::SoftBodySharedSettings>(); // Jolt 참조 카운트 객체다. 바디가 들고 Ref 가 해제한다.
                pShared->mVertices.reserve( desc._listVertex.size() );
                const float32 inverseMass = 1.0f / desc._vertexMass;
                for ( const float3& position : desc._listVertex )
                {
                    pShared->mVertices.push_back( JPH::SoftBodySharedSettings::Vertex{
                        JPH::Float3{position._x, position._y, position._z},
                        JPH::Float3{       0.0f,        0.0f,        0.0f},
                        inverseMass
                    } );
                }
                for ( const uint32 vertexIndex : desc._listPinnedVertex )
                {
                    pShared->mVertices[vertexIndex].mInvMass = 0.0f;
                }
                for ( size_t index = 0; index < desc._listTriangleIndex.size(); index += 3 )
                {
                    const JPH::SoftBodySharedSettings::Face face{ desc._listTriangleIndex[index], desc._listTriangleIndex[index + 1], desc._listTriangleIndex[index + 2] };
                    if ( face.IsDegenerate() )
                    {
                        SW_LOG_ERROR_ID( "JoltPhysicsScene.SoftBodyTriangleRepeats", "Soft body triangle %# repeats a vertex", index / 3 );
                        return JPH::Ref<JPH::SoftBodySharedSettings>{};
                    }
                    pShared->AddFace( face );
                }
                // 정점 속성 하나를 모든 정점이 나눠 쓴다(속성 수가 정점보다 적으면 Jolt 가 마지막 것을 되풀이한다).
                const bool                                          bBend = desc._bendCompliance >= 0.0f;
                const JPH::SoftBodySharedSettings::VertexAttributes attributes{ desc._stretchCompliance, desc._shearCompliance, bBend ? desc._bendCompliance : FLT_MAX };
                pShared->CreateConstraints( &attributes, 1, bBend ? JPH::SoftBodySharedSettings::EBendType::Distance : JPH::SoftBodySharedSettings::EBendType::None );
                if ( desc._listSkinnedVertex.empty() == false )
                    addSkinConstraints( *pShared, desc );
                pShared->Optimize();
                return pShared;
            }
        };
    } // namespace

    PhysicsSoftBodyHandle JoltSoftBodySet::create( const PhysicsSoftBodyDesc& desc )
    {
        using Internal = JoltSoftBodySetInternal;
        if ( Internal::validateDesc( desc ) == false )
            return PhysicsSoftBodyHandle{};
        JPH::Ref<JPH::SoftBodySharedSettings> pShared = Internal::makeSharedSettings( desc );
        if ( pShared.GetPtr() == nullptr )
            return PhysicsSoftBodyHandle{};

        JPH::SoftBodyCreationSettings settings{ pShared, JoltUtil::toJolt( desc._position ), JoltUtil::toJolt( desc._rotation ), JoltLayerUtil::makeObjectLayer( desc._layer, true ) };
        settings.mNumIterations  = desc._iterationCount;
        settings.mLinearDamping  = desc._linearDamping;
        settings.mFriction       = desc._friction;
        settings.mGravityFactor  = desc._gravityFactor;
        settings.mVertexRadius   = desc._vertexRadius;
        settings.mUpdatePosition = false;
        const JPH::BodyID bodyID = _system.GetBodyInterface().CreateAndAddSoftBody( settings, JPH::EActivation::Activate );
        if ( bodyID.IsInvalid() )
        {
            SW_LOG_ERROR_ID( "JoltPhysicsScene.SoftBodyCouldNot", "Soft body could not be created (body limit)" );
            return PhysicsSoftBodyHandle{};
        }

        Record record;
        record._bodyID           = bodyID;
        record._listPinnedVertex = desc._listPinnedVertex;
        record._listPinnedRestLocal.reserve( desc._listPinnedVertex.size() );
        for ( const uint32 vertexIndex : desc._listPinnedVertex )
        {
            record._listPinnedRestLocal.push_back( desc._listVertex[vertexIndex] );
        }
        record._jointCount = desc._listSkinnedVertex.empty() ? 0u : static_cast<uint32>( desc._listInverseBind.size() );
        return PhysicsSoftBodyHandle::fromSlot( _softBodies.insert( std::move( record ) ) );
    }

    void JoltSoftBodySet::remove( const Record& record )
    {
        JPH::BodyInterface& bodyInterface = _system.GetBodyInterface();
        bodyInterface.RemoveBody( record._bodyID );
        bodyInterface.DestroyBody( record._bodyID );
    }

    void JoltSoftBodySet::destroy( PhysicsSoftBodyHandle softBody )
    {
        Record record;
        if ( _softBodies.take( softBody.getSlot(), record ) == false )
            return;
        remove( record );
    }

    bool JoltSoftBodySet::isValid( PhysicsSoftBodyHandle softBody ) const
    {
        return _softBodies.get( softBody.getSlot() ) != nullptr;
    }

    bool JoltSoftBodySet::getVertices( PhysicsSoftBodyHandle softBody, vector<float3>& outListPosition ) const
    {
        outListPosition.clear();
        const Record* pRecord = _softBodies.get( softBody.getSlot() );
        if ( pRecord == nullptr )
            return false;
        JPH::BodyLockRead lock( _system.GetBodyLockInterface(), pRecord->_bodyID );
        if ( lock.Succeeded() == false )
            return false;
        const JPH::Body&                     body      = lock.GetBody();
        const JPH::SoftBodyMotionProperties* pMotion   = static_cast<const JPH::SoftBodyMotionProperties*>( body.GetMotionProperties() );
        const JPH::RMat44                    transform = body.GetCenterOfMassTransform();
        outListPosition.reserve( pMotion->GetVertices().size() );
        for ( const JPH::SoftBodyVertex& vertex : pMotion->GetVertices() )
        {
            outListPosition.push_back( JoltUtil::toEngine( JPH::Vec3( transform * vertex.mPosition ) ) );
        }
        return true;
    }

    void JoltSoftBodySet::setPinnedTransform( PhysicsSoftBodyHandle softBody, const float3& position, const quaternion& rotation )
    {
        const Record* pRecord = _softBodies.get( softBody.getSlot() );
        if ( pRecord == nullptr || pRecord->_listPinnedVertex.empty() )
            return;
        {
            JPH::BodyLockWrite lock( _system.GetBodyLockInterface(), pRecord->_bodyID );
            if ( lock.Succeeded() == false )
                return;
            JPH::Body&                     body    = lock.GetBody();
            JPH::SoftBodyMotionProperties* pMotion = static_cast<JPH::SoftBodyMotionProperties*>( body.GetMotionProperties() );
            // 서술자 로컬 → 월드(고정 자세) → 질량 중심 기준(Jolt 정점의 좌표)
            const JPH::RMat44 pinnedToBody = body.GetCenterOfMassTransform().InversedRotationTranslation() *
                                             JPH::RMat44::sRotationTranslation( JoltUtil::toJolt( rotation ), JoltUtil::toJolt( position ) );
            for ( size_t pinnedIndex = 0; pinnedIndex < pRecord->_listPinnedVertex.size(); ++pinnedIndex )
            {
                JPH::SoftBodyVertex& vertex = pMotion->GetVertex( pRecord->_listPinnedVertex[pinnedIndex] );
                vertex.mPosition            = JPH::Vec3( pinnedToBody * JoltUtil::toJolt( pRecord->_listPinnedRestLocal[pinnedIndex] ) );
                vertex.mVelocity            = JPH::Vec3::sZero();
            }
        }
        // 잠금을 놓은 뒤 깨운다(바디 인터페이스가 다시 잠근다). 자는 천은 고정 정점이 옮겨져도 풀리지 않는다.
        _system.GetBodyInterface().ActivateBody( pRecord->_bodyID );
    }

    void JoltSoftBodySet::setSkinningPose( PhysicsSoftBodyHandle softBody, const vector<float4x4>& listJointWorld, bool bHardSkinAll )
    {
        const Record* pRecord = _softBodies.get( softBody.getSlot() );
        if ( pRecord == nullptr )
            return;
        if ( pRecord->_jointCount == 0 || listJointWorld.size() != pRecord->_jointCount )
        {
            SW_LOG_ERROR_ID( "JoltPhysicsScene.SoftBodySkinningPose", "Soft body skinning pose has %# joints, the body expects %#", listJointWorld.size(), pRecord->_jointCount );
            return;
        }
        {
            JPH::BodyLockWrite lock( _system.GetBodyLockInterface(), pRecord->_bodyID );
            if ( lock.Succeeded() == false )
                return;
            JPH::Body&                     body    = lock.GetBody();
            JPH::SoftBodyMotionProperties* pMotion = static_cast<JPH::SoftBodyMotionProperties*>( body.GetMotionProperties() );
            // Jolt 는 뼈 행렬을 질량 중심 변환 기준으로 받는다 — 월드 뼈를 그 역으로 옮긴다.
            const JPH::RMat44  centerOfMass = body.GetCenterOfMassTransform();
            const JPH::Mat44   worldToBody  = centerOfMass.InversedRotationTranslation().ToMat44();
            vector<JPH::Mat44> listJoint;
            listJoint.reserve( listJointWorld.size() );
            for ( const float4x4& jointWorld : listJointWorld )
            {
                listJoint.push_back( worldToBody * JoltSoftBodySetInternal::toJoltMatrix( jointWorld ) );
            }
            pMotion->SkinVertices( centerOfMass, listJoint.data(), static_cast<JPH::uint>( listJoint.size() ), bHardSkinAll, _tempAllocator );
        }
        _system.GetBodyInterface().ActivateBody( pRecord->_bodyID );
    }

    void JoltSoftBodySet::setIterationCount( PhysicsSoftBodyHandle softBody, uint32 iterationCount )
    {
        const Record* pRecord = _softBodies.get( softBody.getSlot() );
        if ( pRecord == nullptr || iterationCount == 0 )
        {
            SW_LOG_ERROR_ID( "JoltPhysicsScene.SoftBodyIterationCount", "Soft body iteration count %# is not 1 or more, or the handle is stale", iterationCount );
            return;
        }
        JPH::BodyLockWrite lock( _system.GetBodyLockInterface(), pRecord->_bodyID );
        if ( lock.Succeeded() == false )
            return;
        static_cast<JPH::SoftBodyMotionProperties*>( lock.GetBody().GetMotionProperties() )->SetNumIterations( iterationCount ); // 다음 스텝부터다
    }

    void JoltSoftBodySet::applyWind( PhysicsSoftBodyHandle softBody, const float3& windVelocity, float32 dragDensity, float32 seconds )
    {
        const Record* pRecord = _softBodies.get( softBody.getSlot() );
        if ( pRecord == nullptr )
            return;
        {
            JPH::BodyLockWrite lock( _system.GetBodyLockInterface(), pRecord->_bodyID );
            if ( lock.Succeeded() == false )
                return;
            JPH::Body&                     body    = lock.GetBody();
            JPH::SoftBodyMotionProperties* pMotion = static_cast<JPH::SoftBodyMotionProperties*>( body.GetMotionProperties() );
            // 정점의 자리 · 속도는 몸 로컬이다 — 바람을 몸 로컬로 돌려 면마다 잰다.
            const JPH::Vec3 wind = body.GetRotation().Conjugated() * JoltUtil::toJolt( windVelocity );
            _listWindForce.assign( pMotion->GetVertices().size(), float3{} );
            for ( const JPH::SoftBodySharedSettings::Face& face : pMotion->GetFaces() )
            {
                const JPH::SoftBodyVertex& vertexA    = pMotion->GetVertex( face.mVertex[0] );
                const JPH::SoftBodyVertex& vertexB    = pMotion->GetVertex( face.mVertex[1] );
                const JPH::SoftBodyVertex& vertexC    = pMotion->GetVertex( face.mVertex[2] );
                const JPH::Vec3            areaNormal = ( vertexB.mPosition - vertexA.mPosition ).Cross( vertexC.mPosition - vertexA.mPosition ) * 0.5f;
                const float32              area       = areaNormal.Length();
                if ( area <= MathUtil::kEpsilon )
                    continue; // 접혀 넓이가 없는 면
                const JPH::Vec3 normal      = areaNormal / area;
                const JPH::Vec3 relative    = wind - ( vertexA.mVelocity + vertexB.mVelocity + vertexC.mVelocity ) * JoltSoftBodySetInternal::kFaceVertexShare;
                const float32   normalSpeed = relative.Dot( normal );
                const float3    force       = JoltUtil::toEngine( normal * ( 0.5f * dragDensity * area * MathUtil::abs( normalSpeed ) * normalSpeed * JoltSoftBodySetInternal::kFaceVertexShare ) );
                for ( const JPH::uint32 vertexIndex : face.mVertex )
                    _listWindForce[vertexIndex] += force;
            }
            for ( size_t vertexIndex = 0; vertexIndex < _listWindForce.size(); ++vertexIndex )
            {
                JPH::SoftBodyVertex& vertex = pMotion->GetVertex( static_cast<JPH::uint>( vertexIndex ) );
                if ( vertex.mInvMass <= 0.0f )
                    continue; // 고정 정점
                const JPH::Vec3 change  = JoltUtil::toJolt( _listWindForce[vertexIndex] ) * ( vertex.mInvMass * seconds );
                const float32   length  = change.Length();
                const float32   maximum = ( wind - vertex.mVelocity ).Length();
                vertex.mVelocity += length > maximum ? change * ( maximum / length ) : change;
            }
        }
        _system.GetBodyInterface().ActivateBody( pRecord->_bodyID );
    }

    void JoltSoftBodySet::drawDebug( IPhysicsDebugRenderer& renderer ) const
    {
        const float4 color{ 0.3f, 0.9f, 0.9f, 1.0f };
        _softBodies.forEachHandle( [&]( SlotHandle, const Record& record )
        {
            JPH::BodyLockRead lock( _system.GetBodyLockInterface(), record._bodyID );
            if ( lock.Succeeded() == false )
                return;
            const JPH::Body&                     body      = lock.GetBody();
            const JPH::SoftBodyMotionProperties* pMotion   = static_cast<const JPH::SoftBodyMotionProperties*>( body.GetMotionProperties() );
            const JPH::RMat44                    transform = body.GetCenterOfMassTransform();
            for ( const JPH::SoftBodySharedSettings::Edge& edge : pMotion->GetSettings()->mEdgeConstraints )
            {
                const JPH::Vec3 from = JPH::Vec3( transform * pMotion->GetVertex( edge.mVertex[0] ).mPosition );
                const JPH::Vec3 to   = JPH::Vec3( transform * pMotion->GetVertex( edge.mVertex[1] ).mPosition );
                renderer.drawLine( JoltUtil::toEngine( from ), JoltUtil::toEngine( to ), color );
            }
        } );
    }

    void JoltSoftBodySet::shiftOrigin( const JPH::Vec3& delta )
    {
        JPH::BodyInterface& bodies = _system.GetBodyInterface();
        _softBodies.forEach( [&bodies, &delta]( Record& record )
        { bodies.SetPosition( record._bodyID, bodies.GetPosition( record._bodyID ) + delta, JPH::EActivation::DontActivate ); } );
    }

    void JoltSoftBodySet::clear()
    {
        _softBodies.forEach( [this]( Record& record )
        { remove( record ); } );
        _softBodies.clear();
    }
} // namespace sw
