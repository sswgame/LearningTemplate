#include "pch.h"

#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Navigation/Component/NavMeshAgentComponent.h"
#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Samples/Hub/Dev/ScenarioTest/NavAsyncPathTestState.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 떠돌이(`NavWanderComponent`)의 떠돌기 설정입니다. */
    REFLECT()
    struct NavWanderSettings
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Tooltip = "Half size of the box the agent wanders in", Units = m )
        float32 _homeHalfExtent{ 10.0f };
        PROPERTY( Min = 0.0, Tooltip = "Farthest a new destination lies from the agent", Units = m )
        float32 _wanderRadius{ 6.0f };
        PROPERTY( Tooltip = "Seed of the destination sequence (mixed with the object name, so agents of one prefab walk apart)" )
        uint32 _seed{ 1 };
        PROPERTY( Tooltip = "Every Nth new destination also asks an async path query (0 = never)" )
        uint32 _asyncPathInterval{ 4 };
    };

    /**
     * @class NavWanderComponent
     * @brief 내비 부하 시나리오(`load/nav_crowd`)의 에이전트 하나 — 같은 오브젝트의 내비메시 에이전트가 멈추면 집 상자 안의 새 목적지를 겁니다. 몇 번에 한 번은 비동기 경로 질의를 함께 냅니다.
     * @details 자기 오브젝트만 만지므로(에이전트 요청은 그 오브젝트의 틱에서 불러도 된다) 1 천 개가 병렬 틱으로 돈다 — 한 컴포넌트가 다른 오브젝트 일을 대신하는 모양을 피한다.
     *          비동기 경로 질의는 결과를 받고(`TestbedNav.WanderAsyncPathResults`), 하나 걸러 곧 버리는 요청도 내어 구하는 중 버리는 경로에 부하를 건다.
     *          무작위의 씨앗은 설정의 씨앗과 오브젝트 이름을 섞은 것이라 실행마다 같은 목적지 열이고, 한 프리팹으로 세운 에이전트끼리는 다르다.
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

        PROPERTY( NoSave )
        DeterministicRandom32 _random;
        PROPERTY( NoSave )
        NavAsyncPathTestState _asyncPathTest; ///< 등록한 씬의 내비게이션(등록 동안), 결과를 기다리는 질의, 버릴 질의
        PROPERTY( NoSave )
        uint32 _retargetCount;
        PROPERTY( NoSave )
        uint32 _arrivalCount;
        PROPERTY( NoSave )
        uint32 _asyncPathResultCount;
    };

    namespace
    {
        struct NavWanderComponentInternal
        {
            /** @brief 떠돌기 수열의 씨앗을 섞는 값입니다(같은 씨앗을 쓰는 다른 수열과 겹치지 않게). */
            static constexpr uint32 kWanderSalt = 0x57414e44u; // "WAND"

            /** @brief 씬의 떠돌이마다 @p read 로 읽은 수를 더합니다. 씬이 없으면 false 입니다. */
            template <uint32 ( NavWanderComponent::*Read )() const>
            [[nodiscard]] static bool sumWanderers( const GameObjectManager* pManager, float64& outValue )
            {
                if ( pManager == nullptr )
                    return false;
                uint64 total = 0;
                for ( const NavWanderComponent* pWander : pManager->getComponentRegistry().getAll<NavWanderComponent>() )
                {
                    total += ( pWander->*Read )();
                }
                outValue = static_cast<float64>( total );
                return true;
            }
        };
    } // namespace

    NavWanderComponent::NavWanderComponent( GameObject& owner )
        : Component{ owner }
        , _random{}
        , _asyncPathTest{}
        , _retargetCount{ 0 }
        , _arrivalCount{ 0 }
        , _asyncPathResultCount{ 0 }
    {
    }

    void NavWanderComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        _asyncPathTest.setNavigation( &manager.getSubsystem<SceneNavigationSubsystem>() );
    }

    void NavWanderComponent::onUnregister( GameObjectManager& manager )
    {
        _asyncPathTest.setNavigation( nullptr );
        Component::onUnregister( manager );
    }

    void NavWanderComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        // 한 프리팹으로 세운 에이전트는 씨앗 칸이 같다. 이름을 섞지 않으면 모두 같은 쪽으로 걷는다.
        const uint32 wanderSeed = DeterministicRandom32::deriveSeed( _wander._seed, NavWanderComponentInternal::kWanderSalt );
        _random.setSeed( DeterministicRandom32::deriveSeed( wanderSeed, static_cast<uint32>( getOwner().getName().getHash() ) ) );
    }

    void NavWanderComponent::onEndPlay()
    {
        _asyncPathTest.cancel();
        Component::onEndPlay();
    }

    void NavWanderComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        NavMeshAgentComponent* pAgent = getOwner().getComponent<NavMeshAgentComponent>();
        if ( pAgent == nullptr || _asyncPathTest.hasNavigation() == false )
            return;
        NavPath path;
        if ( _asyncPathTest.takeResult( path ) == AsyncLoadState::Ready )
            ++_asyncPathResultCount;
        const NavMoveStatus status = pAgent->getMoveStatus();
        if ( status == NavMoveStatus::Moving )
            return;
        if ( status == NavMoveStatus::Arrived )
            ++_arrivalCount;
        retarget( *pAgent );
    }

    void NavWanderComponent::retarget( NavMeshAgentComponent& agent )
    {
        const float3  from    = agent.getAgentPosition();
        const float3  home    = getOwner().getManager()->getWorldOrigin().toLocal( _homeCenter ); // 데이터가 적은 절대 자리다
        const float32 minX    = home._x - _wander._homeHalfExtent;
        const float32 maxX    = home._x + _wander._homeHalfExtent;
        const float32 minZ    = home._z - _wander._homeHalfExtent;
        const float32 maxZ    = home._z + _wander._homeHalfExtent;
        const float32 offsetX = _random.nextRange( -_wander._wanderRadius, _wander._wanderRadius );
        const float32 offsetZ = _random.nextRange( -_wander._wanderRadius, _wander._wanderRadius );
        const float3  destination{ MathUtil::clamp( from._x + offsetX, minX, maxX ), from._y, MathUtil::clamp( from._z + offsetZ, minZ, maxZ ) };
        agent.setDestination( destination );
        ++_retargetCount;
        const uint32 interval      = _wander._asyncPathInterval;
        const bool   bAsyncPathDue = interval > 0 && ( _retargetCount % interval ) == 0 && _asyncPathTest.isWaiting() == false;
        if ( bAsyncPathDue )
            _asyncPathTest.request( agent.getAgentType(), from, destination );
    }

    SW_AUTOMATION_WATCH( testbedNavWanderArrivals, "TestbedNav.WanderArrivals", "Destinations the wandering navmesh agents reached so far (all wanderers)",
                         &NavWanderComponentInternal::sumWanderers<&NavWanderComponent::getArrivalCount>, Simulation );
    SW_AUTOMATION_WATCH( testbedNavWanderAsyncPathResults, "TestbedNav.WanderAsyncPathResults", "Async path queries the wanderers received a result for (all wanderers)",
                         &NavWanderComponentInternal::sumWanderers<&NavWanderComponent::getAsyncPathResultCount>, Simulation );
} // namespace sw

#include "NavWanderComponent.cpp.gen.inl"
