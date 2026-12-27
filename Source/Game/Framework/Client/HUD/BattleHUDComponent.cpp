#include "pch.h"

#include "Game/Framework/Client/HUD/BattleHUDComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Client/HUD/BattleHUDViewModel.h"
#include "Game/Framework/Client/Mark/MarkComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/Interface/IHUDViewModelBinder.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Match/BattleCommandComponent.h"
#include "Game/Framework/Runtime/Gameplay/Match/CommanderComponent.h"

namespace sw
{
    BattleHUDComponent::BattleHUDComponent( GameObject& owner )
        : Component{ owner }
        , _viewModel{}
    {
    }

    BattleHUDComponent::~BattleHUDComponent() = default;

    void BattleHUDComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.deferPostTickOnComponent( *this, []( BattleHUDComponent& self, GameObjectManager& manager )
        { self.update( manager ); } );
    }

    void BattleHUDComponent::onEndPlay()
    {
        IHUDViewModelBinder::release( getOwner(), _viewModel );
        Component::onEndPlay();
    }

    void BattleHUDComponent::update( GameObjectManager& manager )
    {
        const GameObject&                   owner      = getOwner();
        const BattleCommandComponent* const pCommand   = owner.getComponent<BattleCommandComponent>();
        const CommanderComponent* const     pCommander = owner.getComponent<CommanderComponent>();
        const bool                          bMissing   = pCommand == nullptr || pCommander == nullptr;
        if ( bMissing )
            return;
        markFoundEnemies( manager, *pCommand );

        if ( _viewModel == nullptr )
            _viewModel = make_unique<BattleHUDViewModel>();
        BattleHUDViewModel& hud = *_viewModel;
        hud.set( hud._target, pCommand->getSelectedTarget() );
        hud.set( hud._squad, pCommand->getSelectedSquad() );
        hud.set( hud._found, static_cast<int32>( pCommand->getFoundEnemies().size() ) );
        hud.set( hud._downed, pCommand->getDownedCount() );
        hud.setCeil( hud._supportWait, pCommander->getSupportWait() );
        hud.setRatio( hud._guardRatio, pCommand->getGuardRatio() );
        IHUDViewModelBinder::bindIfPresent( getOwner(), _viewModel.get() );
    }

    void BattleHUDComponent::markFoundEnemies( GameObjectManager& manager, const BattleCommandComponent& command )
    {
        MarkComponent* const pMark = getOwner().getComponent<MarkComponent>();
        if ( pMark == nullptr || _seenSpotCount == command.getSpotCommandCount() )
            return;
        _seenSpotCount = command.getSpotCommandCount();
        for ( const GameObjectHandle& handle : command.getFoundEnemies() )
        {
            const GameObject* const     pEnemy = manager.resolveGameObject( handle );
            const SceneComponent* const pScene = pEnemy != nullptr ? pEnemy->getPrimarySceneComponent() : nullptr;
            if ( pScene != nullptr && pMark->hasTargetMark( handle ) == false )
                (void)pMark->markAt( PingKind::Enemy, pScene->getWorldPosition(), handle );
        }
    }
} // namespace sw
