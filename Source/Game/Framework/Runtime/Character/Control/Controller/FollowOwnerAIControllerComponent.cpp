#include "pch.h"

#include "Game/Framework/Runtime/Character/Control/Controller/FollowOwnerAIControllerComponent.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Runtime/Base/Trigger/OccupantIndex.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

namespace sw
{
    namespace
    {
        struct FollowOwnerAIControllerComponentInternal
        {
            static constexpr BlackboardKey<bool>    kCalledKey{ "Called" }; ///< 휘파람을 들었다(트리가 닿으면 지운다)
            static constexpr BlackboardKey<float3>  kFollowPositionKey{ "FollowPosition" };
            static constexpr BlackboardKey<float32> kOwnerDistanceKey{ "OwnerDistance" };
        };
    } // namespace

    FollowOwnerAIControllerComponent::FollowOwnerAIControllerComponent( GameObject& owner )
        : AIControllerComponent{ owner }
    {
        using Internal = FollowOwnerAIControllerComponentInternal;
        requireBehaviorTree();
        getBlackboard().declare( Internal::kCalledKey, Internal::kFollowPositionKey, Internal::kOwnerDistanceKey );
    }

    void FollowOwnerAIControllerComponent::onRegister( GameObjectManager& manager )
    {
        AIControllerComponent::onRegister( manager );
        _indexSource = getOwner().getHandle();
        manager.acquireFrameSystem<OccupantIndex>();
    }

    void FollowOwnerAIControllerComponent::onUnregister( GameObjectManager& manager )
    {
        OccupantIndex* pIndex = OccupantIndex::find( manager );
        if ( pIndex != nullptr && _ownerObject.isValid() )
            pIndex->remove( OccupantRelation::Follow, _ownerObject, _indexSource );
        manager.releaseFrameSystem<OccupantIndex>();
        AIControllerComponent::onUnregister( manager );
    }

    void FollowOwnerAIControllerComponent::onBeginPlay()
    {
        AIControllerComponent::onBeginPlay();
        const GameObjectManager* pManager = findManager();
        OccupantIndex*           pIndex   = pManager != nullptr ? OccupantIndex::find( *pManager ) : nullptr;
        if ( pIndex != nullptr && _ownerObject.isValid() )
            pIndex->add( OccupantRelation::Follow, _ownerObject, _indexSource );
    }

    void FollowOwnerAIControllerComponent::setOwnerObject( const GameObjectHandle& owner )
    {
        if ( owner == _ownerObject )
            return;
        const GameObjectManager* pManager = findManager();
        OccupantIndex*           pIndex   = pManager != nullptr ? OccupantIndex::find( *pManager ) : nullptr;
        if ( pIndex != nullptr && _ownerObject.isValid() )
            pIndex->remove( OccupantRelation::Follow, _ownerObject, _indexSource );
        _ownerObject = owner;
        if ( pIndex != nullptr && _ownerObject.isValid() )
            pIndex->add( OccupantRelation::Follow, _ownerObject, _indexSource );
    }

    int32 FollowOwnerAIControllerComponent::recallFollowers( GameObjectManager& manager, const GameObjectHandle& owner )
    {
        const OccupantIndex*            pIndex      = OccupantIndex::find( manager );
        const vector<GameObjectHandle>* pListSource = pIndex != nullptr ? pIndex->findSources( OccupantRelation::Follow, owner ) : nullptr;
        if ( pListSource == nullptr )
            return 0;
        int32 calledCount = 0;
        for ( const GameObjectHandle& source : *pListSource )
        {
            GameObject*                       pObject = manager.resolveGameObject( source );
            FollowOwnerAIControllerComponent* pAI     = pObject != nullptr ? pObject->getComponent<FollowOwnerAIControllerComponent>() : nullptr;
            if ( pAI == nullptr )
                continue;
            pAI->recall();
            ++calledCount;
        }
        return calledCount;
    }

    void FollowOwnerAIControllerComponent::recall()
    {
        getBlackboard().set( FollowOwnerAIControllerComponentInternal::kCalledKey, true );
    }

    void FollowOwnerAIControllerComponent::updateBlackboard( const ControlFrameContext& /*context*/, const PawnComponent& pawn )
    {
        using Internal                      = FollowOwnerAIControllerComponentInternal;
        Blackboard&              blackboard = getBlackboard();
        const GameObjectManager* pManager   = pawn.findManager();
        const GameObject*        pOwner     = pManager != nullptr && _ownerObject.isValid() ? pManager->resolveGameObject( _ownerObject ) : nullptr;
        const SceneComponent*    pPawnRoot  = pawn.findOwnerScene();
        const SceneComponent*    pOwnerRoot = pOwner != nullptr ? pOwner->getPrimarySceneComponent() : nullptr;
        if ( pPawnRoot == nullptr || pOwnerRoot == nullptr )
        {
            blackboard.clearValue( Internal::kFollowPositionKey );
            blackboard.clearValue( Internal::kOwnerDistanceKey );
            return;
        }
        const float3 ownerPosition = pOwnerRoot->getWorldPosition();
        const float3 pawnPosition  = pPawnRoot->getWorldPosition();
        // 폰은 땅을 걷는다 — 목적지 높이는 폰의 것이고, 거리도 수평으로 잰다.
        blackboard.set( Internal::kFollowPositionKey, float3{ ownerPosition._x, pawnPosition._y, ownerPosition._z } );
        blackboard.set( Internal::kOwnerDistanceKey, float3::getHorizontalDistance( pawnPosition, ownerPosition ) );
    }

    void FollowOwnerAIControllerComponent::holdPosition( const PawnComponent& pawn )
    {
        using Internal                  = FollowOwnerAIControllerComponentInternal;
        const SceneComponent* pPawnRoot = pawn.findOwnerScene();
        if ( pPawnRoot == nullptr )
            return;
        Blackboard& blackboard = getBlackboard();
        blackboard.set( Internal::kFollowPositionKey, pPawnRoot->getWorldPosition() );
        blackboard.set( Internal::kOwnerDistanceKey, 0.0f );
        blackboard.clearValue( Internal::kCalledKey );
    }
} // namespace sw
