/**
 * @file PoseInterpolation.h
 * @brief 갱신 주기로 건너뛴 프레임의 포즈를 채웁니다(언리얼의 URO 보간). 평가한 프레임에 "지금 보이던 포즈 → 새 포즈" 를 잡고, 주기 동안 그 사이를 1/주기씩 갑니다(한 주기 늦다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/MatrixMath.h"

#include "Engine/Animation/Skeletal/Pose.h"

namespace sw
{
    /**
     * @class PoseInterpolation
     * @brief 유닛 하나의 직전 두 포즈와 그 사이의 자리입니다. 주기와 켜고 끄는 판정은 유닛이 하고 넘깁니다.
     */
    class PoseInterpolation
    {
    public:
        /** @brief 보간할 두 포즈가 있으면 true 입니다. */
        bool isReady() const { return _bReady; }
        /** @brief 잡아 둔 두 포즈를 쓰지 않게 합니다(스켈레톤 교체 · 보간 꺼짐 · 군중에서 나옴). */
        void invalidate() { _bReady = false; }
        /** @brief 평가 앞에 지금 보이던 포즈를 출발점으로 잡습니다. */
        void setStart( const Pose& shown ) { _start = shown; }
        /** @brief 평가한 포즈와 그 모델 공간을 목표로 잡습니다. 출발점과 본 수가 다르면 보간하지 않고 false 입니다. */
        [[nodiscard]] bool setTarget( const Pose& evaluated, const vector<float4x4>& listModelSpace );
        /** @brief 평가 없이 지나는 프레임 하나를 셉니다. */
        void skipFrame() { ++_skippedFrameCount; }
        /** @brief 주기 @p framePeriod(2 이상)에서 지금 프레임이 보일 포즈와 모델 공간을 냅니다. */
        void compute( const vector<int32>& listParent, uint32 framePeriod, Pose& outPose, vector<float4x4>& outListModelSpace ) const;

    private:
        Pose             _start{};                ///< 마지막 평가 때 표시하던 포즈
        Pose             _target{};               ///< 마지막으로 평가한 포즈
        vector<float4x4> _listTargetModelSpace{}; ///< `_target` 의 모델 공간 — 목표에 닿는 프레임이 다시 짓지 않고 옮긴다
        uint32           _skippedFrameCount{ 0 }; ///< 마지막 평가 뒤 지난 프레임 수
        bool             _bReady{ false };
    };
} // namespace sw
