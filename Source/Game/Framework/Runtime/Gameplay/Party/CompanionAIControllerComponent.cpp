#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Party/CompanionAIControllerComponent.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/PickupComponent.h"
#include "Game/Framework/Runtime/Gameplay/Party/CoopActionComponent.h"
#include "Game/Framework/Runtime/Gameplay/Party/CoopGroupComponent.h"
#include "Game/Framework/Runtime/Gameplay/Party/PartyComponent.h"

namespace sw
{
    CompanionAIControllerComponent::CompanionAIControllerComponent( GameObject& owner )
        : FollowOwnerAIControllerComponent{ owner }
    {
        getBlackboard().declare( kOrderWaitKey, kOrderAttackKey, PickupComponent::kPositionKey, PickupComponent::kDistanceKey, kCoopPositionKey, kCoopDistanceKey,
                                 kPostPositionKey, kPostDistanceKey, kTargetPositionKey, kTargetDistanceKey );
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
        blackboard.clearValue( PickupComponent::kPositionKey );
        blackboard.clearValue( PickupComponent::kDistanceKey );
        blackboard.clearValue( kCoopPositionKey );
        blackboard.clearValue( kCoopDistanceKey );
        blackboard.clearValue( kPostPositionKey );
        blackboard.clearValue( kPostDistanceKey );
        blackboard.clearValue( kTargetPositionKey );
        blackboard.clearValue( kTargetDistanceKey );

        GameObjectManager* const pManager     = findMutableManager();
        const GameObject*        pPartyObject = pManager != nullptr && _party.isValid() ? pManager->resolveGameObject( _party ) : nullptr;
        const PartyComponent*    pParty       = pPartyObject != nullptr ? pPartyObject->getComponent<PartyComponent>() : nullptr;
        const PartyMember*       pMember      = pParty != nullptr ? pParty->findMember( _memberID ) : nullptr;
        const CharacterDef*      pDef         = pMember != nullptr ? pParty->findDefinition( _memberID ) : nullptr;
        if ( pDef == nullptr )
            return;
        const CharacterRecruitDef& rule = *pDef->_recruit;
        if ( pMember->_order == PartyOrder::Wait )
        {
            blackboard.set( kOrderWaitKey, true );
        }
        else if ( pMember->_order == PartyOrder::Attack )
        {
            blackboard.set( kOrderAttackKey, true );
            writeMarkedTarget( *pManager, pawn, pMember->_attackTarget );
        }
        if ( rule._type == PartyMemberType::Companion )
            writeCoopSense( *pManager, pawn, pMember->_order != PartyOrder::Wait );

        GameObject* pOwner = getOwnerObject().isValid() ? pManager->resolveGameObject( getOwnerObject() ) : nullptr;
        // 효과 걸기 · 줍기는 서버의 일이다(넷 클라이언트의 편성은 받은 상태다)
        if ( pOwner == nullptr || GameplayAuthorityInfo::hasAuthority( GameplayAuthority::Server, *pManager ) == false )
            return;
        keepEffect( rule._buffEffect.key(), *pOwner );
        // 협동 기술은 조건(호감 단계)이 참인 동안만 다시 건다 — 거짓이 되거나 몸이 걷히면 효과의 지속 시간 뒤에 거둬진다.
        if ( pParty->isCoopReady( _memberID ) )
            keepEffect( rule._coopEffect.key(), *pOwner );
        const SceneComponent* pPawnRoot  = pawn.findOwnerScene();
        const SceneComponent* pOwnerRoot = pOwner->getPrimarySceneComponent();
        const bool            bHasRoots  = pPawnRoot != nullptr && pOwnerRoot != nullptr;
        if ( pMember->_bPosted && pPawnRoot != nullptr )
        {
            const float3 post = pManager->getWorldOrigin().toLocal( pMember->_post );
            blackboard.set( kPostPositionKey, post );
            blackboard.set( kPostDistanceKey, float3::getHorizontalDistance( pPawnRoot->getWorldPosition(), post ) );
        }
        if ( rule._type == PartyMemberType::Pet && bHasRoots )
        {
            const PickupComponent::Search search{ pOwnerRoot->getWorldPosition(), pPawnRoot->getWorldPosition(), _fetchRadius, _pickupReach };
            (void)PickupComponent::collectNearest( blackboard, *pManager, *pPartyObject, search, _refusedPickup ); // 받지 않은 것은 `_refusedPickup` 에 남아 건너뛴다
        }
    }

    void CompanionAIControllerComponent::writeMarkedTarget( const GameObjectManager& manager, const PawnComponent& pawn, const GameObjectHandle& target )
    {
        const GameObject* const     pTarget = target.isValid() ? manager.resolveGameObject( target ) : nullptr;
        const SceneComponent* const pThere  = pTarget != nullptr ? pTarget->getPrimarySceneComponent() : nullptr;
        const SceneComponent* const pHere   = pawn.findOwnerScene();
        const bool                  bPlaced = pThere != nullptr && pHere != nullptr;
        if ( bPlaced == false || CoopGroupComponent::isAlly( pawn.getOwner(), *pTarget ) )
            return;
        const AbilitySystemComponent* const pAbility = pTarget->getComponent<AbilitySystemComponent>();
        if ( pAbility != nullptr )
        {
            const HealthReading reading = pAbility->getHealthReading();
            if ( reading._bHasHealth == SW_TRUE && reading._bDead == SW_TRUE )
                return; // 쓰러진 대상은 노리지 않는다
        }
        // 폰은 땅을 걷는다: 목적지 높이는 폰의 것이고, 거리도 수평으로 잰다
        const float3 pawnPosition   = pHere->getWorldPosition();
        const float3 targetPosition = pThere->getWorldPosition();
        getBlackboard().set( kTargetPositionKey, float3{ targetPosition._x, pawnPosition._y, targetPosition._z } );
        getBlackboard().set( kTargetDistanceKey, float3::getHorizontalDistance( pawnPosition, targetPosition ) );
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
            (void)pAbility->applyEffectSpecToSelf( pAbility->makeOutgoingSpec( pEffect ) ); // 주인 태그에 막히면 안 걸리는 것이 규칙이다
    }

} // namespace sw
