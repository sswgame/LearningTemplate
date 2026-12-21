/**
 * @file RigSpringChain.h
 * @brief 스프링 본(꼬리, 머리 가닥, 망토 끝 같은 2 차 움직임)입니다. 베를레 입자 체인, 고정 스텝, 구와 캡슐 충돌체를 담습니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/Radians.h"
#include "Core/Math/VectorMath.h"
#include "Core/Time/Countdown.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct RigSolveSpace;

    class RigPoseBuffer;

    /** @brief 스프링 충돌체의 형태입니다(파일에는 이름으로 적는다). */
    ENUM()
    enum class RigSpringColliderShape : uint8
    {
        Sphere = 0, ///< 점 A 와 반지름으로 정한다.
        Capsule,    ///< 선분 A-B 와 반지름으로 정한다.
    };

    /**
     * @brief 본에 붙은 충돌체 하나입니다. 점은 본 공간(본의 모델 변환으로 옮김)이고, `_bone` 이 `kModelSpaceBone` 이면 이미 모델 공간입니다.
     * @details PROPERTY 칸은 리그 데이터 `<colliders><item …/>` 의 키다. 붙을 본 · 목표 이름은 `RigSpringColliderParams` 가 함께 읽는다.
     */
    REFLECT()
    struct SW_API RigSpringCollider
    {
        REFLECT_BODY();

        /** @brief 점이 이미 모델 공간인 충돌체입니다 — 리그 목표(다른 유닛의 본)에 붙은 충돌체를 노드가 이번 프레임에 모델 공간으로 옮겨 넘긴다. */
        static constexpr uint32 kModelSpaceBone = constant::invalid_index::kUint32;

        PROPERTY( Name = "a", Units = m )
        float3 _pointA{};
        PROPERTY( Name = "b", Units = m )
        float3 _pointB{};
        uint32 _bone{ 0 };
        PROPERTY( Name = "radius", Required, Min = 0.0, Units = m )
        float32 _radius{ 0.05f };
        PROPERTY( Name = "shape", Required )
        RigSpringColliderShape _shape{ RigSpringColliderShape::Sphere };
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 입자 하나(루트 다음 본)의 물성입니다. 사슬 값(`RigSpringSettings`)을 이 입자에서만 바꿉니다 — VRM 스프링 본은 관절마다 값이 다르다.
     * @details 입자 i 는 본 i 의 위치이고 본 i − 1 을 돌린다. VRM 관절 j(본 j, 끝은 본 j + 1)의 값이 입자 j + 1 의 값이다.
     *          PROPERTY 칸은 리그 데이터 `<joints><item …/>` 의 키다. 적지 않은 키는 사슬 값이다(노드가 사슬 값으로 채운 뒤 덮어 읽는다).
     */
    REFLECT()
    struct SW_API RigSpringParticleSettings
    {
        REFLECT_BODY();

        PROPERTY( Name = "gravity" )
        float3 _gravity{}; ///< 월드 가속도(m/s²)다. 사슬이 중력을 덮어쓰지 않으면 월드 중력 × 배율이 더해진다(`RigSpringChain::simulate`).
        PROPERTY( Name = "stiffness", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _stiffness{ 0.1f }; ///< 애니메이션 자세 쪽으로 당기는 비율(0..1)이다.
        PROPERTY( Name = "axis_pull", Min = 0.0, Units = "m/s" )
        float32 _axisPull{ 0.0f }; ///< 부모에서 애니메이션 방향으로 미는 속도(m/s)다 — VRM stiffness 와 같은 항(three-vrm `boneAxis × stiffness × delta`).
        PROPERTY( Name = "damping", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _damping{ 0.1f }; ///< 스텝마다 잃는 속도 비율(0..1)이다.
        PROPERTY( Name = "radius", Min = 0.0, Units = m )
        float32 _radius{ 0.02f }; ///< 입자 반지름(충돌)이다.
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 스프링 사슬의 물성입니다.
     * @details PROPERTY 칸은 리그 데이터 `SpringChain` 노드의 키 · 기본값 · 범위의 정본이다. 지글 노드는 묶음 값으로 직접 채운다(`RigJiggleNode::makeSettings`).
     */
    REFLECT()
    struct SW_API RigSpringSettings
    {
        REFLECT_BODY();

        float3 _gravityOverride{}; ///< `_bUseGravityOverride` 일 때 쓰는 월드 가속도(m/s²)다. 리그 데이터의 "gravity" 값이다(적었는지가 뜻이라 노드가 손으로 읽는다).
        PROPERTY( Name = "gravity_scale" )
        float32 _gravityScale{ 1.0f }; ///< 월드 중력(설정된 물리 중력)에 곱하는 배율이다.
        PROPERTY( Name = "stiffness", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _stiffness{ 0.1f }; ///< 스텝마다 애니메이션 자세 쪽으로 당기는 비율이다(0..1).
        PROPERTY( Name = "axis_pull", Min = 0.0, Units = "m/s" )
        float32 _axisPull{ 0.0f }; ///< 부모에서 애니메이션 방향으로 미는 속도(m/s)다(VRM stiffness 와 같은 항).
        PROPERTY( Name = "damping", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _damping{ 0.1f }; ///< 스텝마다 잃는 속도의 비율이다(0..1).
        PROPERTY( Name = "particle_radius", Min = 0.0, Units = m )
        float32 _particleRadius{ 0.02f }; ///< 입자 반지름이다(충돌).
        PROPERTY( Min = 0.0001, Units = s )
        Duration _fixedStep{ Duration::fromSeconds( constant::time::kDefaultFixedStepSeconds ) }; ///< 스텝 길이다. 프레임 시간과 무관하게 같은 결과가 나온다.
        PROPERTY( Name = "teleport_distance", Min = 0.0, Units = m )
        float32 _teleportDistance{ 1.0f }; ///< 한 프레임에 루트가 이만큼 넘게 움직이면 순간이동으로 보고 다시 시작한다.
        PROPERTY( Name = "max_substeps", Min = 1 )
        uint32  _maxSubStep{ 4 };                 ///< 프레임당 스텝 상한(넘는 시간은 버린다)
        Radians _maxSwing{};                      ///< 애니메이션 방향에서 벌어질 수 있는 최대 각이다. 0 이면 제한 없음 — 지글(가슴 · 배)이 몸을 뚫지 않게 자른다.
        uint8   _bUseGravityOverride{ SW_FALSE }; ///< 월드 중력 대신 `_gravityOverride` 를 쓴다(언리얼 AnimDynamics 의 GravityOverride).
        /**
         * @brief 입자마다의 물성입니다(리그 데이터의 "joints"). 비면 모든 입자가 위 사슬 값이고, 있으면 길이가 본 수 − 1 이며 [k] 가 입자 k + 1 이다.
         * @details 입자 값의 중력은 `_bUseGravityOverride` 일 때 덮어쓰기, 아니면 월드 중력 × 배율 위에 더한다.
         */
        vector<RigSpringParticleSettings> _listParticle;
    };
} // namespace sw

namespace sw
{
    /**
     * @class RigSpringChain
     * @brief 사슬 하나의 상태(월드 공간 입자)와 시뮬레이션입니다. 첫 본은 애니메이션에 묶이고 나머지가 흔들립니다.
     * @details 스텝은 다음 순서로 진행한다. 속도 = (현재 - 이전) × (1 - 감쇠)를 구하고, 중력을 더하고, 애니메이션 자세(부모 입자 + 애니메이션 상대 방향) 쪽으로 강성만큼 당기고,
     *          부모와의 길이를 맞추고, 충돌체 밖으로 밀어내고, 다시 길이를 맞춘다. 입자가 월드 공간이라 캐릭터가 움직이면 끝이 뒤처진다(관성).
     *          평면(2D)이면 입자를 루트를 지나는 평면에 둔다. 마지막으로 본을 루트부터 차례로 입자 쪽으로 돌린다.
     */
    class SW_API RigSpringChain
    {
    public:
        RigSpringChain();

        /** @brief 상태를 버립니다(다음 시뮬레이션이 애니메이션 자세에서 시작). */
        void reset();
        /** @brief 입자 · 지난 루트의 월드 자리를 @p delta 만큼 옮깁니다(월드 원점 이동). 흔들림은 그대로 잇는다 — 옮기지 않으면 순간이동으로 읽어 자세로 되돌린다. */
        void applyWorldOffset( const float3& delta );
        /** @brief 시뮬레이션 상태가 있는지입니다. */
        bool isSimulating() const { return _bInitialized == SW_TRUE; }
        /** @brief 입자의 월드 위치입니다. */
        const vector<float3>& getParticles() const { return _listPosition; }
        /** @brief 지난 시뮬레이션의 애니메이션 자세(월드)입니다. 입자와의 차이가 흔들림이다(지글 감시 값 · 진단). */
        const vector<float3>& getAnimatedPositions() const { return _listAnimated; }
        /** @brief 지난 스텝에서 가장 빨리 움직인 입자의 속도(m/s, 루트 제외)입니다. 시뮬레이션 상태가 없으면 0 입니다. */
        float32 computeMaxSpeed() const;
        /** @brief 입자가 애니메이션 자세에서 가장 멀리 벗어난 거리(m)입니다. 시뮬레이션 상태가 없으면 0 입니다. */
        float32 computeMaxOffset() const;
        /**
         * @brief 루트 다음 입자들에 월드 속도(m/s)를 더합니다(맞음 · 착지 충격). 베를레 입자라 이전 위치를 속도 × @p fixedStep 만큼 뒤로 옮긴다. 시뮬레이션 상태가 없으면 아무것도 하지 않는다.
         * @details 끝으로 갈수록 크게(입자 번호 / (수 − 1)) 준다 — 뿌리는 몸에 붙어 있고 끝이 흔들린다.
         */
        void addVelocity( const float3& worldVelocity, float32 fixedStep );

        /**
         * @brief @p deltaSeconds 만큼 고정 스텝으로 진행하고 사슬 본을 돌립니다.
         * @param listBone 루트 → 끝 본(각 본이 다음 본의 조상)
         * @param worldFromModel 유닛의 월드 행렬
         * @param modelFromWorld @p worldFromModel 의 역행렬(평가 문맥이 한 번 풀어 사슬마다 나눠 쓴다)
         */
        void simulate( RigPoseBuffer& pose, span<const uint32> listBone, const RigSpringSettings& settings, span<const RigSpringCollider> listCollider,
                       const float4x4& worldFromModel, const float4x4& modelFromWorld, const float3& worldGravity, float32 deltaSeconds, const RigSolveSpace& space );

    private:
        vector<float3>  _listPosition;
        vector<float3>  _listPreviousPosition;
        vector<float3>  _listAnimated; ///< 이번 프레임 애니메이션 자세다(월드).
        vector<float32> _listLength;   ///< 부모 입자까지의 길이다(애니메이션 자세에서 측정한다).
        /** @brief 이번 프레임 충돌체를 월드로 옮긴 사본이다(점이 월드, `_bone` 은 쓰지 않는다). 프레임 안에서 본이 움직이지 않으므로 스텝 · 입자마다 다시 옮기지 않는다. */
        vector<RigSpringCollider> _listWorldCollider;
        float3                    _lastRootPosition;
        RateAccumulator           _stepAccumulator; ///< 쌓인 고정 스텝 수(분수는 다음 프레임으로 넘긴다)
        float32                   _lastStep;        ///< 지난 시뮬레이션의 스텝 길이(초) — 입자 속도(`computeMaxSpeed`)를 낸다
        uint8                     _bInitialized;
    };
} // namespace sw
