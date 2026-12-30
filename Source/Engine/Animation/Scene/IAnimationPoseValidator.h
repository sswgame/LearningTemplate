/**
 * @file IAnimationPoseValidator.h
 * @brief 유닛(`SkeletalMeshComponent`)이 만든 포즈와 스킨 팔레트를 검사하는 개발 구현의 인터페이스입니다. 유닛은 단계마다 알리기만 하고 무엇을 검사하는지 모릅니다.
 * @details 거는 대상은 `EngineDevTable::_animationPose` 이고 구현은 `Dev/Engine/Animation/Scene/AnimationPoseValidator.cpp` 다. 워커 여럿이 서로 다른 유닛으로 함께 부른다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/MatrixMath.h"

namespace sw
{
    enum class AnimationPhase : uint8;

    class AnimationPhaseTask;
    class Pose;
    class SkeletalMeshComponent;

    /**
     * @class IAnimationPoseValidator
     * @brief 단계 작업의 시작 · 끝과, 정해진 포즈 · 팔레트를 받습니다.
     */
    class IAnimationPoseValidator
    {
    public:
        virtual ~IAnimationPoseValidator() = default;

        /** @brief 단계 작업 @p task 를 부르기 직전입니다. 같은 스레드가 같은 @p pose 로 `onTaskFinished` 를 부릅니다. */
        virtual void onTaskStarted( const AnimationPhaseTask& task, const Pose& pose, const vector<float32>& listMorphWeight ) const = 0;
        /** @brief 단계 작업이 끝났습니다. 짝이 되는 시작을 받지 못했으면(그 사이에 걸렸다) 견주지 않습니다. */
        virtual void onTaskFinished( AnimationPhase phase, const Pose& pose, const vector<float32>& listMorphWeight ) const = 0;
        /** @brief 단계의 작업이 모두 돌아 로컬 포즈가 정해졌습니다. @p pStage 는 로그에 적는 단계 이름입니다. */
        virtual void onPoseReady( const SkeletalMeshComponent& component, const Pose& pose, const utf8* pStage ) const = 0;
        /** @brief 스킨 팔레트(본 행렬)를 다시 구했습니다. */
        virtual void onSkinPaletteReady( const SkeletalMeshComponent& component, const vector<float4x4>& listPalette ) const = 0;
    };
} // namespace sw
