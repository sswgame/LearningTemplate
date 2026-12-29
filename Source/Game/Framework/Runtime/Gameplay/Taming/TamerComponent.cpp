#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Taming/TamerComponent.h"

#include "Core/Algorithm/NearestTracker.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Taming/TameableComponent.h"
#include "Game/Framework/Runtime/Gameplay/Taming/TamingRosterComponent.h"

namespace sw
{
    TamerComponent::TamerComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void TamerComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr || pPawn->getIntent()._listTrigger.empty() )
            return;
        // 버튼이 발동한 프레임에만 미룬다(남의 오브젝트를 바꾸고 생물을 세우거나 지우는 사건). 어느 버튼인지는 틱 뒤 작업이 같은 의도에서 읽는다 —
        // 의도는 조종 시스템이 다음 틱 전에 다시 쓸 때까지 그대로다(`RadialWheelComponent::applyInput` 과 같은 꼴).
        context.deferPostTickOnComponent( *this, []( TamerComponent& self, GameObjectManager& manager )
        { self.runPending( manager ); } );
    }

    void TamerComponent::runPending( GameObjectManager& manager )
    {
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr )
            return;
        const bool bTame   = pPawn->wasNamedButtonTriggered( _tameButton );
        const bool bFeed   = pPawn->wasNamedButtonTriggered( _feedButton );
        const bool bOrder  = pPawn->wasNamedButtonTriggered( _orderButton );
        const bool bStore  = pPawn->wasNamedButtonTriggered( _storeButton );
        const bool bSummon = pPawn->wasNamedButtonTriggered( _summonButton );

        TamingRosterComponent* const pRoster = getOwner().getComponent<TamingRosterComponent>();
        if ( bTame )
        {
            TameableComponent* const pWild = findNearest( manager, false );
            if ( pWild != nullptr )
                (void)pWild->tame( getOwner() ); // 결과는 생물의 감시 값 · 로그로 본다
        }
        const bool               bForMine = bFeed || bOrder || bStore;
        TameableComponent* const pMine    = bForMine ? findNearest( manager, true ) : nullptr;
        if ( pMine != nullptr && bFeed )
            (void)pMine->feed( getOwner() );
        if ( pMine != nullptr && bOrder )
            (void)pMine->cycleOrder( getOwner() );
        const bool bStoreMine = bStore && pRoster != nullptr;
        if ( pMine != nullptr && bStoreMine )
            (void)pRoster->store( pMine->getOwner() ); // 거절 사유는 보관함이 남긴다
        if ( bSummon && pRoster != nullptr )
            (void)pRoster->summon( 0 );
    }

    TameableComponent* TamerComponent::findNearest( GameObjectManager& manager, bool bMine ) const
    {
        const SceneComponent* const pRoot = findOwnerScene();
        if ( pRoot == nullptr )
            return nullptr;
        const float3                                          position = pRoot->getWorldPosition();
        NearestTracker<TameableComponent*, NearestTie::First> nearest;
        for ( TameableComponent* pTameable : manager.getComponentRegistry().getAll<TameableComponent>() )
        {
            const bool bOther = pTameable != nullptr && &pTameable->getOwner() != &getOwner();
            if ( bOther == false || pTameable->isActiveInHierarchy() == false )
                continue;
            const bool bOwned  = pTameable->isTamed() && pTameable->getTamer() == getOwner().getHandle();
            const bool bWanted = bMine ? bOwned : pTameable->isTamed() == false;
            if ( bWanted == false || pTameable->isWithinReach( getOwner() ) == false )
                continue;
            const SceneComponent* const pOther = pTameable->getOwner().getPrimarySceneComponent();
            if ( pOther != nullptr )
                nearest.offer( float3::getHorizontalDistance( position, pOther->getWorldPosition() ), pTameable );
        }
        return nearest.getBest().has_value() ? *nearest.getBest() : nullptr;
    }
} // namespace sw
