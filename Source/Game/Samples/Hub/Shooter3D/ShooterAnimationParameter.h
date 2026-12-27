/**
 * @file ShooterAnimationParameter.h
 * @brief 사격장 애니 그래프(knight · skeleton animgraph)의 매개변수 이름과 이동 코드입니다. 플레이어 몸과 적이 같은 그래프 계약을 씁니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/Animation/AnimationPlayer.h"

namespace sw
{
    /**
     * @struct ShooterAnimationParameter
     * @brief 애니 그래프 데이터의 매개변수 · `Move` 값입니다. 키는 그래프 XML 의 `<parameters>` 가 같은 이름 · 종류로 선언한다(애니메이터가 선언과 대조한다).
     */
    struct ShooterAnimationParameter
    {
        static constexpr AnimationFloatParameter   kMove{ "Move" };     ///< 이동 코드 — 아래 kMove* 값
        static constexpr AnimationTriggerParameter kHit{ "Hit" };       ///< 맞음
        static constexpr AnimationTriggerParameter kAttack{ "Attack" }; ///< 적의 공격 시작
        static constexpr AnimationTriggerParameter kBurst{ "Burst" };   ///< 적의 연사 시작(연사가 있는 적의 그래프만 선언한다 — `ShooterEnemyComponent::_burstRange`)
        static constexpr AnimationBoolParameter    kDead{ "Dead" };     ///< 쓰러짐

        static constexpr AnimationFloatParameter kAimWeight{ "AimWeight" };     ///< 상체 겨누기 레이어 가중치(0..1) — 그래프 "layers" 의 Aim `weight_param`
        static constexpr AnimationFloatParameter kShootWeight{ "ShootWeight" }; ///< 상체 사격 레이어 가중치(0..1) — 그래프 "layers" 의 Shoot `weight_param`

        static constexpr float32 kMoveIdle     = 0.0f;
        static constexpr float32 kMoveWalk     = 1.0f;
        static constexpr float32 kMoveRun      = 2.0f;
        static constexpr float32 kMoveBackward = 3.0f;
        static constexpr float32 kMoveLeft     = 4.0f;
        static constexpr float32 kMoveRight    = 5.0f;
        static constexpr float32 kMoveAir      = 6.0f;
    };
} // namespace sw
