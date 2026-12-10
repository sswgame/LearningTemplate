#include "pch.h"

#include "Game/Framework/Runtime/Character/Control/Controller/ControllerComponent.h"

#include "Core/Log/Logger.h"

#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

namespace sw
{
    ControllerComponent::ControllerComponent()
        : _pawn{}
        , _inputPeer{ 0 }
        , _bSwitchingPawn{ SW_FALSE }
        , _bSpawnedForPawn{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void ControllerComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        (void)ControlSystem::getOrCreate( manager ); // 시스템을 있게만 한다 — 관리자가 쥔다
    }

    void ControllerComponent::onUnregister( GameObjectManager& manager )
    {
        // 시스템이 없으면 씬을 비우는 중이다 — 폰도 곧 지워지므로 끈만 버린다.
        if ( ControlSystem::find( manager ) != nullptr )
            unpossess();
        _pawn = TComponentHandle<PawnComponent>{};
        ControlSystem::releaseIfUnused( manager );
        Component::onUnregister( manager );
    }

    void ControllerComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( _possessAtStart.isValid() == false || _pawn.isValid() )
            return;
        GameObject*        pOwner      = getOwner();
        GameObjectManager* pManager    = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        GameObject*        pPawnObject = pManager != nullptr ? pManager->resolveGameObject( _possessAtStart ) : nullptr;
        PawnComponent*     pPawn       = pPawnObject != nullptr ? pPawnObject->getComponent<PawnComponent>() : nullptr;
        if ( pPawn != nullptr )
            possess( *pPawn );
    }

    void ControllerComponent::possess( PawnComponent& pawn )
    {
        GameObject*        pOwner         = getOwner();
        GameObjectManager* pManager       = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        const bool         bCannotPossess = pManager == nullptr || pawn.getOwner() == nullptr || _pawn == pawn.getHandle();
        if ( bCannotPossess )
            return;
        _bSwitchingPawn = SW_TRUE;
        unpossess();
        _bSwitchingPawn = SW_FALSE;
        // 남이 쥔 폰이면 그 조종자가 놓는다 — 폰 하나에 조종자 하나.
        if ( pawn.isPossessed() )
        {
            ControllerComponent* pOther = pManager->resolveComponent( pawn.getController() );
            if ( pOther != nullptr )
                pOther->unpossess();
            pawn._controller = TComponentHandle<ControllerComponent>{};
        }
        _pawn            = TComponentHandle<PawnComponent>{ &pawn };
        pawn._controller = TComponentHandle<ControllerComponent>{ this };
        pawn._inputPeer  = _inputPeer; // 폰의 연결은 빙의를 따라간다 — 탈것은 운전석 조종자의 연결
        // 조종자 없이 되살린 폰이면 그때 맡아 둔 회전을, 아니면 의도의 회전을 잇는다.
        const bool bPending              = pawn._bPendingControllerRotation == SW_TRUE;
        _controlYaw                      = bPending ? pawn._pendingControllerYaw : pawn.getIntent()._controlYaw;
        _controlPitch                    = bPending ? pawn._pendingControllerPitch : pawn.getIntent()._controlPitch;
        pawn._bPendingControllerRotation = SW_FALSE;
        onPossessed( pawn );
    }

    void ControllerComponent::requestPossess( const GameObjectHandle& pawnObject )
    {
        GameObject*        pOwner   = getOwner();
        GameObjectManager* pManager = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        if ( pManager == nullptr )
            return;
        const TComponentHandle<ControllerComponent> self{ this };
        pManager->executeOrDeferPostTick( [pManager, self, pawnObject]()
        {
            ControllerComponent* pController = pManager->resolveComponent( self );
            GameObject*          pPawnObject = pManager->resolveGameObject( pawnObject );
            PawnComponent*       pPawn       = pPawnObject != nullptr ? pPawnObject->getComponent<PawnComponent>() : nullptr;
            if ( pController != nullptr && pPawn != nullptr )
                pController->possess( *pPawn );
        } );
    }

    void ControllerComponent::unpossess()
    {
        PawnComponent* pPawn = findPawn();
        _pawn                = TComponentHandle<PawnComponent>{};
        if ( pPawn == nullptr )
            return;
        if ( pPawn->_controller == getHandle() )
        {
            pPawn->_controller = TComponentHandle<ControllerComponent>{};
            pPawn->_inputPeer  = 0;
            pPawn->clearMotion();
        }
        onUnpossessed( *pPawn );
    }

    PawnComponent* ControllerComponent::findPawn() const
    {
        if ( _pawn.isValid() == false )
            return nullptr;
        GameObject*        pOwner   = getOwner();
        GameObjectManager* pManager = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        return pManager != nullptr ? pManager->resolveComponent( _pawn ) : nullptr;
    }

    void ControllerComponent::setInputPeer( uint32 inputPeer )
    {
        _inputPeer           = inputPeer;
        PawnComponent* pPawn = findPawn();
        if ( pPawn != nullptr )
            pPawn->_inputPeer = inputPeer;
    }

    void ControllerComponent::setInputConnection( int32 connectionID )
    {
        if ( connectionID < 0 )
        {
            SW_LOG_ERROR_ID( "Controller.InputConnectionNegative", "Controller '%#': connection id %# is not a connection - the input peer stays as it was", getOwner() != nullptr ? getOwner()->getName().c_str() : "?",
                             connectionID );
            return;
        }
        setInputPeer( static_cast<uint32>( connectionID ) + 1u );
    }

    void ControllerComponent::setControlRotation( float32 yaw, float32 pitch )
    {
        _controlYaw   = yaw;
        _controlPitch = pitch;
    }
} // namespace sw
