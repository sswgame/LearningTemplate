#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Party/CompanionAIControllerComponent.h"

#include "Core/Algorithm/NearestTracker.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/PickupComponent.h"
#include "Game/Framework/Runtime/Gameplay/Party/CoopActionComponent.h"
#include "Game/Framework/Runtime/Gameplay/Party/PartyComponent.h"

namespace sw
{
    CompanionAIControllerComponent::CompanionAIControllerComponent( GameObject& owner )
        : FollowOwnerAIControllerComponent{ owner }
    {
        getBlackboard().declare( kOrderWaitKey, kOrderAttackKey, kPickupPositionKey, kPickupDistanceKey, kCoopPositionKey, kCoopDistanceKey );
    }

    void CompanionAIControllerComponent::bind( const GameObjectHandle& party, const hashed_string& memberID )
    {
        _party         = party;
        _memberID      = memberID;
        _refusedPickup = GameObjectHandle{};
    }

    void CompanionAIControllerComponent::updateBlackboard( const ControlFrameContext& context, const PawnComponent& pawn )
    {
        FollowOwnerAIControllerComponent::updateBlackboard( context, pawn );
        Blackboard& blackboard = getBlackboard();
        blackboard.clearValue( kOrderWaitKey );
        blackboard.clearValue( kOrderAttackKey );
        blackboard.clearValue( kPickupPositionKey );
        blackboard.clearValue( kPickupDistanceKey );
        blackboard.clearValue( kCoopPositionKey );
        blackboard.clearValue( kCoopDistanceKey );

        GameObjectManager* const pManager     = findMutableManager();
        const GameObject*        pPartyObject = pManager != nullptr && _party.isValid() ? pManager->resolveGameObject( _party ) : nullptr;
        const PartyComponent*    pParty       = pPartyObject != nullptr ? pPartyObject->getComponent<PartyComponent>() : nullptr;
        const PartyMember*       pMember      = pParty != nullptr ? pParty->findMember( _memberID ) : nullptr;
        const PartyMemberDef*    pDef         = pMember != nullptr ? pParty->findDefinition( _memberID ) : nullptr;
        if ( pDef == nullptr )
            return;
        if ( pMember->_order == PartyOrder::Wait )
            blackboard.set( kOrderWaitKey, true );
        else if ( pMember->_order == PartyOrder::Attack )
            blackboard.set( kOrderAttackKey, true );
        if ( pDef->_kind == PartyMemberKind::Companion )
            writeCoopSense( *pManager, pawn, pMember->_order != PartyOrder::Wait );

        GameObject* pOwner = getOwnerObject().isValid() ? pManager->resolveGameObject( getOwnerObject() ) : nullptr;
        if ( pOwner == nullptr )
            return;
        keepEffect( pDef->_buffEffect.key(), *pOwner );
        // 협동 기술은 조건(호감 단계)이 참인 동안만 다시 건다 — 거짓이 되거나 몸이 걷히면 효과의 지속 시간 뒤에 거둬진다.
        if ( pParty->isCoopReady( _memberID ) )
            keepEffect( pDef->_coopEffect.key(), *pOwner );
        const SceneComponent* pPawnRoot  = pawn.findOwnerScene();
        const SceneComponent* pOwnerRoot = pOwner->getPrimarySceneComponent();
        const bool            bHasRoots  = pPawnRoot != nullptr && pOwnerRoot != nullptr;
        if ( pDef->_kind == PartyMemberKind::Pet && bHasRoots )
            collectPickup( *pManager, *pPartyObject, pPawnRoot->getWorldPosition(), pOwnerRoot->getWorldPosition() );
    }

    void CompanionAIControllerComponent::writeCoopSense( GameObjectManager& manager, const PawnComponent& pawn, bool bAssist )
    {
        const SceneComponent* pRoot = pawn.findOwnerScene();
        if ( pRoot == nullptr )
            return;
        const GameObjectHandle helper = pawn.getOwner().getHandle();
        for ( CoopActionComponent* pAction : manager.getComponentRegistry().getAll<CoopActionComponent>() )
        {
            if ( bAssist == false )
            {
                pAction->releaseRole( helper );
                continue;
            }
            const optional<float3> spot = pAction->claimRole( helper );
            if ( spot.has_value() == false )
                continue;
            getBlackboard().set( kCoopPositionKey, *spot );
            getBlackboard().set( kCoopDistanceKey, float3::getHorizontalDistance( pRoot->getWorldPosition(), *spot ) );
            return;
        }
    }

    void CompanionAIControllerComponent::keepEffect( const hashed_string& effectID, GameObject& owner )
    {
        if ( effectID.empty() )
            return;
        AbilitySystemComponent* pAbility = owner.getComponent<AbilitySystemComponent>();
        const AbilityCatalog*   pCatalog = pAbility != nullptr ? pAbility->findCatalog() : nullptr;
        if ( pCatalog == nullptr || pAbility->countEffectStacks( effectID ) > 0 )
            return;
        const shared_ptr<const AbilityEffectDef> pEffect = pCatalog->findEffect( effectID );
        if ( pEffect != nullptr )
            (void)pAbility->applyGameplayEffectSpecToSelf( pAbility->makeOutgoingSpec( pEffect ) ); // 주인 태그에 막히면 안 걸리는 것이 규칙이다
    }

    void CompanionAIControllerComponent::collectPickup( GameObjectManager& manager, const GameObject& bagOwner, const float3& petPosition, const float3& ownerPosition )
    {
        NearestTracker<PickupComponent*, NearestTie::Last> nearest( _fetchRadius );
        for ( PickupComponent* pPickup : manager.getComponentRegistry().getAll<PickupComponent>() )
        {
            const GameObject&     object         = pPickup->getOwner();
            const SceneComponent* pRoot          = object.getPrimarySceneComponent();
            const bool            bNothingToTake = pRoot == nullptr || pPickup->getItem().isEmpty();
            if ( bNothingToTake || object.getHandle() == _refusedPickup )
                continue;
            nearest.offer( float3::getDistance( ownerPosition, pRoot->getWorldPosition() ), pPickup );
        }
        if ( nearest.getBest().has_value() == false )
            return;
        PickupComponent* const pTarget  = *nearest.getBest();
        const float3           position = pTarget->getOwner().getPrimarySceneComponent()->getWorldPosition();
        const float32          distance = float3::getDistance( petPosition, position );
        if ( distance <= _pickupReach )
        {
            const GameObjectHandle handle = pTarget->getOwner().getHandle();
            if ( pTarget->giveTo( bagOwner ) == false )
                _refusedPickup = handle;
            return;
        }
        getBlackboard().set( kPickupPositionKey, position );
        getBlackboard().set( kPickupDistanceKey, distance );
    }
} // namespace sw
