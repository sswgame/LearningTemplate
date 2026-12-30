#include "pch.h"

#include "Engine/Animation/Skeletal/LeaderBoneMap.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Animation/Skeletal/Pose.h"
#include "Engine/Animation/Skeletal/Skeleton.h"

namespace sw
{
    void LeaderBoneMap::refresh( const Skeleton& skeleton, const Skeleton& leaderSkeleton, const string& sourceLabel )
    {
        if ( _leaderSkeletonID == leaderSkeleton.getContentID() )
            return;
        // 리더 스켈레톤이 바뀌었을 때만 이름 표를 다시 짓는다(본 수십 개의 이름 찾기).
        _listLeaderBone.resize( skeleton.getBoneCount() );
        for ( uint32 boneIndex = 0; boneIndex < skeleton.getBoneCount(); ++boneIndex )
        {
            _listLeaderBone[boneIndex] = leaderSkeleton.findBoneIndex( skeleton.getBone( boneIndex )._name );
            // 변형이 뒤에 붙인 본(망토 · 머리카락)과 부품 스켈레톤만 리더에 없어도 된다 — 나머지는 레퍼런스에 얼어 있는 틀린 조합이다.
            const bool bMissing = _listLeaderBone[boneIndex].has_value() == false && skeleton.isAddedBone( boneIndex ) == false && skeleton.isPartial() == false && leaderSkeleton.isPartial() == false;
            if ( bMissing )
            {
                SW_LOG_ERROR_ID( "LeaderBoneMap.LeaderLacksBone", "Skeleton '%#' follows a leader without bone '%#' - the bone stays at its reference pose; add it as a variant bone or declare the skeleton partial", sourceLabel.c_str(),
                                 skeleton.getBone( boneIndex )._name.c_str() );
            }
        }
        _leaderSkeletonID = leaderSkeleton.getContentID();
    }

    void LeaderBoneMap::copyPose( const Pose& leaderPose, Pose& inoutPose ) const
    {
        // 본마다 `vector` 를 다시 읽지 않는다 — 리더 포즈는 따르는 유닛들이 함께 읽는다(검사 빌드의 접근마다 원자 연산, `Pose.cpp` 머리 주석).
        const uint32                  leaderBoneCount    = leaderPose.getBoneCount();
        const float3* const           pLeaderTranslation = leaderPose.getTranslations().data();
        const quaternion* const       pLeaderRotation    = leaderPose.getRotations().data();
        const float3* const           pLeaderScale       = leaderPose.getScales().data();
        const vector<float3>&         listLeaderSegment  = leaderPose.getSegmentScales();
        const float3* const           pLeaderSegment     = listLeaderSegment.empty() ? nullptr : listLeaderSegment.data();
        const optional<uint32>* const pLeaderBone        = _listLeaderBone.data();
        const uint32                  boneCount          = MathUtil::min( static_cast<uint32>( _listLeaderBone.size() ), inoutPose.getBoneCount() );
        float3* const                 pTranslation       = inoutPose.getTranslationData();
        quaternion* const             pRotation          = inoutPose.getRotationData();
        float3* const                 pScale             = inoutPose.getScaleData();
        for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
        {
            const optional<uint32> leaderBone = pLeaderBone[boneIndex];
            if ( leaderBone.has_value() == false || *leaderBone >= leaderBoneCount )
                continue;
            pTranslation[boneIndex] = pLeaderTranslation[*leaderBone];
            pRotation[boneIndex]    = pLeaderRotation[*leaderBone];
            pScale[boneIndex]       = pLeaderScale[*leaderBone];
            if ( pLeaderSegment != nullptr )
                inoutPose.setSegmentScale( boneIndex, pLeaderSegment[*leaderBone] );
        }
    }
} // namespace sw
