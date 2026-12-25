/**
 * @file RigIKSolver.h
 * @brief IK 풀이(2 본, FABRIK, CCD, 조준)와 관절 제한입니다. 모두 `RigPoseBuffer` 의 모델 공간 위에서 돌고, 결과를 로컬 회전으로 씁니다.
 * @details 평면(2D) 풀이는 같은 함수에 `RigSolveSpace::_bPlanar` 를 켜서 쓴다. 위치를 평면에 투영하고, 회전은 평면 법선(기본 Z) 둘레로만 생긴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class RigPoseBuffer;

    /** @brief 풀이 공간입니다. 평면이면 2D 리그(XY 평면, Z 축 회전)입니다. */
    struct RigSolveSpace
    {
        float3 _planeNormal{ 0.0f, 0.0f, 1.0f };
        uint8  _bPlanar{ SW_FALSE };

        /** @brief 평면이면 @p vector 에서 법선 성분을 뺍니다. */
        float3 projectVector( const float3& vector ) const;
        /** @brief 평면이면 @p point 를 @p origin 을 지나는 평면에 투영합니다. */
        float3 projectPoint( const float3& point, const float3& origin ) const;
    };

    /** @brief 관절 제한의 종류입니다(파일에는 이름으로 적는다 — `Cone` · `Hinge`). */
    ENUM()
    enum class RigJointLimitKind : uint8
    {
        None = 0, ///< 제한이 없다.
        Cone,     ///< 본 축의 흔들림(swing)을 원뿔 각 안으로, 비틀림(twist)을 ± 각 안으로 제한한다.
        Hinge,    ///< 한 축(본의 레퍼런스 로컬 축) 둘레 회전만 [최소, 최대] 각으로 제한한다.
    };

    /**
     * @brief 관절 하나의 제한입니다. 각은 레퍼런스 로컬 회전 기준(라디안)입니다.
     * @details 제한은 로컬 회전 = 레퍼런스 * 차이 의 차이에 겁니다. 본 축은 본에서 자식으로 가는 방향(본 자기 공간)이고 묶을 때 정합니다.
     */
    struct RigJointLimit
    {
        quaternion        _referenceRotation{};
        float3            _boneAxis{ 0.0f, 1.0f, 0.0f };
        float3            _hingeAxis{ 1.0f, 0.0f, 0.0f };
        float32           _swingLimit{ MathUtil::kPi };
        float32           _twistLimit{ MathUtil::kPi };
        float32           _minAngle{ -MathUtil::kPi };
        float32           _maxAngle{ MathUtil::kPi };
        RigJointLimitKind _type{ RigJointLimitKind::None };
    };

    /** @brief 사슬 IK 의 반복 설정입니다. */
    struct RigChainSettings
    {
        float32 _tolerance{ 0.001f };           ///< 끝이 목표에 이만큼 가까우면 멈춘다(미터).
        float32 _maxStepAngle{ MathUtil::kPi }; ///< CCD 에서 한 관절이 한 번에 돌 수 있는 최대 회전이다(라디안). 작으면 부드럽게 휜다.
        uint32  _iterationCount{ 10 };
    };

    /** @brief 2 본 IK 의 선택 값입니다. 기본값은 굽는 쪽 없음(지금 굽은 쪽만 본다) · 부드러운 펴기 끔입니다. */
    struct RigTwoBoneSettings
    {
        /**
         * @brief 가운데 관절(무릎 · 팔꿈치)이 굽는 쪽입니다(가운데 본 로컬 방향, 0 벡터면 없음). 극점이 있으면 극점이 정하고, 극점이 목표 방향과 나란해 쪽을 정하지 못할 때만 씁니다.
         * @details 극점이 없으면 지금 굽은 쪽을 지키는데, 곧게 편 사슬은 그 방향이 0 에 가까워 잡음이 정한다(theorangeduck "Simple Two Joint IK" 의 펴진 다리,
         *          ozz `IKTwoBoneJob::mid_axis` 가 푸는 문제). 이 방향을 뼈 길이의 작은 몫만큼 더해, 굽은 사슬은 지금 평면을 지키고 편 사슬 · 조금 거꾸로 꺾인 사슬은 이쪽으로 굽는다.
         *          굽은 정도는 사슬 축(뿌리 → 끝)에 대해 재므로 목표가 어느 쪽에 있어도 같다.
         */
        float3 _bendDirection{};
        /**
         * @brief 사슬 길이의 이 비율부터 목표를 부드럽게 따라갑니다(0..1, 1 이면 끔 — 끝까지 곧게 편다).
         * @details 다 펴지는 순간에는 목표가 조금만 움직여도 관절각이 크게 변해 무릎이 튄다. 이 거리부터 목표 거리를 지수로 눌러 사슬 길이에 한없이 다가가게 한다(값과 기울기가 이어진다).
         *          언리얼 Leg IK 의 Soft Percent Length, ozz `IKTwoBoneJob::soften` 자리다. 누른 만큼 끝은 목표에 못 미친다.
         *          애니메이션이 이미 편 거리(지금 뿌리 ↔ 끝)까지는 누르지 않는다 — 목표가 지금 끝 자리면 포즈가 그대로다.
         */
        float32 _softRatio{ 1.0f };
    };

    /**
     * @struct RigIKSolver
     * @brief IK 풀이 함수 모음입니다. 본 번호는 작업 포즈의 번호이고, 사슬은 루트에서 끝으로 가는 순서입니다(각 본이 다음 본의 조상입니다).
     */
    struct SW_API RigIKSolver
    {
        /** @brief FABRIK 사슬 하나의 본 수 상한입니다. 풀이가 프레임마다 힙을 할당하지 않게 스택 배열을 쓰므로, 더 긴 사슬은 읽는 쪽(리그 노드 · 리타깃)이 로드 오류로 거절한다. */
        static constexpr uint32 kMaxChainBone = 32;

        /**
         * @brief 2 본 IK(해석해)입니다. 루트, 가운데, 끝 관절이 목표에 닿도록 루트와 가운데를 돌립니다. 닿지 않으면 목표 쪽으로 곧게 뻗습니다.
         * @param pPole 굽힘 쪽을 가리키는 점(모델 공간)입니다. nullptr 이면 현재 굽은 쪽을 유지합니다(곧게 편 사슬은 `RigTwoBoneSettings::_bendDirection`).
         * @return 목표에 닿았으면(길이 안이고 부드러운 펴기가 누르지 않았으면) true 를 반환합니다.
         */
        static bool solveTwoBone( RigPoseBuffer& pose, uint32 rootBone, uint32 midBone, uint32 endBone, const float3& target, const float3* pPole,
                                  const RigTwoBoneSettings& settings, const RigSolveSpace& space );
        /** @brief FABRIK 입니다. 위치를 앞뒤로 번갈아 맞춘 뒤 회전으로 옮깁니다. 제한이 있으면 반복마다 회전을 제한하고 위치를 다시 읽습니다. 사슬은 `kMaxChainBone` 본 이하여야 합니다. */
        static bool solveFABRIK( RigPoseBuffer& pose, span<const uint32> listChainBone, const float3& target, span<const RigJointLimit> listLimit,
                                 const RigChainSettings& settings, const RigSolveSpace& space );
        /** @brief CCD 입니다. 끝에서 루트 방향으로 관절마다 끝을 목표 쪽으로 돌립니다(관절마다 제한을 바로 적용합니다). */
        static bool solveCCD( RigPoseBuffer& pose, span<const uint32> listChainBone, const float3& target, span<const RigJointLimit> listLimit,
                              const RigChainSettings& settings, const RigSolveSpace& space );
        /**
         * @brief 본의 로컬 축(@p localAxis)이 목표를 향하게 돌립니다. 현재(애니메이션) 방향에서 @p maxAngle 을 넘으면 그 각까지만 돕니다.
         * @param weight 0..1 범위로, 돌릴 비율입니다(사슬에 나눠 줄 때 씁니다).
         * @return 돌린 각(라디안)을 반환합니다.
         */
        static float32 aimBone( RigPoseBuffer& pose, uint32 bone, const float3& localAxis, const float3& target, float32 maxAngle, float32 weight,
                                const RigSolveSpace& space );
        /**
         * @brief 본에서 @p offset 만큼 떨어진 점(눈 · 총구)에서 @p axis 방향으로 나가는 선이 본 원점에서 @p distance 떨어진 목표를 지나려면, 본 원점에서 목표로 향해야 하는 방향입니다.
         * @details 세 인자는 같은 공간(본 로컬 방향, 길이는 모델 단위)이고 단위 벡터를 반환한다. 선 위의 점 `offset + t * axis` 가운데 원점 거리가 @p distance 인 점의 방향이다 —
         *          `t = -( offset · axis ) + sqrt( ( offset · axis )² - |offset|² + distance² )`. 이 방향을 조준 축으로 `aimBone` 에 넘기면 오프셋 점에서 나간 선이 목표를 지난다
         *          (ozz `IKAimJob::offset` 과 같은 풀이다). 오프셋이 0 이면 @p axis 그대로다. 목표가 오프셋 길이의 두 배보다 가까우면 오프셋을 줄여 오프셋 길이에서
         *          @p axis 로 돌아온다 — 그 구간에서는 선이 목표를 정확히 지나지 않는 대신 목표가 스쳐 가도 방향이 튀지 않는다.
         */
        static float3 computeOffsetAimAxis( const float3& axis, const float3& offset, float32 distance );
        /**
         * @brief 본의 로컬 축 @p localUp 이 @p poleDirection(모델 공간) 쪽을 향하도록 본을 조준 방향(@p localAxis 가 가리키는 모델 방향) 둘레로 돌립니다. 조준 방향은 그대로입니다.
         * @details 두 방향을 조준 방향에 수직인 평면에 내려 그 사이 각만큼 돈다(ozz `IKAimJob` 의 up · pole_vector, 언리얼 Look At 의 Look Up Axis 자리).
         *          조준 방향이 @p poleDirection 과 나란하면(똑바로 위 · 아래를 볼 때) 평면 성분이 없어 돌리지 않는다.
         * @return 돌린 각(라디안, 조준 방향 둘레의 부호 있는 각)을 반환합니다.
         */
        static float32 alignUpAxis( RigPoseBuffer& pose, uint32 bone, const float3& localAxis, const float3& localUp, const float3& poleDirection );
        /** @brief 본의 지금 로컬 회전에 제한을 겁니다. */
        static void applyJointLimit( RigPoseBuffer& pose, uint32 bone, const RigJointLimit& limit );
    };
} // namespace sw
