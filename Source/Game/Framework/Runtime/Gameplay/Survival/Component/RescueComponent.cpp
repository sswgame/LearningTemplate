#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Survival/Component/RescueComponent.h"

#include "Core/Log/Logger.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Character/Control/Controller/FollowOwnerAIControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/Component/ThreatComponent.h"

namespace sw
{
    namespace
    {
        struct RescueComponentInternal
        {
            /** @brief @p pawnObject 를 쥔 따라가기 조종자입니다. 없으면 nullptr 입니다. */
            static FollowOwnerAIControllerComponent* findFollower( const GameObjectManager& manager, const GameObject& pawnObject )
            {
                const GameObject* pController = PawnComponent::findControllerObject( manager, pawnObject );
                return pController != nullptr ? pController->getComponent<FollowOwnerAIControllerComponent>() : nullptr;
            }
        };
    } // namespace

    RescueComponent::RescueComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void RescueComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _usedSubscription = InteractableComponent::listenCompleted<&RescueComponent::handleUsed>( *this );
    }

    void RescueComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _rescuer.isValid() == false )
            return;
        context.deferPostTickOnComponent( *this, []( RescueComponent& self, GameObjectManager& manager )
        { (void)self.followRescuer( manager ); } ); // 조종자가 아직 없으면 다음 틱에 다시
    }

    bool RescueComponent::followRescuer( const GameObjectManager& manager )
    {
        FollowOwnerAIControllerComponent* pFollower = RescueComponentInternal::findFollower( manager, getOwner() );
        if ( pFollower == nullptr )
            return false;
        pFollower->setOwnerObject( _rescuer );
        return true;
    }

    bool RescueComponent::rescue( const GameObject& rescuer )
    {
        const GameObjectManager* pManager = findManager();
        const SceneComponent*    pScene   = getOwner().getPrimarySceneComponent();
        if ( pManager == nullptr || pScene == nullptr )
            return false;
        const float3 position = pScene->getWorldPosition();
        for ( const ThreatComponent* pThreat : pManager->getComponentRegistry().getAll<ThreatComponent>() )
        {
            const SceneComponent* pOther    = pThreat->getOwner().getPrimarySceneComponent();
            const bool            bHarmless = pThreat->isDead() || pThreat->isDormant();
            if ( pOther == nullptr || bHarmless )
                continue;
            const float3 other = pOther->getWorldPosition();
            if ( float3{ other._x - position._x, 0.0f, other._z - position._z }.getLength() <= _safeRadius )
            {
                SW_LOG_INFO_ID( "Rescue.NotSafe", "'%#' stays: '%#' is still near", getOwnerName().c_str(), pThreat->getOwnerName().c_str() );
                return false;
            }
        }
        _rescuer = rescuer.getHandle();
        if ( followRescuer( *pManager ) == false )
        {
            SW_LOG_ERROR_ID( "Rescue.NoFollower", "'%#': a rescued pawn needs a FollowOwnerAIControllerComponent possessing it", getOwnerName().c_str() );
            _rescuer = {};
            return false;
        }
        return true;
    }

    bool RescueComponent::isFollowing() const
    {
        const GameObjectManager* pManager = findManager();
        if ( pManager == nullptr )
            return false;
        const FollowOwnerAIControllerComponent* pFollower = RescueComponentInternal::findFollower( *pManager, getOwner() );
        return pFollower != nullptr && pFollower->getOwnerObject().isValid();
    }
} // namespace sw
