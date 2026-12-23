#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Navigation/Component/NavMeshAgentComponent.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"

#include "Game/Samples/Hub/Dev/ScenarioTest/CrowdGridLayout.h"
#include "Game/Samples/Hub/Dev/ScenarioTest/NavWanderComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class NavCrowdSpawnerComponent
     * @brief 떠돌이 에이전트 N 개를 이 오브젝트 둘레의 집 상자에 세웁니다(내비 부하 시나리오 `load/nav_crowd`).
     */
    REFLECT()
    class NavCrowdSpawnerComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit NavCrowdSpawnerComponent( GameObject& owner );
        ~NavCrowdSpawnerComponent() override = default;

        void onBeginPlay() override;

    private:
        /** @brief 에이전트를 격자로 세웁니다(구조 변경 — 틱 밖에서 돈다). */
        void spawnAgents( GameObjectManager& manager );

    private:
        PROPERTY( Category = "Crowd", DisplayName = "Agent Type", Tooltip = "Navmesh agent kind of the spawned agents" )
        hashed_string _agentType{};
        PROPERTY( Category = "Crowd", Min = 0, Tooltip = "How many wandering agents to spawn" )
        uint32 _agentCount{ 0 };
        PROPERTY( Category = "Crowd", Min = 0.0, Tooltip = "Top speed of each agent", Units = "m/s" )
        float32 _maxSpeed{ 3.5f };
        PROPERTY( Category = "Crowd", DisplayName = "Wander", Tooltip = "Wander settings of every agent; the home box is centred on this object" )
        NavWanderSettings _wander;
    };

    NavCrowdSpawnerComponent::NavCrowdSpawnerComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void NavCrowdSpawnerComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        const GameObjectManager* pManager = getOwner().getManager();
        if ( pManager == nullptr || _agentCount == 0 )
            return;
        pManager->executeOrDeferPostTickOnComponent( *this, []( NavCrowdSpawnerComponent& self, GameObjectManager& manager )
        { self.spawnAgents( manager ); } );
    }

    void NavCrowdSpawnerComponent::spawnAgents( GameObjectManager& manager )
    {
        const SceneComponent* pScene = getOwner().getPrimarySceneComponent();
        const float3          center = pScene != nullptr ? pScene->getWorldPosition() : float3{};
        const CrowdGridLayout grid( _agentCount, _wander._homeHalfExtent );
        const float3          homeCenter = manager.getWorldOrigin().toAbsolute( center ); // 떠돌이는 집 가운데를 절대 자리로 든다
        for ( uint32 index = 0; index < _agentCount; ++index )
        {
            GameObject* pObject = manager.createGameObject( hashed_string( "NavWanderer" ) );
            if ( pObject == nullptr )
                continue;
            SceneComponent*        pBody     = pObject->addComponent<SceneComponent>();
            NavMeshAgentComponent* pAgent    = pObject->addComponent<NavMeshAgentComponent>();
            NavWanderComponent*    pWander   = pObject->addComponent<NavWanderComponent>();
            const bool             bAllAdded = pBody != nullptr && pAgent != nullptr && pWander != nullptr;
            if ( bAllAdded == false )
                continue;
            pBody->setLocalPosition( center + grid.computeCellOffset( index ) );
            pAgent->setAgentType( _agentType );
            pAgent->setMaxSpeed( _maxSpeed );
            pAgent->setDriveMode( NavAgentDriveMode::Transform );
            NavWanderSettings agentWander = _wander;
            agentWander._seed             = DeterministicRandom32::deriveSeed( _wander._seed, index );
            pWander->setWander( homeCenter, agentWander );
        }
    }
} // namespace sw

#include "NavCrowdSpawnerComponent.cpp.gen.inl"
