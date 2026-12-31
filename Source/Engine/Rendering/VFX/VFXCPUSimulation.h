/**
 * @file VFXCPUSimulation.h
 * @brief 방출기 하나의 CPU 입자 시뮬레이션(`VFXCPUSimulation`)입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Identity/IDAllocator.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Rendering/VFX/GPUParticle.h"
#include "Engine/Rendering/VFX/VFXEffectDef.h"
#include "Engine/Rendering/VFX/VFXEmitterClock.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class IVFXCollisionScene
     * @brief 입자 시뮬레이션이 충돌을 묻는 창구입니다. 좌표는 시뮬레이션 공간이고, 월드 변환과 물리 씬 질의는 구현이 한다(`VFXComponent`).
     * @details 시뮬레이션이 물리 · 씬을 모르게 하는 경계다(테스트는 평면 하나로 구현한다). 물리 씬이 없으면 부르는 쪽이 nullptr 를 넘긴다.
     */
    class IVFXCollisionScene
    {
    public:
        /** @brief 한 번에 묻는 선분 수의 상한입니다. 시뮬레이션과 구현이 이만큼의 배열을 스택에 두어 단계마다 할당하지 않는다. */
        static constexpr uint32 kMaxSegmentCount = 64;

        /** @brief 입자가 움직인 선분 하나입니다(시뮬레이션 공간). */
        struct Segment
        {
            float3 _from{};
            float3 _to{};
        };

        /** @brief 선분 하나가 처음 닿은 곳입니다(시뮬레이션 공간). */
        struct Hit
        {
            float3 _point{};           ///< 닿은 점
            float3 _normal{};          ///< 닿은 면의 법선(길이 1, 쏜 쪽을 향한다)
            uint32 _segmentIndex{ 0 }; ///< 닿은 선분의 목록 번호
        };

        virtual ~IVFXCollisionScene() = default;
        /**
         * @brief 선분마다 @p layerMask 의 바디에 처음 닿는 곳을 찾습니다. 닿은 선분만 번호 오름차순으로 @p outListHit 앞에서부터 쓰고 그 수를 돌려줍니다.
         * @details 입자마다 묻지 않고 묶어 묻는다 — 물리 씬은 묶음마다 한 번만 잠근다(`IPhysicsScene3D::raycastSegments`).
         *          입자가 많으면 여러 워커가 묶음을 나눠 함께 부른다. 구현은 공유 상태를 고치지 않는다.
         * @param listSegment `kMaxSegmentCount` 개까지. @p outListHit 는 이보다 짧으면 안 된다.
         */
        [[nodiscard]] virtual uint32 raycastSegments( span<const Segment> listSegment, uint32 layerMask, span<Hit> outListHit ) const = 0;
    };

    /**
     * @class VFXCPUSimulation
     * @brief 방출기 하나(`VFXEmitterDef`)를 CPU 에서 돌리고 렌더 입력(`GPUParticle`)을 냅니다.
     * @details 단계 하나는 생성 → 적분 → 수명 제거(마지막 입자와 바꾸기)입니다. 풀은 고정 크기이고(`_maxParticles`), 차면 새 입자를 만들지 않고
     *          방출기마다 한 번 경고합니다. 프레임 시간(`update`)은 고정 간격으로 나눠 단계를 여러 번 돕니다. 생성 일정(버스트 · 생성률 · 반복)은
     *          `VFXEmitterClock` 이 정한다 — GPU 시뮬레이션(vfx_simulate.hlsl)이 같은 시계로 같은 일정을 얻는다.
     *
     *          난수는 방출기 씨앗과 입자 번호로만 정해집니다(`RandomMix::mix64` · `splitMix64Next`). 풀 안의 자리나 프레임 시간과 무관해서,
     *          같은 씨앗 · 같은 단계 수면 입자가 같습니다(GPU 시뮬레이션이 같은 해시로 같은 초기값을 냅니다 — `VFXGPUSimulation` 이 해시 상수를 올린다).
     *          입자 번호는 만든 순서이고, 한 입자는 수명 → 속도 x → y → z → 생성 모양 셋 → 각 → 각속도 순으로 난수를 하나씩 씁니다.
     *          좌표는 시뮬레이션 공간입니다. 적분은 중력 · 난류 · 항력 뒤에 자리를 옮긴다(`VFXForceDef`).
     *
     *          충돌(`VFXCollisionDef`)은 적분 뒤 그 단계에 움직인 선분을 `IVFXCollisionScene` 에 묻는다. 튀기는 법선 성분을 `_restitution` 만큼 뒤집고
     *          접선 성분을 `_friction` 만큼 줄이며, 닿은 점에서 법선 쪽으로 `VFXCollisionDef::kSurfaceSkin` 만큼 띄운다(GPU 깊이 충돌과 같은 값).
     *          CPU 는 물리 레이캐스트 방법만 돈다(`VFXCollisionDef::getSupportedTargets` — 깊이 방법의 방출기는 여기 오지 않는다). 띠(`VFXRenderMode::Ribbon`)는 태어난 순서로
     *          이어야 하므로 `writeParticles` 가 입자 번호 순으로 낸다(풀 안의 자리는 지우기마다 바뀐다).
     *
     *          입자마다 인스턴스 칸(`0 ~ _maxParticles - 1`)을 하나 쥔다 — 태어날 때 빈 칸 목록(프리리스트, 스택)에서 꺼내고 죽으면 돌려준다. 풀 안의 자리는
     *          지우기마다 섞이지만 칸은 수명 내내 그대로라, 메시 방출기의 인스턴스 배치 항목이 입자를 따라간다(언리얼 Niagara GPU 의 free ID 목록,
     *          유니티 VFX Graph 의 dead list 와 같은 모양). 죽은 칸만 숨기고 산 칸은 제 자리에서 고치므로 빌더는 바뀐 칸만 다시 모은다.
     */
    REFLECT( DevReflect )
    class SW_API VFXCPUSimulation
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief @p pDef 로 시뮬레이션을 만듭니다. @p pDef 는 `VFXEffectDef::validate` 를 통과한 방출기여야 합니다. @p seed 가 방출기의 씨앗입니다. */
        VFXCPUSimulation( shared_ptr<const VFXEmitterDef> pDef, uint64 seed, float32 spawnScale );

        /**
         * @brief 프레임 시간 @p deltaSeconds 만큼 나아갑니다. 고정 간격(`constant::time::kDefaultFixedStepSeconds`)으로 나눠 `step` 을 부르고, 남는 시간은 다음 호출로 넘깁니다.
         * @param pCollision 충돌 질의(물리 씬이 없으면 nullptr). 방출기의 충돌이 꺼져 있으면 보지 않는다.
         */
        void update( float32 deltaSeconds, const IVFXCollisionScene* pCollision );
        /**
         * @brief 앞으로 태어나는 입자의 위치 · 속도를 시뮬레이션 공간으로 옮기는 행렬입니다(처음은 단위). 살아 있는 입자는 그대로다.
         * @details 로컬 공간은 단위 그대로이고, 월드 공간(`VFXSimulationSpace::World`)은 방출기 행렬 × 기준 틀의 역이다(`VFXComponent`) — 방출기가 옮겨도 태어난 입자는 제자리다.
         */
        void setEmitterTransform( const float4x4& emitterToSimulation ) { _emitterToSimulation = emitterToSimulation; }
        /** @brief 사용자 값을 정합니다. 다음 `writeParticles` 부터 색 · 크기에 곱합니다(시뮬레이션 상태는 그대로다). */
        void setUserValues( const VFXEmitterUserValues& values ) { _userValues = values; }
        /** @brief 다음 단계부터 먹일 바람 · 힘장(월드)과 시뮬레이션 → 월드 행렬입니다(`VFXForceDef` 의 배율이 0 인 방출기는 넘기지 않는다). */
        void setForceEnvironment( const VFXForceEnvironment& environment, const float4x4& simulationToWorld )
        {
            _environment       = environment;
            _simulationToWorld = simulationToWorld;
            _worldToSimulation = simulationToWorld.inverse();
        }
        /** @brief 입자를 모두 지우고 방출기 시간을 0 으로 되돌려 처음부터 다시 방출합니다(같은 씨앗이라 같은 입자가 나옵니다). */
        void restart();
        /**
         * @brief 되감을 시간만큼 앞 단계의 상태를 만듭니다(씨앗과 단계 수로 다시 돕니다). 바람 · 힘장 · 충돌 · 방출기 자리는 지금 것을 씁니다.
         * @details shortcut: 되감는 프레임마다 처음 단계부터 일정을 옮기고 수명 창만큼 다시 적분한다. 긴 반복 효과에서 느려지면 주기 스냅숏을 둔다.
         */
        void rewind( Duration rewound, const IVFXCollisionScene* pCollision );
        /** @brief 처음부터 지난 단계 수입니다. 0 이면 되감을 것이 없습니다. */
        uint64 getStepCount() const { return _clock.getStepCount(); }

        /** @brief 살아 있는 입자 수입니다. */
        uint32 getAliveCount() const { return static_cast<uint32>( _listParticle.size() ); }
        /** @brief 방출이 끝나고(반복이 아닌 방출기) 입자가 모두 사라졌으면 true 입니다. */
        bool isFinished() const { return _clock.isEmitting() == false && _listParticle.empty(); }
        /** @brief 지금까지 번호를 쓴 입자 수(풀이 차서 만들지 못한 입자 포함)입니다. */
        uint64 getSpawnedCount() const { return _clock.getSpawnedCount(); }
        /** @brief 이 시뮬레이션이 쓰는 방출기 데이터입니다. */
        const VFXEmitterDef& getDef() const { return _clock.getDef(); }

        /**
         * @brief 살아 있는 입자의 렌더 입력을 @p outListParticle 에 채웁니다(앞의 내용은 지웁니다). 크기와 색은 수명 커브로 구합니다.
         * @details 순서는 띠(`VFXRenderMode::Ribbon`)면 태어난 순서(오래된 것 먼저)이고, 그 밖은 풀 안의 자리 순서다.
         */
        void writeParticles( vector<GPUParticle>& outListParticle ) const;
        /**
         * @brief 살아 있는 입자의 인스턴스 칸을 `writeParticles` 와 같은 순서로 @p outListSlot 에 채웁니다(앞의 내용은 지웁니다). 칸은 `_maxParticles` 보다 작고 서로 다릅니다.
         * @details 띠 방출기는 순서가 다르므로 부르지 않는다(메시 방출기가 쓴다).
         */
        void writeInstanceSlots( vector<uint32>& outListSlot ) const;

    private:
        /** @brief 살아 있는 입자 하나의 상태입니다. */
        struct Particle
        {
            float3  _position{};
            float3  _velocity{};
            float32 _age{ 0.0f };
            float32 _lifetime{ 1.0f };
            float32 _angle{ 0.0f };           ///< 태어날 때의 빌보드 각(`VFXRotationDef`)
            float32 _angularVelocity{ 0.0f }; ///< 각속도 — 그릴 때의 각은 `_angle` + 각속도 × 나이다
            uint64  _particleIndex{ 0 };      ///< 만든 순서의 번호(난수 수열의 번호와 같다) — 띠가 이 순서로 잇는다
            uint32  _instanceSlot{ 0 };       ///< 수명 내내 쥐는 인스턴스 칸(`_freeSlot` 에서 꺼냈다)
        };

        /** @brief 빈 칸 목록을 모든 칸으로 채웁니다. 끝에서 꺼내므로 작은 칸부터 나간다(같은 씨앗이면 같은 칸). */
        void resetFreeSlots();

        /** @brief 시계가 정한 이번 단계의 입자를 만듭니다. `_collision._openSkyDistance` 가 있으면 위가 막힌 자리의 입자는 태어나지 않습니다(번호는 쓴다). 풀이 차면 만들지 않고 한 번 경고합니다(번호는 시계가 이미 썼다). */
        void spawnParticles( const VFXSpawnStep& spawn, const IVFXCollisionScene* pCollision );
        /** @brief 번호 @p particleIndex 의 난수로 갓 태어난 입자를 만듭니다. 인스턴스 칸은 정하지 않는다. */
        [[nodiscard]] Particle makeParticle( uint64 particleIndex ) const;
        /** @brief 풀의 @p firstParticle 부터 끝까지(`IVFXCollisionScene::kMaxSegmentCount` 개까지) 가운데 위가 막힌 입자를 순서를 지키며 지웁니다. */
        void removeCoveredParticles( uint32 firstParticle, const IVFXCollisionScene& collision );
        /** @brief 살아 있는 입자를 적분하고(충돌 포함) 수명이 다했거나 닿아 사라질 입자를 마지막 입자와 바꿔 지웁니다. */
        void integrateStep( float32 stepSeconds, const IVFXCollisionScene* pCollision );
        /** @brief 이번 단계에 @p listSegment 만큼 움직인 입자들(같은 번호끼리 짝)의 충돌을 처리합니다. 닿아 사라질 입자는 수명을 다한 것으로 만든다. */
        void resolveCollisions( span<Particle> listParticle, span<const IVFXCollisionScene::Segment> listSegment, const IVFXCollisionScene& collision ) const;
        /** @brief 바람 · 힘장을 이 입자의 속도에 먹입니다(vfx_simulate.hlsl `applyForceEnvironment` 와 같은 차례 · 식). @p gravity 는 월드의 중력, @p listField 는 볼 힘장입니다. */
        void applyForceEnvironment( Particle& particle, const float3& gravity, span<const shadermath::VFXForceField> listField, float32 stepSeconds ) const;
        /** @brief 단계 하나: 생성, 적분(충돌), 수명 제거. @p stepSeconds 는 0 보다 커야 합니다. */
        FUNCTION( TestCallable )
        void step( float32 stepSeconds, const IVFXCollisionScene* pCollision );

    private:
        VFXEmitterClock                      _clock;
        uint64                               _seed;
        vector<Particle>                     _listParticle;
        IDAllocator<uint32, IDPolicy::Reuse> _freeSlot; ///< 빈 인스턴스 칸(스택) — 살아 있는 입자의 칸과 합쳐 `0 ~ _maxParticles - 1` 이다
        /// 띠의 줄 세우기 버퍼(재사용 — `writeParticles` 가 프레임마다 띠 방출기마다 부른다). 한 시뮬레이션은 한 스레드가 쓴다.
        mutable vector<uint32> _listOrderScratch;
        VFXEmitterUserValues   _userValues;
        float4x4               _emitterToSimulation; ///< 새 입자를 시뮬레이션 공간으로 옮긴다(`setEmitterTransform`)
        uint8                  _bWarnedPoolFull : 1;
        VFXForceEnvironment    _environment; ///< `setForceEnvironment`
        float4x4               _simulationToWorld;
        float4x4               _worldToSimulation;
    };
} // namespace sw
