#include "pch.h"

#include "Engine/Animation/Skeletal/PoseInterpolation.h"

namespace sw
{
    bool PoseInterpolation::setTarget( const Pose& evaluated, const vector<float4x4>& listModelSpace )
    {
        _skippedFrameCount = 0;
        _bReady            = _start.getBoneCount() == evaluated.getBoneCount();
        if ( _bReady == false )
            return false;
        _target               = evaluated;
        _listTargetModelSpace = listModelSpace;
        return true;
    }

    void PoseInterpolation::compute( const vector<int32>& listParent, uint32 framePeriod, Pose& outPose, vector<float4x4>& outListModelSpace ) const
    {
        // 주기의 마지막 건너뛴 프레임은 가중치가 1 이라 답이 평가한 포즈 그대로다 — 섞지도 본마다 행렬을 다시 짓지도 않고 평가 때 구한 것을 옮긴다.
        // 주기 2 는 건너뛴 프레임이 모두 여기다. 평가한 프레임은 주기가 2 이상이라 여기 오지 않는다.
        const uint32 step = _skippedFrameCount + 1;
        if ( step >= framePeriod )
        {
            outPose           = _target;
            outListModelSpace = _listTargetModelSpace;
            return;
        }
        Pose::blend( _start, _target, static_cast<float32>( step ) / static_cast<float32>( framePeriod ), outPose );
        outPose.computeModelSpace( listParent, outListModelSpace );
    }
} // namespace sw
