/**
 * @file NavWanderComponent.h
 * @brief 내비 부하 시나리오(`load/nav_crowd`)의 에이전트 하나 — 같은 오브젝트의 내비메시 에이전트가 멈추면 둘레의 새 목적지를 겁니다. 몇 번에 한 번은 비동기 경로 질의를 함께 냅니다.
 * @details 자기 오브젝트만 만지므로(에이전트 요청은 그 오브젝트의 틱에서 불러도 된다) 1 천 개가 병렬 틱으로 돈다 — 한 컴포넌트가 다른 오브젝트 일을 대신하는 모양을 피한다.
 *          비동기 경로 질의는 결과를 받고(`TestbedNav.WanderAsyncPathResults`), 하나 걸러 곧 버리는 요청도 내어 구하는 중 버리는 경로에 부하를 건다.
 *          무작위는 오브젝트마다 씨앗 하나라 실행마다 같은 목적지 열이다.
 *          비동기 경로 질의 테스트 상태(`NavAsyncPathTestState`)는 탐침(`NavPathTestComponent`)도 함께 쓴다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Navigation/Scene/NavPathSolver.h"
#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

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
        PathRequestState takeResult( NavPath& outPath )
        {
            _cancelled.cancel();
            if ( _pending.isValid() == false )
                return PathRequestState::Unknown;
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

    /** @brief 떠돌기 설정입니다. 떠돌이(`NavWanderComponent`)와 그것을 세우는 스포너(`NavCrowdSpawnerComponent`)가 같은 칸을 쓴다. */
    REFLECT()
    struct NavWanderSettings
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Tooltip = "Half size of the box the agent wanders in (the spawner also spawns its agents in it)", Units = m )
        float32 _homeHalfExtent{ 10.0f };
        PROPERTY( Min = 0.0, Tooltip = "Farthest a new destination lies from the agent", Units = m )
        float32 _wanderRadius{ 6.0f };
        PROPERTY( Tooltip = "Seed of the destination sequence (same seed, same walk; the spawner mixes in the agent index)" )
        uint32 _seed{ 1 };
        PROPERTY( Tooltip = "Every Nth new destination also asks an async path query (0 = never)" )
        uint32 _asyncPathInterval{ 4 };
    };

    /**
     * @class NavWanderComponent
     * @brief 집 상자 안에서 둘레를 떠도는 에이전트입니다. 파일 머리말 참고.
     */
    REFLECT()
    class NavWanderComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( NavWanderComponent );

        explicit NavWanderComponent( GameObject& owner );
        ~NavWanderComponent() override = default;

        void onBeginPlay() override;
        void onEndPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief 집 상자 가운데와 떠돌기 설정을 정합니다. 플레이 전에 부릅니다. */
        void setWander( const float3& homeCenter, const NavWanderSettings& settings );

        uint32 getArrivalCount() const { return _arrivalCount; }
        uint32 getAsyncPathResultCount() const { return _asyncPathResultCount; }

    protected:
        void onRegister( GameObjectManager& manager ) override;
        void onUnregister( GameObjectManager& manager ) override;

    private:
        /** @brief 지금 자리 둘레의 새 목적지를 겁니다(집 상자 안). 간격이 되면 그 경로를 비동기로 함께 묻습니다. */
        void retarget( NavMeshAgentComponent& agent );

    private:
        PROPERTY( Category = "Wander", Tooltip = "Centre of the box the agent wanders in", Units = m )
        float3 _homeCenter{};
        PROPERTY( Category = "Wander", DisplayName = "Wander" )
        NavWanderSettings _wander;

        PROPERTY( Transient )
        DeterministicRandom32 _random;
        PROPERTY( Transient )
        NavAsyncPathTestState _asyncPathTest; ///< 등록한 씬의 내비게이션(등록 동안), 결과를 기다리는 질의, 버릴 질의
        PROPERTY( Transient )
        uint32 _retargetCount;
        PROPERTY( Transient )
        uint32 _arrivalCount;
        PROPERTY( Transient )
        uint32 _asyncPathResultCount;
    };
} // namespace sw
