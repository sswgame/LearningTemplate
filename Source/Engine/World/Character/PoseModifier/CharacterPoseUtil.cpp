#include "pch.h"

#include "Engine/World/Character/PoseModifier/CharacterPoseUtil.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/World/Character/Fit/AppearanceGeometry.h"

namespace sw
{
    void CharacterPoseUtil::makeBindBones( const Skeleton& skeleton, CharacterBoneArray& outBones )
    {
        outBones = CharacterBoneArray{};
        for ( uint32 boneIndex = 0; boneIndex < skeleton.getBoneCount(); ++boneIndex )
        {
            const SkeletonBone& bone = skeleton.getBone( boneIndex );
            // 부모가 앞에 있으므로 붙이면서 모델 슬롯도 쌓인다.
            (void)outBones.addBone( bone._name, bone._parentIndex, bone._referencePose.toMatrix() );
        }
        outBones._skeletonID = skeleton.getContentID();
    }

    bool CharacterPoseUtil::copyUnitPose( const SkeletalMeshComponent& skeletalMesh, CharacterBoneArray& inoutBones )
    {
        // 본 수와 루트 이름이 같은 다른 리그가 흔해 내용 토큰으로 가른다. 유닛마다 프레임마다 워커에서 도는 길이라 본마다 스켈레톤을 읽지 않는다 —
        // 스켈레톤은 유닛들이 함께 쓰고, 검사 빌드의 `vector` 접근은 원자 연산이라 워커들이 캐시 줄 하나를 두고 다툰다(`Pose.cpp` 머리 주석).
        const Skeleton& skeleton = skeletalMesh.getSkeleton();
        if ( inoutBones._skeletonID != skeleton.getContentID() )
            makeBindBones( skeleton, inoutBones );
        const vector<float4x4>& listModel = skeletalMesh.getModelSpaceTransforms();
        if ( listModel.size() != inoutBones._listModel.size() )
            return false;
        inoutBones._listModel = listModel;
        return true;
    }
} // namespace sw
