#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/ClueSenseComponent.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractorComponent.h"

namespace sw
{
    ClueSenseComponent::ClueSenseComponent( GameObject& owner )
        : Component{ owner }
        , _listMarked{}
        , _senseIndex{}
    {
    }

    void ClueSenseComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _senseIndex = PawnComponent::findOwnerButton( *this, _senseButton );
    }

    void ClueSenseComponent::onEndPlay()
    {
        if ( GameObjectManager* pManager = findMutableManager() )
            setSenseActive( *pManager, false );
        Component::onEndPlay();
    }

    void ClueSenseComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const PawnComponent* pPawn = getOwner().getComponent<PawnComponent>();
        _bHeld                     = pPawn != nullptr && pPawn->isButtonDown( _senseIndex ) ? SW_TRUE : SW_FALSE;
        // 대상의 강조는 남의 컴포넌트라 바뀐 프레임에만 틱 뒤로 넘긴다.
        if ( _bHeld != _bApplied )
        {
            context.deferPostTickOnComponent( *this, []( ClueSenseComponent& self, GameObjectManager& manager )
            { self.setSenseActive( manager, self._bHeld == SW_TRUE ); } );
        }
    }

    void ClueSenseComponent::setSenseActive( GameObjectManager& manager, bool bActive )
    {
        _bApplied                              = bActive ? SW_TRUE : SW_FALSE;
        const InteractorComponent* pInteractor = getOwner().getComponent<InteractorComponent>();
        for ( const TComponentHandle<InteractableComponent>& marked : _listMarked )
        {
            InteractableComponent* pTarget = manager.resolveComponent( marked );
            if ( pTarget == nullptr )
                continue;
            if ( pInteractor == nullptr || pTarget->getOwner().getHandle() != pInteractor->getFocus() )
                pTarget->setHighlightRequested( false );
        }
        _listMarked.clear();

        const SceneComponent* pScene = getOwner().getPrimarySceneComponent();
        if ( bActive == false || pScene == nullptr )
            return;
        const float3 position = pScene->getWorldPosition();
        for ( InteractableComponent* pTarget : manager.getComponentRegistry().getAll<InteractableComponent>() )
        {
            const SceneComponent* pOther    = pTarget->getOwner().getPrimarySceneComponent();
            const bool            bOutOfUse = pOther == nullptr || &pTarget->getOwner() == &getOwner() || pTarget->isEnabled() == false;
            if ( bOutOfUse || float3::getHorizontalDistance( position, pOther->getWorldPosition() ) > _radius )
                continue;
            pTarget->setHighlightRequested( true );
            _listMarked.push_back( TComponentHandle<InteractableComponent>{ pTarget } );
        }
    }
} // namespace sw
