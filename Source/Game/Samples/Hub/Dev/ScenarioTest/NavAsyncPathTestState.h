/**
 * @file NavAsyncPathTestState.h
 * @brief 시나리오 확인 컴포넌트가 드는 비동기 경로 질의 테스트 상태입니다. 결과를 받을 질의 하나와 하나 걸러 내는 버리기 확인을 함께 든다.
 * @details 버리기 확인은 낸 질의를 다음 프레임(워커에 넘어간 뒤) 버리고, 버린 표로 결과가 오면 샌 것으로 센다. 앞 확인이 끝나야 다음 확인 질의를 낸다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Navigation/Scene/NavPathSolver.h"
#include "Engine/Navigation/Scene/SceneNavigationSubsystem.h"

namespace sw
{
    /**
     * @class NavAsyncPathTestState
     * @brief 등록한 씬의 내비게이션, 결과를 기다리는 질의, 버리기 확인 질의와 샌 수입니다. 파일 머리말 참고.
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
         * @brief 지난 프레임에 낸 버리기 확인 질의를 구하는 중에 버리고(버린 표로 결과를 받으면 샌 것으로 센다), 기다리는 질의의 결과를 꺼냅니다. 프레임마다 한 번 부릅니다.
         * @return 기다리는 질의가 없으면 `Unknown` 입니다.
         */
        PathRequestState takeResult( NavPath& outPath )
        {
            if ( _cancelled.isValid() )
            {
                _cancelled.cancel();
                NavPath discarded;
                if ( _pNavigation->takePathResult( _cancelled, discarded ) != PathRequestState::Unknown )
                    ++_leakCount;
            }
            if ( _pending.isValid() == false )
                return PathRequestState::Unknown;
            return _pNavigation->takePathResult( _pending, outPath );
        }

        /** @brief 결과를 받을 질의를 냅니다. 짝수 번째 질의는 확인 중인 버리기 질의가 없으면 같은 질의를 버리기 확인으로도 냅니다. */
        void request( const hashed_string& agentType, const float3& start, const float3& end )
        {
            _pending = _pNavigation->requestPath( agentType, start, end );
            ++_requestCount;
            const bool bCancelTestDue = ( _requestCount % 2u ) == 0 && _cancelled.isValid() == false;
            if ( bCancelTestDue )
                _cancelled = _pNavigation->requestPath( agentType, start, end );
        }

        /** @brief 요청자가 사라질 때 줄에 남은 질의를 버립니다. 씬의 내비게이션보다 먼저 부른다(언리얼 `AbortAsyncFindPathRequest`). */
        void cancel()
        {
            _pending.cancel();
            _cancelled.cancel();
        }

        uint32 getLeakCount() const { return _leakCount; }

    private:
        SceneNavigationSubsystem* _pNavigation{ nullptr };
        NavPathTicket             _pending{};
        NavPathTicket             _cancelled{};
        uint32                    _requestCount{ 0 };
        uint32                    _leakCount{ 0 };
    };
} // namespace sw
