#include "pch.h"

#include "Engine/World/Physics/Jolt/JoltSoftBodyManager.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Physics/IPhysicsDebugRenderer.h"
#include "Engine/World/Physics/Jolt/JoltUtil.h"

#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/SoftBody/SoftBodyCreationSettings.h>
#include <Jolt/Physics/SoftBody/SoftBodyMotionProperties.h>

namespace sw
{
    namespace
    {
        static_assert( PhysicsSoftBodySkinnedVertex::kMaxWeightCount == JPH::SoftBodySharedSettings::Skinned::cMaxSkinWeights, "skin weight count follows Jolt" );

        struct JoltSoftBodyManagerInternal
        {
            /** @brief 면의 값을 세 정점에 고르게 나누는 몫입니다. */
            static constexpr float32 kFaceVertexShare = 1.0f / 3.0f;

            /** @brief 소프트 바디의 운동 속성입니다. 이 관리자의 기록은 모두 소프트 바디라 바로 내려 캐스트한다. */
            static JPH::SoftBodyMotionProperties*       getMotion( JPH::Body& body ) { return static_cast<JPH::SoftBodyMotionProperties*>( body.GetMotionProperties() ); }
            static const JPH::SoftBodyMotionProperties* getMotion( const JPH::Body& body )
            {
                return static_cast<const JPH::SoftBodyMotionProperties*>( body.GetMotionProperties() );
            }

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

            /** @brief 스킨 구속 — 뼈마다 역바인드, 정점마다 뼈 가중(남는 칸은 가중 0)을 넣습니다. 법선은 면에서 구한다(되받침 거리를 쓰지 않아도 Jolt 가 요구한다). 최적화(구속 재배열) 앞에 부른다. */
            static void addSkinConstraints( JPH::SoftBodySharedSettings& inoutShared, const PhysicsSoftBodySharedDesc& desc )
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
             * @brief 정점 · 면 · 구속(늘어남 · 비틀림 · 굽힘 · 스킨)을 넣은 공유 설정을 만듭니다. 서술은 `PhysicsSoftBodyDesc::validate` 를 통과한 것이어야 합니다.
             */
            static JPH::Ref<JPH::SoftBodySharedSettings> makeSharedSettings( const PhysicsSoftBodySharedDesc& desc )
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
                    pShared->AddFace( JPH::SoftBodySharedSettings::Face{ desc._listTriangleIndex[index], desc._listTriangleIndex[index + 1], desc._listTriangleIndex[index + 2] } );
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

    PhysicsSoftBodyHandle JoltSoftBodyManager::create( const PhysicsSoftBodyDesc& desc, JPH::ObjectLayer objectLayer )
    {
        // 같은 값의 바디가 살아 있으면 구속 짓기 · 최적화를 다시 하지 않고 그 한 벌을 나눠 쓴다. Jolt 는 공유 설정을 읽기만 하고 여러 바디가 나눠 쓰게 지었다
        // (5.7.0 `SoftBodySharedSettings` 클래스 주석: "can be shared between multiple soft bodies", https://github.com/jrouwe/JoltPhysics/blob/v5.7.0/Jolt/Physics/SoftBody/SoftBodySharedSettings.h).
        JPH::Ref<JPH::SoftBodySharedSettings> pShared      = findSharedSettings( desc );
        const bool                            bNewSettings = pShared.GetPtr() == nullptr;
        if ( bNewSettings )
            pShared = JoltSoftBodyManagerInternal::makeSharedSettings( desc );

        JPH::SoftBodyCreationSettings settings{ pShared, JoltUtil::toJolt( desc._position ), JoltUtil::toJolt( desc._rotation ), objectLayer };
        settings.mNumIterations  = desc._iterationCount;
        settings.mLinearDamping  = desc._linearDamping;
        settings.mFriction       = desc._friction;
        settings.mGravityFactor  = desc._gravityFactor;
        settings.mVertexRadius   = desc._vertexRadius;
        settings.mUpdatePosition = false;
        const JPH::BodyID bodyID = _system.GetBodyInterface().CreateAndAddSoftBody( settings, JPH::EActivation::Activate );
        if ( bodyID.IsInvalid() )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.SoftBodyCouldNot", "Soft body could not be created (body limit)" );
            return PhysicsSoftBodyHandle{};
        }
        // 바디를 만든 뒤에 넣는다 — 만들지 못하는 동안 프레임마다 다른 뼈 자세로 지은 설정이 쌓이지 않게.
        if ( bNewSettings )
            _listSharedSettings.push_back( SharedSettingsEntry{ static_cast<const PhysicsSoftBodySharedDesc&>( desc ), pShared } );

        Record record;
        record._bodyID           = bodyID;
        record._userData         = desc._userData;
        record._listPinnedVertex = desc._listPinnedVertex;
        record._listPinnedRestLocal.reserve( desc._listPinnedVertex.size() );
        for ( const uint32 vertexIndex : desc._listPinnedVertex )
        {
            record._listPinnedRestLocal.push_back( desc._listVertex[vertexIndex] );
        }
        record._jointCount  = desc._listSkinnedVertex.empty() ? 0u : static_cast<uint32>( desc._listInverseBind.size() );
        record._vertexCount = static_cast<uint32>( desc._listVertex.size() );
        _vertexCount += record._vertexCount;
        return PhysicsSoftBodyHandle::fromSlot( _softBodies.insert( std::move( record ) ) );
    }

    JPH::Ref<JPH::SoftBodySharedSettings> JoltSoftBodyManager::findSharedSettings( const PhysicsSoftBodySharedDesc& desc ) const
    {
        for ( const SharedSettingsEntry& entry : _listSharedSettings )
        {
            if ( entry._desc.isBitwiseEqual( desc ) )
                return entry._pSettings;
        }
        return nullptr;
    }

    void JoltSoftBodyManager::remove( const Record& record )
    {
        JPH::BodyInterface& bodyInterface = _system.GetBodyInterface();
        bodyInterface.RemoveBody( record._bodyID );
        bodyInterface.DestroyBody( record._bodyID );
    }

    void JoltSoftBodyManager::destroy( PhysicsSoftBodyHandle softBody )
    {
        Record record;
        if ( _softBodies.take( softBody.getSlot(), record ) == false )
            return;
        _vertexCount -= record._vertexCount;
        // 천에 얹혀 잠든 강체가 공중에 남지 않게 한다. 씬 전체 비우기(`clear`)는 깨울 바디가 남지 않아 부르지 않는다.
        JoltUtil::wakeBodiesTouching( _system, record._bodyID );
        remove( record );
        // 참조가 이 목록 하나뿐인 설정은 쓰는 바디가 없다(Jolt 는 `DestroyBody` 에서 바디의 참조를 놓는다).
        VectorUtil::removeIf( _listSharedSettings, []( const SharedSettingsEntry& entry )
        { return entry._pSettings->GetRefCount() == 1; } );
    }

    bool JoltSoftBodyManager::isValid( PhysicsSoftBodyHandle softBody ) const
    {
        return _softBodies.find( softBody.getSlot() ) != nullptr;
    }

    bool JoltSoftBodyManager::tryGetVertices( PhysicsSoftBodyHandle softBody, vector<float3>& outListPosition ) const
    {
        outListPosition.clear();
        const Record* pRecord = _softBodies.find( softBody.getSlot() );
        if ( pRecord == nullptr )
            return false;
        JPH::BodyLockRead lock( _system.GetBodyLockInterface(), pRecord->_bodyID );
        if ( lock.Succeeded() == false )
            return false;
        const JPH::Body&                     body      = lock.GetBody();
        const JPH::SoftBodyMotionProperties* pMotion   = JoltSoftBodyManagerInternal::getMotion( body );
        const JPH::RMat44                    transform = body.GetCenterOfMassTransform();
        outListPosition.reserve( pMotion->GetVertices().size() );
        for ( const JPH::SoftBodyVertex& vertex : pMotion->GetVertices() )
        {
            outListPosition.push_back( JoltUtil::toEngine( JPH::Vec3( transform * vertex.mPosition ) ) );
        }
        return true;
    }

    void JoltSoftBodyManager::setPinnedTransform( PhysicsSoftBodyHandle softBody, const float3& position, const quaternion& rotation )
    {
        const Record* pRecord = _softBodies.find( softBody.getSlot() );
        if ( pRecord == nullptr || pRecord->_listPinnedVertex.empty() )
            return;
        {
            JPH::BodyLockWrite lock( _system.GetBodyLockInterface(), pRecord->_bodyID );
            if ( lock.Succeeded() == false )
                return;
            JPH::Body&                     body    = lock.GetBody();
            JPH::SoftBodyMotionProperties* pMotion = JoltSoftBodyManagerInternal::getMotion( body );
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

    void JoltSoftBodyManager::setSkinningPose( PhysicsSoftBodyHandle softBody, const vector<float4x4>& listJointWorld, bool bHardSkinAll )
    {
        const Record* pRecord = _softBodies.find( softBody.getSlot() );
        if ( pRecord == nullptr )
            return;
        if ( pRecord->_jointCount == 0 || listJointWorld.size() != pRecord->_jointCount )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.SoftBodySkinningPose", "Soft body skinning pose has %# joints, the body expects %#", listJointWorld.size(), pRecord->_jointCount );
            return;
        }
        {
            JPH::BodyLockWrite lock( _system.GetBodyLockInterface(), pRecord->_bodyID );
            if ( lock.Succeeded() == false )
                return;
            JPH::Body&                     body    = lock.GetBody();
            JPH::SoftBodyMotionProperties* pMotion = JoltSoftBodyManagerInternal::getMotion( body );
            // Jolt 는 뼈 행렬을 질량 중심 변환 기준으로 받는다 — 월드 뼈를 그 역으로 옮긴다.
            const JPH::RMat44 centerOfMass = body.GetCenterOfMassTransform();
            const JPH::Mat44  worldToBody  = centerOfMass.InversedRotationTranslation().ToMat44();
            _listJointScratch.clear();
            for ( const float4x4& jointWorld : listJointWorld )
            {
                _listJointScratch.push_back( worldToBody * JoltSoftBodyManagerInternal::toJoltMatrix( jointWorld ) );
            }
            pMotion->SkinVertices( centerOfMass, _listJointScratch.data(), static_cast<JPH::uint>( _listJointScratch.size() ), bHardSkinAll, _tempAllocator );
        }
        _system.GetBodyInterface().ActivateBody( pRecord->_bodyID );
    }

    void JoltSoftBodyManager::setIterationCount( PhysicsSoftBodyHandle softBody, uint32 iterationCount )
    {
        const Record* pRecord = _softBodies.find( softBody.getSlot() );
        if ( pRecord == nullptr || iterationCount == 0 )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.SoftBodyIterationCount", "Soft body iteration count %# is not 1 or more, or the handle is stale", iterationCount );
            return;
        }
        JPH::BodyLockWrite lock( _system.GetBodyLockInterface(), pRecord->_bodyID );
        if ( lock.Succeeded() == false )
            return;
        JoltSoftBodyManagerInternal::getMotion( lock.GetBody() )->SetNumIterations( iterationCount ); // 다음 스텝부터다
    }

    void JoltSoftBodyManager::setGravityFactor( PhysicsSoftBodyHandle softBody, float32 factor )
    {
        const Record* pRecord = _softBodies.find( softBody.getSlot() );
        if ( pRecord == nullptr )
            return;
        {
            JPH::BodyLockWrite lock( _system.GetBodyLockInterface(), pRecord->_bodyID );
            if ( lock.Succeeded() == false )
                return;
            JPH::SoftBodyMotionProperties* pMotion = JoltSoftBodyManagerInternal::getMotion( lock.GetBody() );
            if ( MathUtil::abs( pMotion->GetGravityFactor() - factor ) <= MathUtil::kEpsilon )
                return; // 걸음마다 불린다 — 그대로면 자는 천을 깨우지 않는다
            pMotion->SetGravityFactor( factor );
        }
        _system.GetBodyInterface().ActivateBody( pRecord->_bodyID );
    }

    void JoltSoftBodyManager::applyWind( PhysicsSoftBodyHandle softBody, const float3& windVelocity, float32 dragDensity, float32 seconds )
    {
        const Record* pRecord = _softBodies.find( softBody.getSlot() );
        if ( pRecord == nullptr )
            return;
        {
            JPH::BodyLockWrite lock( _system.GetBodyLockInterface(), pRecord->_bodyID );
            if ( lock.Succeeded() == false )
                return;
            JPH::Body&                     body    = lock.GetBody();
            JPH::SoftBodyMotionProperties* pMotion = JoltSoftBodyManagerInternal::getMotion( body );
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
                const JPH::Vec3 relative    = wind - ( vertexA.mVelocity + vertexB.mVelocity + vertexC.mVelocity ) * JoltSoftBodyManagerInternal::kFaceVertexShare;
                const float32   normalSpeed = relative.Dot( normal );
                const float3    force       = JoltUtil::toEngine( normal * ( 0.5f * dragDensity * area * MathUtil::abs( normalSpeed ) * normalSpeed * JoltSoftBodyManagerInternal::kFaceVertexShare ) );
                for ( const JPH::uint32 vertexIndex : face.mVertex )
                {
                    _listWindForce[vertexIndex] += force;
                }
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

    void JoltSoftBodyManager::drawDebug( IPhysicsDebugRenderer& renderer ) const
    {
        const float4 kSoftBodyColor{ 0.3f, 0.9f, 0.9f, 1.0f };
        _softBodies.forEachHandle( [&]( SlotHandle, const Record& record )
        {
            JPH::BodyLockRead lock( _system.GetBodyLockInterface(), record._bodyID );
            if ( lock.Succeeded() == false )
                return;
            const JPH::Body&                     body      = lock.GetBody();
            const JPH::SoftBodyMotionProperties* pMotion   = JoltSoftBodyManagerInternal::getMotion( body );
            const JPH::RMat44                    transform = body.GetCenterOfMassTransform();
            for ( const JPH::SoftBodySharedSettings::Edge& edge : pMotion->GetSettings()->mEdgeConstraints )
            {
                const JPH::Vec3 from = JPH::Vec3( transform * pMotion->GetVertex( edge.mVertex[0] ).mPosition );
                const JPH::Vec3 to   = JPH::Vec3( transform * pMotion->GetVertex( edge.mVertex[1] ).mPosition );
                renderer.drawLine( JoltUtil::toEngine( from ), JoltUtil::toEngine( to ), kSoftBodyColor );
            }
        } );
    }

    void JoltSoftBodyManager::applyWorldOffset( const JPH::Vec3& delta )
    {
        JPH::BodyInterface& bodies = _system.GetBodyInterface();
        _softBodies.forEach( [&bodies, &delta]( Record& record )
        { bodies.SetPosition( record._bodyID, bodies.GetPosition( record._bodyID ) + delta, JPH::EActivation::DontActivate ); } );
    }

    void JoltSoftBodyManager::clear()
    {
        _softBodies.forEach( [this]( Record& record )
        { remove( record ); } );
        _softBodies.clear();
        _listSharedSettings.clear();
        _vertexCount = 0;
    }
} // namespace sw
