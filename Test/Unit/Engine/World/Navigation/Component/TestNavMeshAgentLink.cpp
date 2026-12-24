// NavMeshAgentLinkTest — 링크를 넘은 에이전트는 옛 자리의 경로를 버린다(nogpu, 헤드리스).
#include "pch.h"

#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Navigation/Component/NavMeshAgentComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/SceneLinkTransform.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestNavMeshAgentLink )

using namespace sw;

/** @brief [NavMeshAgentLinkTest] 넘은 에이전트는 멈추고, 남의 넘기에는 그대로다 */
SW_TEST_CASE( NavMeshAgentLinkTest, TraversalStopsOnlyTheTravelingAgent )
{
    GameObjectManager manager;
    GameObject*       pAgentObject = manager.createGameObject( hashed_string( "Agent" ) );
    (void)pAgentObject->addComponent<SceneComponent>();
    NavMeshAgentComponent* pAgent = pAgentObject->addComponent<NavMeshAgentComponent>();
    GameObject*            pOther = manager.createGameObject( hashed_string( "Other" ) );
    (void)pOther->addComponent<SceneComponent>();
    pAgent->setDestination( float3{ 5.0f, 0.0f, 0.0f } );
    const SceneLinkTransform link = SceneLinkTransform::make( float3{}, quaternion::Identity, float3{ 20.0f, 0.0f, 0.0f }, quaternion::Identity, true );

    manager.traverseLink( *pOther, link );
    SW_EXPECT_TRUE( pAgent->getMoveStatus() == NavMoveStatus::Moving );
    manager.traverseLink( *pAgentObject, link );
    SW_EXPECT_TRUE( pAgent->getMoveStatus() == NavMoveStatus::Idle );
}

SW_TEST_FILE_END()
