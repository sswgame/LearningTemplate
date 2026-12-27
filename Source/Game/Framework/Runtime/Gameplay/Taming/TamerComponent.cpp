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

    void TamerComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        // `Action` 차례 — 열거자와 같은 목록에서 나온다
        const hashed_string* const arrName[] = {
#define SW_TAMER_ACTION_BUTTON( id, buttonField ) &buttonField,
            SW_TAMER_ACTION_LIST( SW_TAMER_ACTION_BUTTON )
#undef SW_TAMER_ACTION_BUTTON
        };
        for ( uint32 index = 0; index < static_cast<uint32>( Action::Count ); ++index )
        {
            _arrButtonIndex[index] = PawnComponent::findOwnerButton( *this, *arrName[index] );
        }
    }

    void TamerComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr )
            return;
        uint8 mask = 0;
        for ( uint32 index = 0; index < static_cast<uint32>( Action::Count ); ++index )
        {
            if ( pPawn->wasButtonTriggered( _arrButtonIndex[index] ) )
                mask = static_cast<uint8>( mask | ( 1u << index ) );
        }
        if ( mask == 0 )
            return;
        _pendingMask = mask;
        // 버튼이 발동한 프레임에만 미룬다(남의 오브젝트를 바꾸고 생물을 세우거나 지우는 사건).
        context.deferPostTickOnComponent( *this, []( TamerComponent& self, GameObjectManager& manager )
        { self.runPending( manager ); } );
    }

    void TamerComponent::runPending( GameObjectManager& manager )
    {
        const uint8 mask   = _pendingMask;
        _pendingMask       = 0;
        const auto pressed = [mask]( Action action )
        { return ( mask & ( 1u << static_cast<uint32>( action ) ) ) != 0; };

        TamingRosterComponent* const pRoster = getOwner().getComponent<TamingRosterComponent>();
        if ( pressed( Action::Tame ) )
        {
            TameableComponent* const pWild = findNearest( manager, false );
            if ( pWild != nullptr )
                (void)pWild->tame( getOwner() ); // 결과는 생물의 감시 값 · 로그로 본다
        }
        const bool               bCare    = pressed( Action::Feed ) || pressed( Action::Order );
        const bool               bForMine = bCare || pressed( Action::Store );
        TameableComponent* const pMine    = bForMine ? findNearest( manager, true ) : nullptr;
        if ( pMine != nullptr && pressed( Action::Feed ) )
            (void)pMine->feed( getOwner() );
        if ( pMine != nullptr && pressed( Action::Order ) )
            (void)pMine->cycleOrder( getOwner() );
        const bool bStore = pressed( Action::Store ) && pRoster != nullptr;
        if ( pMine != nullptr && bStore )
            (void)pRoster->store( pMine->getOwner() ); // 거절 사유는 보관함이 남긴다
        if ( pressed( Action::Summon ) && pRoster != nullptr )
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
