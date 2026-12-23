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
    }

    bool CharacterPoseUtil::copyUnitPose( const SkeletalMeshComponent& skeletalMesh, CharacterBoneArray& inoutBones )
    {
        const Skeleton& skeleton  = skeletalMesh.getSkeleton();
        const uint32    boneCount = skeleton.getBoneCount();
        // 본 수와 루트 이름이 같은 다른 리그가 흔하다. 이름 · 부모를 모두 대조한다(해시 이름이라 본마다 정수 비교 둘)
        bool bSameShape = inoutBones.getBoneCount() == boneCount;
        for ( uint32 boneIndex = 0; bSameShape && boneIndex < boneCount; ++boneIndex )
        {
            const SkeletonBone& bone = skeleton.getBone( boneIndex );
            bSameShape               = inoutBones._listName[boneIndex] == bone._name && inoutBones._listParent[boneIndex] == bone._parentIndex;
        }
        if ( bSameShape == false )
            makeBindBones( skeleton, inoutBones );
        const span<const float4x4> listModel = skeletalMesh.getModelSpaceTransforms();
        if ( listModel.size() != static_cast<size_t>( boneCount ) )
            return false;
        for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
        {
            inoutBones._listModel[boneIndex] = listModel[boneIndex];
        }
        return true;
    }
} // namespace sw
