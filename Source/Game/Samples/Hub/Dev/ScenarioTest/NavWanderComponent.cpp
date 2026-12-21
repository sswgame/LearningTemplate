#include "pch.h"

#include "Game/Samples/Hub/Dev/ScenarioTest/NavWanderComponent.h"

#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Navigation/Component/NavMeshAgentComponent.h"
#include "Engine/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Object/GameObject/Tick/TickContext.h"

namespace sw
{
    namespace
    {
        struct NavWanderInternal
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
} // namespace sw

namespace sw
{
    NavWanderComponent::NavWanderComponent()
        : _random{}
        , _asyncPathTest{}
        , _retargetCount{ 0 }
        , _arrivalCount{ 0 }
        , _asyncPathResultCount{ 0 }
    {
    }

    void NavWanderComponent::setWander( const float3& homeCenter, const NavWanderSettings& settings )
    {
        _homeCenter = homeCenter;
        _wander     = settings;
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
        _random.setSeed( DeterministicRandom32::deriveSeed( _wander._seed, NavWanderInternal::kWanderSalt ) );
    }

    void NavWanderComponent::onEndPlay()
    {
        _asyncPathTest.cancel();
        Component::onEndPlay();
    }

    void NavWanderComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        NavMeshAgentComponent* pAgent = findSiblingComponent<NavMeshAgentComponent>();
        if ( pAgent == nullptr || _asyncPathTest.hasNavigation() == false )
            return;
        NavPath path;
        if ( _asyncPathTest.takeResult( path ) == PathRequestState::Ready )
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
        const float3  home    = getOwner()->getManager()->getWorldOrigin().toLocal( _homeCenter ); // 데이터가 적은 절대 자리다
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
                         &NavWanderInternal::sumWanderers<&NavWanderComponent::getArrivalCount>, Simulation );
    SW_AUTOMATION_WATCH( testbedNavWanderAsyncPathResults, "TestbedNav.WanderAsyncPathResults", "Async path queries the wanderers received a result for (all wanderers)",
                         &NavWanderInternal::sumWanderers<&NavWanderComponent::getAsyncPathResultCount>, Simulation );
    SW_AUTOMATION_WATCH( testbedNavWanderCancelLeaks, "TestbedNav.WanderCancelLeaks", "Cancelled async path queries that still delivered a result (must stay 0)",
                         &NavWanderInternal::sumWanderers<&NavWanderComponent::getCancelLeakCount>, Simulation );
} // namespace sw
