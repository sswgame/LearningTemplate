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
     * @details 그리기만 하는 유닛은 두 모델 공간 행렬을 바로 섞는다 — 로컬 포즈 섞기와 부모 사슬 곱이 없다. 대신 도는 본은 두 자세 사이의 현을 지나 그 각의 절반의 코사인까지 짧아진다
     *          (90 도에 0.71 배, 30 도에 0.97 배). 본 길이 · 자리로 판정하는 유닛은 로컬 포즈로 섞는다.
     */
    class SW_API PoseInterpolation
    {
    public:
        /** @brief 보간할 두 포즈가 있으면 true 입니다. */
        bool isReady() const { return _bReady; }
        /** @brief 잡아 둔 두 포즈를 쓰지 않게 합니다(스켈레톤 교체 · 보간 꺼짐 · 군중에서 나옴). */
        void invalidate() { _bReady = false; }
        /** @brief 평가 앞에 지금 보이던 포즈와 그 모델 공간을 출발점으로 잡습니다. */
        void setStart( const Pose& shown, const vector<float4x4>& listModelSpace );
        /** @brief 평가한 포즈와 그 모델 공간을 목표로 잡습니다. 출발점과 본 수가 다르면 보간하지 않고 false 입니다. */
        [[nodiscard]] bool setTarget( const Pose& evaluated, const vector<float4x4>& listModelSpace );
        /** @brief 평가 없이 지나는 프레임 하나를 셉니다. */
        void skipFrame() { ++_skippedFrameCount; }
        /**
         * @brief 주기 @p framePeriod(2 이상)에서 지금 프레임이 보일 모델 공간을 냅니다.
         * @param bLocalPoseNeeded 이 프레임의 로컬 포즈나 본 길이를 읽는 쪽이 있으면 true 입니다. 로컬 포즈를 섞고 모델 공간을 그것으로 짓습니다.
         *                         false 이면 @p inoutPose 를 채우지 않을 수 있습니다(`isLocalPoseSkipped`).
         */
        void compute( const vector<int32>& listParent, uint32 framePeriod, bool bLocalPoseNeeded, Pose& inoutPose, vector<float4x4>& outListModelSpace );
        /** @brief 마지막 `compute` 가 로컬 포즈를 채우지 않았으면 true 입니다. 읽을 때 `computeLocalPose` 로 채웁니다(다음 `setStart` 전까지). */
        bool isLocalPoseSkipped() const { return _bLocalPoseSkipped; }
        /** @brief 마지막 `compute` 프레임의 로컬 포즈를 냅니다. 사이 프레임은 @p inoutPose 의 마디 비율을 그대로 둡니다(`Pose::blend`). */
        void computeLocalPose( Pose& inoutPose ) const;
        /** @brief 마지막으로 평가한 포즈입니다. */
        const Pose& getTarget() const { return _target; }
        /** @brief 마지막으로 평가한 포즈의 모델 공간입니다. */
        const vector<float4x4>& getTargetModelSpace() const { return _listTargetModelSpace; }

    private:
        /** @brief 두 모델 공간을 성분마다 섞어도 되면 true 입니다(직각 넘게 돈 본이 없다). */
        static bool canLerpModelSpace( const vector<float4x4>& listStart, const vector<float4x4>& listTarget );

    private:
        Pose             _start{};                ///< 마지막 평가 때 표시하던 포즈
        Pose             _target{};               ///< 마지막으로 평가한 포즈
        vector<float4x4> _listStartModelSpace{};  ///< 마지막 평가 때 표시하던 모델 공간
        vector<float4x4> _listTargetModelSpace{}; ///< `_target` 의 모델 공간 — 목표에 닿는 프레임이 다시 짓지 않고 옮긴다
        float32          _weight{ 1.0f };         ///< 마지막 `compute` 프레임의 자리(1 = `_target`)
        uint32           _skippedFrameCount{ 0 }; ///< 마지막 평가 뒤 지난 프레임 수
        bool             _bReady{ false };
        bool             _bModelSpaceLerpUsable{ false }; ///< 두 모델 공간을 성분마다 섞어도 된다(`setTarget` 이 정한다)
        bool             _bLocalPoseSkipped{ false };
    };
} // namespace sw
