#include "pch.h"

#include "Engine/Animation/Skeletal/PoseInterpolation.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    void PoseInterpolation::setStart( const Pose& shown, const vector<float4x4>& listModelSpace )
    {
        _start               = shown;
        _listStartModelSpace = listModelSpace;
    }

    bool PoseInterpolation::setTarget( const Pose& evaluated, const vector<float4x4>& listModelSpace )
    {
        _skippedFrameCount = 0;
        _bReady            = _start.getBoneCount() == evaluated.getBoneCount();
        if ( _bReady == false )
            return false;
        _target                = evaluated;
        _listTargetModelSpace  = listModelSpace;
        _bModelSpaceLerpUsable = canLerpModelSpace( _listStartModelSpace, _listTargetModelSpace );
        return true;
    }

    void PoseInterpolation::compute( const vector<int32>& listParent, uint32 framePeriod, bool bLocalPoseNeeded, Pose& inoutPose, vector<float4x4>& outListModelSpace )
    {
        // 주기의 마지막 건너뛴 프레임은 가중치가 1 이라 답이 평가한 포즈 그대로다 — 섞지도 본마다 행렬을 다시 짓지도 않고 평가 때 구한 것을 옮긴다.
        // 주기 2 는 건너뛴 프레임이 모두 여기다. 평가한 프레임은 주기가 2 이상이라 여기 오지 않는다.
        const uint32 step     = _skippedFrameCount + 1;
        const bool   bReached = step >= framePeriod;
        _weight               = bReached ? 1.0f : static_cast<float32>( step ) / static_cast<float32>( framePeriod );
        _bLocalPoseSkipped    = bLocalPoseNeeded == false && ( bReached || _bModelSpaceLerpUsable );
        if ( _bLocalPoseSkipped == false )
            computeLocalPose( inoutPose );
        if ( bReached )
        {
            outListModelSpace = _listTargetModelSpace;
        }
        else if ( _bLocalPoseSkipped )
        {
            const uint32 boneCount = static_cast<uint32>( _listTargetModelSpace.size() );
            outListModelSpace.resize( boneCount );
            const float4x4* const pStart  = _listStartModelSpace.data();
            const float4x4* const pTarget = _listTargetModelSpace.data();
            float4x4* const       pOut    = outListModelSpace.data();
            for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
            {
                pOut[boneIndex] = float4x4::lerp( pStart[boneIndex], pTarget[boneIndex], _weight );
            }
        }
        else
        {
            inoutPose.computeModelSpace( listParent, outListModelSpace );
        }
    }

    void PoseInterpolation::computeLocalPose( Pose& inoutPose ) const
    {
        if ( _weight >= 1.0f )
            inoutPose = _target;
        else
            Pose::blend( _start, _target, _weight, inoutPose );
    }

    bool PoseInterpolation::canLerpModelSpace( const vector<float4x4>& listStart, const vector<float4x4>& listTarget )
    {
        if ( listStart.size() != listTarget.size() )
            return false;
        // 행렬을 성분마다 섞으면 도는 축이 현을 따라가 짧아진다. 직각까지는 길이가 0.7 배 이상이지만 반 바퀴면 0 이 된다 — 직각을 넘은 본이 하나라도 있으면 로컬 회전으로 섞는다.
        const uint32          boneCount = static_cast<uint32>( listTarget.size() );
        const float4x4* const pStart    = listStart.data();
        const float4x4* const pTarget   = listTarget.data();
        for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
        {
            const float4x4& start  = pStart[boneIndex];
            const float4x4& target = pTarget[boneIndex];
            const float32   dotX   = start._11 * target._11 + start._12 * target._12 + start._13 * target._13;
            const float32   dotY   = start._21 * target._21 + start._22 * target._22 + start._23 * target._23;
            const float32   dotZ   = start._31 * target._31 + start._32 * target._32 + start._33 * target._33;
            if ( MathUtil::min( dotX, MathUtil::min( dotY, dotZ ) ) < 0.0f )
                return false;
        }
        return true;
    }
} // namespace sw
