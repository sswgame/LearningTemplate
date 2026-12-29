/**
 * @file NavAsyncPathTestState.h
 * @brief 비동기 경로 질의 테스트 상태입니다. 탐침(`NavPathTestComponent`)과 내비 부하 에이전트(`NavWanderComponent`)가 함께 씁니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Navigation/Scene/NavPathSolver.h"
#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"

namespace sw
{
    class NavMeshAgentComponent;

    /**
     * @class NavAsyncPathTestState
     * @brief 시나리오 확인 컴포넌트가 드는 비동기 경로 질의 테스트 상태입니다. 등록한 씬의 내비게이션, 결과를 기다리는 질의, 하나 걸러 내어 곧 버리는 질의를 든다.
     * @details 버릴 질의는 다음 프레임(워커에 넘어간 뒤) 버린다. 버린 표는 결과를 받을 수 없으므로(`PathRequestQueue::Handle`) 결과는 세지 않는다.
     */
    class NavAsyncPathTestState
    {
    public:
        /** @brief 등록한 씬의 내비게이션을 겁니다(`onRegister`). 등록을 풀 때 nullptr 를 넘깁니다. */
        void setNavigation( SceneNavigationSubsystem* pNavigation ) { _pNavigation = pNavigation; }
        bool hasNavigation() const { return _pNavigation != nullptr; }
        /** @brief 결과를 기다리는 질의가 있으면 true 입니다. */
        bool isWaiting() const { return _pending.isValid(); }

        /**
         * @brief 지난 프레임에 낸 버릴 질의를 구하는 중에 버리고, 기다리는 질의의 결과를 꺼냅니다. 프레임마다 한 번 부릅니다.
         * @return 기다리는 질의가 없으면 `Unknown` 입니다.
         */
        AsyncLoadState takeResult( NavPath& outPath )
        {
            _cancelled.cancel();
            if ( _pending.isValid() == false )
                return AsyncLoadState::Idle;
            return _pNavigation->takePathResult( _pending, outPath );
        }

        /** @brief 결과를 받을 질의를 냅니다. 짝수 번째 질의는 버릴 질의를 함께 냅니다. */
        void request( const hashed_string& agentType, const float3& start, const float3& end )
        {
            _pending = _pNavigation->requestPath( agentType, start, end );
            ++_requestCount;
            if ( ( _requestCount % 2u ) == 0 )
                _cancelled = _pNavigation->requestPath( agentType, start, end );
        }

        /** @brief 요청자가 사라질 때 줄에 남은 질의를 버립니다. 씬의 내비게이션보다 먼저 부른다(언리얼 `AbortAsyncFindPathRequest`). */
        void cancel()
        {
            _pending.cancel();
            _cancelled.cancel();
        }

    private:
        SceneNavigationSubsystem* _pNavigation{ nullptr };
        NavPathHandle             _pending{};
        NavPathHandle             _cancelled{};
        uint32                    _requestCount{ 0 };
    };
} // namespace sw
