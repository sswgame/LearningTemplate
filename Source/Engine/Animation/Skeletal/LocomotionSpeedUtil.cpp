#include "pch.h"

#include "Engine/Animation/Skeletal/LocomotionSpeedUtil.h"

#include "Core/Base/Constants.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/Skeletal/Pose.h"
#include "Engine/Animation/Skeletal/Skeleton.h"

namespace sw
{
    float32 LocomotionSpeedUtil::computeFootSpeed( const AnimationClip& clip, const Skeleton& skeleton, const hashed_string& leftFoot, const hashed_string& rightFoot,
                                                   uint32 sampleCount )
    {
        const optional<uint32> leftBone  = skeleton.findBoneIndex( leftFoot );
        const optional<uint32> rightBone = skeleton.findBoneIndex( rightFoot );
        if ( leftBone.has_value() == false || rightBone.has_value() == false )
        {
            SW_LOG_ERROR_ID( "LocomotionSpeed.FootBoneNotInSkeleton", "Clip '%#': foot bone '%#' or '%#' is not in the skeleton - the foot speed is not measured", clip.getName().c_str(), leftFoot.c_str(),
                             rightFoot.c_str() );
            return 0.0f;
        }
        const float32 duration             = clip.getPlayLength();
        const bool    bInvalidFootSampling = sampleCount < 2 || duration <= 0.0f;
        if ( bInvalidFootSampling )
            return 0.0f;

        vector<optional<uint32>> trackToBone;
        (void)clip.makeTrackToBoneMap( skeleton, trackToBone ); // 오류는 함수가 남겼고 있는 본은 쓴다
        Pose             pose;
        Pose             scratchTrackPose;
        vector<float4x4> models;
        const float32    step             = duration / static_cast<float32>( sampleCount - 1 );
        float32          plantedDistance  = 0.0f;
        float32          plantedSeconds   = 0.0f;
        float3           previousPosition = float3{};
        optional<uint32> previousPlantBone{};
        for ( uint32 sampleIndex = 0; sampleIndex < sampleCount; ++sampleIndex )
        {
            pose.setToReference( skeleton );
            if ( clip.samplePose( skeleton, step * static_cast<float32>( sampleIndex ), trackToBone, pose, scratchTrackPose, true ) == false )
                return 0.0f;
            pose.computeModelSpace( skeleton.getParentIndices(), models );
            const float3 leftPosition  = models[*leftBone].getTranslation();
            const float3 rightPosition = models[*rightBone].getTranslation();
            const bool   bLeftPlanted  = leftPosition._y <= rightPosition._y;
            const uint32 plantBone     = bLeftPlanted ? *leftBone : *rightBone;
            const float3 plantPosition = bLeftPlanted ? leftPosition : rightPosition;
            if ( previousPlantBone == plantBone )
            {
                const float32 deltaX = plantPosition._x - previousPosition._x;
                const float32 deltaZ = plantPosition._z - previousPosition._z;
                plantedDistance += MathUtil::sqrt( deltaX * deltaX + deltaZ * deltaZ );
                plantedSeconds += step;
            }
            previousPlantBone = plantBone;
            previousPosition  = plantPosition;
        }
        return ( plantedSeconds > 0.0f ) ? plantedDistance / plantedSeconds : 0.0f;
    }

    float32 LocomotionSpeedUtil::computeLegLengthRatio( const Skeleton& skeleton, const vector<float4x4>& models, const hashed_string& leftFoot, const hashed_string& rightFoot )
    {
        const vector<int32>&    parents    = skeleton.getParentIndices();
        const vector<float4x4>& references = skeleton.getReferenceModel(); // 매 프레임 부르는 길이라 레퍼런스 포즈를 다시 만들지 않는다
        const auto              legLength  = []( const vector<float4x4>& transforms, uint32 foot, uint32 knee, uint32 hip )
        {
            const float3 footPosition = transforms[foot].getTranslation();
            const float3 kneePosition = transforms[knee].getTranslation();
            return ( kneePosition - transforms[hip].getTranslation() ).getLength() + ( footPosition - kneePosition ).getLength();
        };
        float32             ratioSum = 0.0f;
        uint32              legCount = 0;
        const hashed_string feet[]   = { leftFoot, rightFoot };
        for ( const hashed_string& footName : feet )
        {
            const optional<uint32> foot = skeleton.findBoneIndex( footName );
            const int32            knee = foot.has_value() ? parents[*foot] : static_cast<int32>( constant::invalid_index::kInt32 );
            const int32            hip  = knee != constant::invalid_index::kInt32 ? parents[static_cast<uint32>( knee )] : static_cast<int32>( constant::invalid_index::kInt32 );
            if ( hip == constant::invalid_index::kInt32 || *foot >= models.size() ) // 루트 가까이의 발(조상 둘이 없다) · 아직 포즈가 없는 유닛
                continue;
            const float32 referenceLength = legLength( references, *foot, static_cast<uint32>( knee ), static_cast<uint32>( hip ) );
            if ( referenceLength <= MathUtil::kEpsilon )
                continue;
            ratioSum += legLength( models, *foot, static_cast<uint32>( knee ), static_cast<uint32>( hip ) ) / referenceLength;
            ++legCount;
        }
        return legCount > 0 ? ratioSum / static_cast<float32>( legCount ) : 1.0f;
    }

    float32 LocomotionSpeedUtil::computePlayRate( float32 moveSpeed, float32 clipFootSpeed, float32 minRate, float32 maxRate )
    {
        if ( clipFootSpeed <= MathUtil::kEpsilon )
            return 1.0f;
        return MathUtil::clamp( moveSpeed / clipFootSpeed, minRate, maxRate );
    }

    float32 LocomotionSpeedUtil::computeStrideScale( float32 moveSpeed, float32 clipFootSpeed, float32 playRate )
    {
        const float32 playedFootSpeed = clipFootSpeed * playRate;
        if ( playedFootSpeed <= MathUtil::kEpsilon )
            return 1.0f;
        return moveSpeed / playedFootSpeed;
    }
} // namespace sw
