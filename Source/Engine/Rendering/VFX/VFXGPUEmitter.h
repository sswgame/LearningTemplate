/**
 * @file VFXGPUEmitter.h
 * @brief GPU 로 시뮬레이션하는 방출기 하나의 게임 스레드 쪽(`VFXGPUEmitter`)입니다. 시간과 생성 일정만 들고 입자는 렌더 스레드의 컴퓨트가 가집니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/VFX/GPUParticle.h"
#include "Engine/Rendering/VFX/VFXEffectDef.h"
#include "Engine/Rendering/VFX/VFXEmitterClock.h"

namespace sw
{
    /**
     * @class VFXGPUEmitter
     * @brief 틱마다 고정 단계를 세어 누적 단계 수를 요청(`VFXGPUEmitterRequest`)으로 냅니다. 렌더 스레드(`VFXGPUSimulation`)가 그만큼 디스패치합니다.
     * @details 게임 스레드는 입자 수를 모른다(GPU 버퍼에 있다). 그래서 "끝났다" 는 일정에서 구한 상한이다 — 방출이 끝난 뒤 마지막으로 입자를 만든 단계부터
     *          가장 긴 수명(`_lifetimeMax`)과 한 단계를 더 지나면 모든 입자가 사라졌다. 그 근거는 "어느 모듈도 수명을 늘리지 않는다" 이고, 모듈 표가
     *          선언한다(`VFXEmitterDef::isLifetimeBoundedByMax` — 깊이 충돌의 없애기처럼 줄이는 모듈은 상한을 그대로 둔다).
     *          풀이 차서 버린 입자는 GPU 가 간접 인자 버퍼에 센다(읽어 오는 길은 없다). 풀이 찰 수 있는 데이터는 효과를 읽을 때 경고한다.
     */
    class SW_API VFXGPUEmitter
    {
    public:
        /** @brief @p pDef 의 방출기를 @p seed 로 만듭니다. @p pDef 는 GPU 를 지원하는 방출기여야 합니다(`VFXEmitterDef::computeSupportedTargets`). */
        VFXGPUEmitter( shared_ptr<const VFXEmitterDef> pDef, uint64 seed, float32 spawnScale );

        /** @brief 프레임 시간 @p deltaSeconds 만큼 단계를 셉니다(`VFXEmitterClock::takeDueSteps`). */
        void update( float32 deltaSeconds );
        /** @brief 사용자 값을 정합니다. 다음 요청부터 실립니다(일정은 그대로다). */
        void setUserValues( const VFXEmitterUserValues& values ) { _userValues = values; }
        /** @brief 앞으로 태어나는 입자를 시뮬레이션 공간으로 옮기는 행렬입니다(`VFXCPUSimulation::setEmitterTransform` 과 같은 뜻). 다음 요청부터 실립니다. */
        void setEmitterTransform( const float4x4& emitterToSimulation ) { _emitterToSimulation = emitterToSimulation; }
        /** @brief 다음 요청부터 실을 바람 · 힘장(월드)입니다. */
        void setForceEnvironment( const VFXForceEnvironment& environment ) { _environment = environment; }
        /** @brief 처음부터 다시 시작합니다. 새 재생 토큰을 만들어 렌더 스레드가 GPU 상태를 새로 만든다. */
        void restart();
        /** @brief 되감을 시간만큼 단계 수를 줄입니다. 재생 토큰은 그대로이고, 렌더 스레드는 단계 수가 줄면 GPU 상태를 지우고 그 단계까지 다시 돕니다. */
        void rewind( Duration rewound );
        /** @brief 처음부터 지난 단계 수입니다. */
        uint64 getStepCount() const { return _stepCount; }

        /** @brief 방출이 끝나고 모든 입자의 수명이 지났으면 true 입니다(일정에서 구한 상한 — 클래스 설명). */
        bool isFinished() const;
        /** @brief 지금까지 번호를 쓴 입자 수(풀이 차서 버린 입자 포함)입니다. */
        uint64 getSpawnedCount() const { return _clock.getSpawnedCount(); }
        /** @brief 이 방출기의 데이터입니다. */
        const VFXEmitterDef& getDef() const { return _clock.getDef(); }
        /**
         * @brief @p inoutRequest 를 이번 프레임의 요청(누적 단계 수와 재생 번호)으로 고칩니다. 지난 프레임의 요청이나 빈 요청을 넘긴다.
         * @details 틱마다 방출기마다 부른다. 새로 만들지 않고 제자리에서 고쳐, 효과를 나눠 쓰는 방출기들이 여러 워커에서 같은 참조 수를 두드리거나 힘장 목록을 다시 할당하지 않는다.
         */
        void updateRequest( VFXGPUEmitterRequest& inoutRequest ) const;

    private:
        VFXEmitterClock                  _clock;
        VFXEmitterUserValues             _userValues;
        float4x4                         _emitterToSimulation;
        VFXForceEnvironment              _environment;
        uint64                           _seed;
        shared_ptr<const VFXGPURunToken> _pRunToken; ///< 이 재생의 정체성(`restart` 가 새로 만든다)
        uint64                           _stepCount;
        uint64                           _lastSpawnStep; ///< 마지막으로 입자를 만든 단계의 번호(1 부터). 0 이면 아직 만든 적이 없다
    };
} // namespace sw
