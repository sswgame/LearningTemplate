/**
 * @file ScopedDeterministicRunPolicy.h
 * @brief 케이스가 엔진의 결정적 실행 정책(`DeterministicRunSubsystem`)을 바꾸고, 스코프를 나갈 때 앞 정책으로 되돌리는 RAII 가드입니다.
 * @details 손으로 "앞 정책 저장 → 바꿈 → 되돌림" 을 쓰면 사이의 `SW_REQUIRE_*` 가 케이스를 끊을 때 되돌림이 건너뛰어져 뒤 케이스가 바뀐 정책으로 돈다
 *          (`test::ScopedGlobalVariableValue` 와 같은 까닭). 언리얼 자동화가 `FApp::UseFixedTimeStep` 을 바꿨다 되돌리는 자리다.
 */
#pragma once
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Base/Subsystem/EngineSubsystemHost.h"

namespace sw::test
{
    /**
     * @class ScopedDeterministicRunPolicy
     * @brief 만들 때의 정책을 기억했다가 사라질 때 되돌립니다. 사이에 정책을 몇 번 바꿔도 된다.
     */
    class ScopedDeterministicRunPolicy
    {
    public:
        /** @brief 지금 정책만 기억합니다. 바꾸기는 부르는 쪽이 `DeterministicRunSubsystem::setPolicy` 로 한다. */
        ScopedDeterministicRunPolicy()
            : _subsystem{ ISubsystemLocator::getSubsystemFrom<DeterministicRunSubsystem>( engine::EngineScopeUtil::getEngineSubsystems() ) }
            , _previous{ _subsystem.getPolicy() }
        {
        }
        /** @brief 지금 정책을 기억하고 "프레임마다 에셋 일을 끝낸다" 만 @p bFinishAssetJobsEachFrame 로 바꿉니다. 끄면 예산 · 워커 도착 순서를 그대로 본다. */
        explicit ScopedDeterministicRunPolicy( const bool bFinishAssetJobsEachFrame )
            : ScopedDeterministicRunPolicy{}
        {
            DeterministicRunPolicy policy = _previous;
            policy.setFinishAssetJobsEachFrame( bFinishAssetJobsEachFrame );
            _subsystem.setPolicy( policy );
        }
        ~ScopedDeterministicRunPolicy() { _subsystem.setPolicy( _previous ); }
        ScopedDeterministicRunPolicy( const ScopedDeterministicRunPolicy& )            = delete;
        ScopedDeterministicRunPolicy& operator=( const ScopedDeterministicRunPolicy& ) = delete;

    private:
        DeterministicRunSubsystem& _subsystem; ///< 게임 · 서버 모듈의 테스트도 쓰므로 어느 모듈이나 보는 엔진 범위에서 찾는다
        DeterministicRunPolicy     _previous;  ///< 만들 때의 정책 — 소멸자가 되돌린다
    };
} // namespace sw::test
