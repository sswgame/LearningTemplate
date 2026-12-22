#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Zone/ZoneOccupantIndex.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSpatialGridSubsystem.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

namespace sw
{
    void ZoneOccupantIndex::addLayerReader( GameObjectManager& manager )
    {
        SceneSpatialGridSubsystem& grid = manager.getSubsystem<SceneSpatialGridSubsystem>();
        grid.addLayerReader( PhysicsComponent::getCharacterSpatialLayer() );
        grid.addLayerReader( PhysicsComponent::getBodySpatialLayer() );
    }

    void ZoneOccupantIndex::removeLayerReader( GameObjectManager& manager )
    {
        SceneSpatialGridSubsystem& grid = manager.getSubsystem<SceneSpatialGridSubsystem>();
        grid.removeLayerReader( PhysicsComponent::getCharacterSpatialLayer() );
        grid.removeLayerReader( PhysicsComponent::getBodySpatialLayer() );
    }

    void ZoneOccupantIndex::queryCandidates( GameObjectManager& manager, float32 cellSize, float32 minX, float32 minZ, float32 maxX, float32 maxZ, vector<Component*>& inoutListKey,
                                             vector<ZoneOccupantCandidate>& outListCandidate )
    {
        outListCandidate.clear();
        SceneSpatialGridSubsystem&  grid           = manager.getSubsystem<SceneSpatialGridSubsystem>();
        const SpatialGridLayerDesc& characterLayer = PhysicsComponent::getCharacterSpatialLayer();
        const SpatialGridLayerDesc& bodyLayer      = PhysicsComponent::getBodySpatialLayer();
        grid.requireCellSize( characterLayer, cellSize );
        grid.requireCellSize( bodyLayer, cellSize );
        // 볼륨이 사용자로 셌고 셀이 0 보다 크니 맞추는 층이다. 아니면 볼륨이 사용자를 세지 않은 것이다.
        SW_ASSERT( grid.isActive( characterLayer ) && grid.isActive( bodyLayer ) );
        if ( grid.isActive( characterLayer ) == false || grid.isActive( bodyLayer ) == false )
            return;

        // 이 층들의 열쇠는 물리 컴포넌트 자신이다(`PhysicsComponent::onRegister`).
        grid.query( characterLayer, minX, minZ, maxX, maxZ, inoutListKey );
        for ( Component* pKey : inoutListKey )
        {
            const CharacterControllerComponent* pController = static_cast<const CharacterControllerComponent*>( pKey );
            GameObject*                         pObject     = pController->getOwner();
            // 시뮬레이션 밖(지워질 개체 · 바닥 없는 셀 위라 쥔 개체)은 이번 프레임부터 안에 없다 — 물리 트리거가 바디를 놓아 내는 이탈과 같은 규칙이다(꺼진 열쇠는 격자 질의가 이미 뺀다).
            if ( pObject != nullptr && pController->isSimulated() )
                outListCandidate.push_back( ZoneOccupantCandidate{ pObject, pController, nullptr } );
        }
        grid.query( bodyLayer, minX, minZ, maxX, maxZ, inoutListKey );
        for ( Component* pKey : inoutListKey )
        {
            const RigidBodyComponent* pBody      = static_cast<const RigidBodyComponent*>( pKey );
            GameObject*               pObject    = pBody->getOwner();
            const bool                bDynamic   = pBody->getBodyType() == PhysicsBodyType::Dynamic && pBody->isTrigger() == false;
            const bool                bSimulated = bDynamic && pBody->isSimulated();
            const bool                bLooseBody = bSimulated && pObject != nullptr && pObject->getComponent<CharacterControllerComponent>() == nullptr;
            if ( bLooseBody == false )
                continue;
            outListCandidate.push_back( ZoneOccupantCandidate{ pObject, nullptr, pBody } );
        }
    }
} // namespace sw
