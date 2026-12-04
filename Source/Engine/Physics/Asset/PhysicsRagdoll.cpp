#include "pch.h"

#include "Engine/Physics/Asset/PhysicsRagdoll.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Physics/Asset/PhysicsAsset.h"
#include "Engine/Physics/IPhysicsScene.h"
#include "Engine/Physics/PhysicsSettings.h"

namespace sw
{
    namespace
    {
        struct PhysicsRagdollInternal
        {
            /** @brief 행렬의 위치와 회전을 구합니다(배율은 버립니다). */
            static void decomposePose( const float4x4& matrix, float3& outPosition, quaternion& outRotation )
            {
                float3 scale{};
                if ( matrix.decomposeLossy( scale, outRotation, outPosition ) == false )
                {
                    outPosition = matrix.getTranslation();
                    outRotation = quaternion{};
                }
                outRotation = outRotation.normalize();
            }

            static bool isSkeletonValid( const PhysicsSkeletonView& skeleton )
            {
                const size_t boneCount = skeleton._listBoneName.size();
                if ( skeleton._listParentIndex.size() != boneCount || skeleton._listModelSpaceBone.size() != boneCount )
                {
                    SW_LOG_ERROR_ID( "PhysicsRagdoll.RagdollSkeletonArraysDiffer", "Ragdoll skeleton arrays differ in length (names %#, parents %#, matrices %#)", boneCount, skeleton._listParentIndex.size(),
                                     skeleton._listModelSpaceBone.size() );
                    return false;
                }
                for ( size_t boneIndex = 0; boneIndex < boneCount; ++boneIndex )
                {
                    const int32 parent = skeleton._listParentIndex[boneIndex];
                    if ( parent >= static_cast<int32>( boneIndex ) || parent < -1 )
                    {
                        SW_LOG_ERROR_ID( "PhysicsRagdoll.RagdollSkeletonBoneParent", "Ragdoll skeleton bone %# has parent %# - parents must come before their children", boneIndex, parent );
                        return false;
                    }
                }
                return true;
            }

            /** @brief 바디 @p bone 의 충돌 프로필 이름 @p layerName 의 레이어 번호입니다. 설정이 없거나 이름이 비었거나 표에 없으면 오류를 남기고 없음이다(첫 프로필로 대신하지 않는다). */
            static optional<uint8> resolveLayer( const PhysicsRagdollParams& params, const hashed_string& bone, const hashed_string& layerName )
            {
                if ( params._pSettings == nullptr )
                {
                    SW_LOG_ERROR_ID( "PhysicsRagdoll.RagdollWithoutSettings", "래그돌: 물리 설정 없이 바디 '%#' 의 충돌 프로필을 풀 수 없다 - 래그돌을 만들지 않는다", bone.c_str() );
                    return nullopt;
                }
                if ( layerName.empty() )
                {
                    SW_LOG_ERROR_ID( "PhysicsRagdoll.RagdollLayerEmpty", "래그돌: 바디 '%#' 의 충돌 프로필 이름이 비었다(바디 _layer 도 에셋 _defaultLayer 도 없다) - 래그돌을 만들지 않는다", bone.c_str() );
                    return nullopt;
                }
                const optional<uint8> layer = params._pSettings->findLayerIndex( layerName );
                if ( layer.has_value() == false )
                    SW_LOG_ERROR_ID( "PhysicsRagdoll.RagdollLayerUnknown", "래그돌: 바디 '%#' 의 충돌 프로필 '%#' 이 물리 설정에 없다 - 래그돌을 만들지 않는다", bone.c_str(), layerName.c_str() );
                return layer;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    optional<uint32> PhysicsRagdoll::findBodyIndex( PhysicsBodyHandle body ) const
    {
        return VectorUtil::findIndex<uint32>( _listBody, body );
    }

    bool PhysicsRagdoll::create( IPhysicsScene3D& scene, const PhysicsAsset& asset, const PhysicsSkeletonView& skeleton, const float4x4& worldFromModel,
                                 const PhysicsRagdollParams& params, PhysicsRagdoll& outRagdoll )
    {
        outRagdoll = PhysicsRagdoll{};
        if ( PhysicsRagdollInternal::isSkeletonValid( skeleton ) == false || asset.validateAgainstSkeleton( skeleton._listBoneName, "ragdoll" ) == false )
            return false;

        const size_t boneCount = skeleton._listBoneName.size();
        const size_t bodyCount = asset._listBody.size();
        outRagdoll._listBodyOfBone.assign( boneCount, nullopt );
        outRagdoll._listBoneIndex.assign( bodyCount, -1 );
        for ( size_t bodyIndex = 0; bodyIndex < bodyCount; ++bodyIndex )
        {
            for ( size_t boneIndex = 0; boneIndex < boneCount; ++boneIndex )
            {
                if ( skeleton._listBoneName[boneIndex] == asset._listBody[bodyIndex]._bone )
                {
                    outRagdoll._listBoneIndex[bodyIndex]  = static_cast<int32>( boneIndex );
                    outRagdoll._listBodyOfBone[boneIndex] = static_cast<uint32>( bodyIndex );
                    break;
                }
            }
        }

        // 바디는 뼈의 월드 자세에 한 번에 넣는다. 셰이프는 뼈 로컬이라 바디의 좌표계가 곧 뼈의 좌표계다.
        vector<PhysicsBodyDesc3D> listDesc( bodyCount );
        for ( size_t bodyIndex = 0; bodyIndex < bodyCount; ++bodyIndex )
        {
            const PhysicsAssetBodyDef& body  = asset._listBody[bodyIndex];
            const optional<uint8>      layer = PhysicsRagdollInternal::resolveLayer( params, body._bone, body._layer.empty() ? asset._defaultLayer : body._layer );
            if ( layer.has_value() == false )
            {
                outRagdoll = PhysicsRagdoll{}; // 아직 바디를 만들지 않았다 — 뼈 대응만 비운다
                return false;
            }
            const int32        boneIndex = outRagdoll._listBoneIndex[bodyIndex];
            PhysicsBodyDesc3D& desc      = listDesc[bodyIndex];
            PhysicsRagdollInternal::decomposePose( skeleton._listModelSpaceBone[static_cast<size_t>( boneIndex )] * worldFromModel, desc._position, desc._rotation );
            desc._listShape        = body._listShape;
            desc._userData         = params._userData;
            desc._material         = body._material;
            desc._mass             = body._mass;
            desc._type             = params._bodyType;
            desc._layer            = *layer;
            desc._bAllowTypeChange = true;
        }
        scene.createBodies( span<const PhysicsBodyDesc3D>{ listDesc.data(), listDesc.size() }, outRagdoll._listBody );
        for ( const PhysicsBodyHandle& body : outRagdoll._listBody )
        {
            if ( body.isValid() == false )
            {
                SW_LOG_ERROR_ID( "PhysicsRagdoll.RagdollBodyCouldNot", "Ragdoll: a body could not be created - nothing is kept" );
                destroy( scene, outRagdoll );
                return false;
            }
        }

        // 관절은 부모 체인에서 가장 가까운 바디가 있는 뼈와 연결한다. 위치는 이 뼈의 원점이고, 축은 뼈 로컬 축을 월드로 돌린 것이다.
        outRagdoll._listParentBody.assign( bodyCount, nullopt );
        outRagdoll._listJoint.assign( bodyCount, PhysicsJointHandle{} );
        for ( size_t bodyIndex = 0; bodyIndex < bodyCount; ++bodyIndex )
        {
            int32 parentBone = skeleton._listParentIndex[static_cast<size_t>( outRagdoll._listBoneIndex[bodyIndex] )];
            while ( parentBone >= 0 && outRagdoll._listBodyOfBone[static_cast<size_t>( parentBone )].has_value() == false )
            {
                parentBone = skeleton._listParentIndex[static_cast<size_t>( parentBone )];
            }
            if ( parentBone < 0 )
                continue; // 스켈레톤 부모 번호는 저장 데이터의 -1(루트)이다
            outRagdoll._listParentBody[bodyIndex] = outRagdoll._listBodyOfBone[static_cast<size_t>( parentBone )];

            const PhysicsAssetJointDef& joint = asset._listBody[bodyIndex]._joint;
            float3                      position{};
            quaternion                  rotation{};
            PhysicsRagdollInternal::decomposePose( skeleton._listModelSpaceBone[static_cast<size_t>( outRagdoll._listBoneIndex[bodyIndex] )] * worldFromModel, position,
                                                   rotation );
            PhysicsJointDesc3D desc;
            desc._bodyA                      = outRagdoll._listBody[*outRagdoll._listParentBody[bodyIndex]];
            desc._bodyB                      = outRagdoll._listBody[bodyIndex];
            desc._anchor                     = position;
            desc._anchorB                    = position;
            desc._axis                       = float3::transform( joint._twistAxis, rotation ).normalize();
            desc._normalAxis                 = float3::transform( joint._normalAxis, rotation ).normalize();
            desc._minLimit                   = joint._twistMin.radians();
            desc._maxLimit                   = joint._twistMax.radians();
            desc._swingLimitNormal           = joint._swingLimitNormal.radians();
            desc._swingLimitPlane            = joint._swingLimitPlane.radians();
            desc._type                       = joint._type;
            desc._bLimitsEnabled             = true;
            desc._bCollideConnectedBodies    = asset._bCollideJointedBodies;
            outRagdoll._listJoint[bodyIndex] = scene.createJoint( desc );
        }

        for ( const PhysicsAssetPairDef& pair : asset._listDisabledPair )
        {
            const optional<uint32> bodyA = asset.findBodyIndex( pair._boneA );
            const optional<uint32> bodyB = asset.findBodyIndex( pair._boneB );
            if ( bodyA.has_value() == false || bodyB.has_value() == false )
            {
                // 검증(`PhysicsAsset::validate`)을 거치지 않은 에셋이다 — 그 쌍만 알리고 건너뛴다(나머지 래그돌은 맞다).
                SW_LOG_ERROR_ID( "PhysicsRagdoll.DisabledPairNamesBone", "Ragdoll: disabled pair '%#' - '%#' names a bone without a body - the pair is skipped", pair._boneA.c_str(), pair._boneB.c_str() );
                continue;
            }
            scene.setPairCollision( outRagdoll._listBody[*bodyA], outRagdoll._listBody[*bodyB], false );
        }
        return true;
    }

    void PhysicsRagdoll::destroy( IPhysicsScene3D& scene, PhysicsRagdoll& inoutRagdoll )
    {
        // 바디를 지우면 붙은 관절도 지워진다.
        vector<PhysicsBodyHandle> listValid;
        for ( const PhysicsBodyHandle& body : inoutRagdoll._listBody )
        {
            if ( body.isValid() )
                listValid.push_back( body );
        }
        scene.destroyBodies( span<const PhysicsBodyHandle>{ listValid.data(), listValid.size() } );
        inoutRagdoll = PhysicsRagdoll{};
    }

    void PhysicsRagdoll::setBodyType( IPhysicsScene3D& scene, const PhysicsRagdoll& ragdoll, PhysicsBodyType type )
    {
        for ( const PhysicsBodyHandle& body : ragdoll._listBody )
        {
            scene.setBodyType( body, type );
        }
    }

    void PhysicsRagdoll::driveToPose( IPhysicsScene3D& scene, const PhysicsRagdoll& ragdoll, const PhysicsSkeletonView& skeleton, const float4x4& worldFromModel,
                                      float32 deltaTime )
    {
        for ( size_t bodyIndex = 0; bodyIndex < ragdoll._listBody.size(); ++bodyIndex )
        {
            const size_t boneIndex = static_cast<size_t>( ragdoll._listBoneIndex[bodyIndex] );
            if ( boneIndex >= skeleton._listModelSpaceBone.size() )
                continue;
            float3     position{};
            quaternion rotation{};
            PhysicsRagdollInternal::decomposePose( skeleton._listModelSpaceBone[boneIndex] * worldFromModel, position, rotation );
            const PhysicsBodyHandle body = ragdoll._listBody[bodyIndex];
            if ( scene.isBodyEnabled( body ) == false )
                continue; // 시뮬레이션에서 뺀 바디(잘려 나간 영역)는 움직이지 않는다
            if ( deltaTime > 0.0f && scene.getBodyType( body ) == PhysicsBodyType::Kinematic )
                scene.moveKinematic( body, position, rotation, deltaTime );
            else
                scene.setBodyTransform( body, position, rotation );
        }
    }

    void PhysicsRagdoll::driveToPoseWithMotors( IPhysicsScene3D& scene, const PhysicsAsset& asset, const PhysicsRagdoll& ragdoll, const PhysicsSkeletonView& skeleton,
                                                const float4x4& worldFromModel, float32 maxTorque )
    {
        const bool bAssetMismatch = asset._listBody.size() != ragdoll._listBody.size() || ragdoll._listJoint.size() != ragdoll._listBody.size();
        if ( bAssetMismatch )
        {
            SW_LOG_ERROR_ID( "PhysicsRagdoll.DriveToPoseWithMotorsAssetRagdollDisagree", "driveToPoseWithMotors: the asset and the ragdoll disagree on the body count" );
            return;
        }
        for ( size_t bodyIndex = 0; bodyIndex < ragdoll._listBody.size(); ++bodyIndex )
        {
            const optional<uint32>& parentBody = ragdoll._listParentBody[bodyIndex];
            const bool              bDriven    = parentBody.has_value() && ragdoll._listJoint[bodyIndex].isValid() && asset._listBody[bodyIndex]._joint._type == PhysicsJointType::Cone;
            if ( bDriven == false )
                continue; // 루트 · Cone 이 아닌 관절은 모터가 없다(파일 머리말)
            const size_t boneIndex       = static_cast<size_t>( ragdoll._listBoneIndex[bodyIndex] );
            const size_t parentBoneIndex = static_cast<size_t>( ragdoll._listBoneIndex[*parentBody] );
            if ( boneIndex >= skeleton._listModelSpaceBone.size() || parentBoneIndex >= skeleton._listModelSpaceBone.size() )
                continue;
            // 바디의 좌표계가 곧 뼈의 좌표계다(`create`) — 두 뼈의 월드 자세가 두 바디의 목표 자세다.
            float3     parentPosition{};
            quaternion parentRotation{};
            float3     childPosition{};
            quaternion childRotation{};
            PhysicsRagdollInternal::decomposePose( skeleton._listModelSpaceBone[parentBoneIndex] * worldFromModel, parentPosition, parentRotation );
            PhysicsRagdollInternal::decomposePose( skeleton._listModelSpaceBone[boneIndex] * worldFromModel, childPosition, childRotation );
            scene.driveJointToRotation( ragdoll._listJoint[bodyIndex], parentRotation, childRotation, maxTorque );
        }
    }

    void PhysicsRagdoll::readBoneTransforms( const IPhysicsScene3D& scene, const PhysicsRagdoll& ragdoll, const PhysicsSkeletonView& skeleton,
                                             const float4x4& worldFromModel, span<float4x4> outListModelSpaceBone )
    {
        const size_t boneCount              = skeleton._listModelSpaceBone.size();
        const bool   bBoneCountDisagreement = outListModelSpaceBone.size() < boneCount || skeleton._listParentIndex.size() != boneCount || ragdoll._listBodyOfBone.size() != boneCount;
        if ( bBoneCountDisagreement )
        {
            SW_LOG_ERROR_ID( "PhysicsRagdoll.ReadBoneTransformsOutputSkeletonRagdoll", "readBoneTransforms: the output, the skeleton and the ragdoll disagree on the bone count" );
            return;
        }
        const float4x4 modelFromWorld = worldFromModel.inverse();
        for ( size_t boneIndex = 0; boneIndex < boneCount; ++boneIndex )
        {
            const float4x4&         inputModel = skeleton._listModelSpaceBone[boneIndex];
            const int32             parent     = skeleton._listParentIndex[boneIndex];
            const optional<uint32>& bodyIndex  = ragdoll._listBodyOfBone[boneIndex];
            float3                  position{};
            quaternion              rotation{};
            if ( bodyIndex.has_value() && scene.getBodyTransform( ragdoll._listBody[*bodyIndex], position, rotation ) )
            {
                float3     inputScale{};
                quaternion inputRotation{};
                float3     inputPosition{};
                if ( inputModel.decomposeLossy( inputScale, inputRotation, inputPosition ) == false )
                    inputScale = float3{ 1.0f, 1.0f, 1.0f };
                float3     modelPosition{};
                quaternion modelRotation{};
                PhysicsRagdollInternal::decomposePose( float4x4::makeTrs( position, rotation, float3{ 1.0f, 1.0f, 1.0f } ) * modelFromWorld, modelPosition, modelRotation );
                outListModelSpaceBone[boneIndex] = float4x4::makeTrs( modelPosition, modelRotation, inputScale );
                continue;
            }
            if ( parent < 0 )
            {
                outListModelSpaceBone[boneIndex] = inputModel;
                continue;
            }
            // 바디 없는 뼈는 입력 포즈의 부모 상대 변환을 새 부모 위에 놓는다.
            const float4x4 local             = inputModel * skeleton._listModelSpaceBone[static_cast<size_t>( parent )].inverse();
            outListModelSpaceBone[boneIndex] = local * outListModelSpaceBone[static_cast<size_t>( parent )];
        }
    }
} // namespace sw
