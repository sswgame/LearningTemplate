#include "pch.h"

#include "Engine/Rendering/VFX/VFXGPUEmitter.h"

namespace sw
{
    VFXGPUEmitter::VFXGPUEmitter( shared_ptr<const VFXEmitterDef> pDef, uint64 seed, float32 spawnScale )
        : _clock{ std::move( pDef ), spawnScale }
        , _userValues{}
        , _emitterToSimulation{}
        , _environment{}
        , _seed{ seed }
        , _pRunToken{ make_shared<VFXGPURunToken>() }
        , _stepCount{ 0 }
        , _lastSpawnStep{ 0 }
    {
        SW_ASSERT( getDef().computeSupportedTargets().has( ProcessorType::GPU ) );
        // "끝났다" 를 일정에서 구하는 근거다 — 수명을 늘리는 모듈이 생기면 모듈 표가 그렇다고 선언하고 여기서 멈춘다.
        SW_ASSERT( getDef().isLifetimeBoundedByMax() );
    }

    void VFXGPUEmitter::update( float32 deltaSeconds )
    {
        const uint32 stepCount = _clock.takeDueSteps( deltaSeconds );
        for ( uint32 stepIndex = 0; stepIndex < stepCount; ++stepIndex )
        {
            ++_stepCount;
            if ( _clock.spawnStep( constant::time::kDefaultFixedStepSeconds )._count > 0 )
                _lastSpawnStep = _stepCount;
        }
    }

    void VFXGPUEmitter::restart()
    {
        _clock.restart();
        _pRunToken     = make_shared<VFXGPURunToken>(); // 새 재생 — 렌더 스레드가 새 GPU 상태를 만든다
        _stepCount     = 0;
        _lastSpawnStep = 0;
    }

    void VFXGPUEmitter::rewind( Duration rewound )
    {
        const optional<uint64> target = _clock.rewind( rewound );
        if ( target.has_value() == false )
            return;
        const float32 stepSeconds = constant::time::kDefaultFixedStepSeconds;
        _lastSpawnStep            = 0; // 수명 창 밖에서 태어난 입자는 모두 죽었으므로 창 안만 본다
        for ( _stepCount = _clock.skipExpiredSteps( 0u, *target, stepSeconds ); _stepCount < *target; )
        {
            ++_stepCount;
            if ( _clock.spawnStep( stepSeconds )._count > 0 )
                _lastSpawnStep = _stepCount;
        }
    }

    bool VFXGPUEmitter::isFinished() const
    {
        if ( _clock.isEmitting() )
            return false;
        if ( _lastSpawnStep == 0 )
            return true;
        // 마지막으로 만든 입자는 그 단계부터 단계마다 한 간격씩 나이를 먹는다. 가장 긴 수명에 한 단계를 더한 여유 — 나이는 float 덧셈으로 쌓인다.
        const float32 oldestAgeSeconds = static_cast<float32>( _stepCount - _lastSpawnStep + 1 ) * constant::time::kDefaultFixedStepSeconds;
        return oldestAgeSeconds >= getDef()._lifetimeMax.toSecondsFloat32() + constant::time::kDefaultFixedStepSeconds;
    }

    void VFXGPUEmitter::updateRequest( VFXGPUEmitterRequest& inoutRequest ) const
    {
        // 같은 객체를 다시 대입해도 참조 수는 오르내린다 — 바뀐 것만 대입한다.
        if ( inoutRequest._pDef != _clock.getSharedDef() )
            inoutRequest._pDef = _clock.getSharedDef();
        if ( inoutRequest._pRunToken != _pRunToken )
            inoutRequest._pRunToken = _pRunToken;
        inoutRequest._seed                = _seed;
        inoutRequest._stepCount           = _stepCount;
        inoutRequest._spawnScale          = _clock.getSpawnScale();
        inoutRequest._userValues          = _userValues;
        inoutRequest._emitterToSimulation = _emitterToSimulation;
        inoutRequest._environment         = _environment;
    }
} // namespace sw
